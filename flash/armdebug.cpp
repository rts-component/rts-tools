#include "flash/armdebug.h"

#include "flasher/cli/gdbremoteprobe.h"
#include "flasher/cli/probeserver.h"

#include <QElapsedTimer>
#include <QMutexLocker>
#include <QThread>
#include <QtEndian>

#include <cstring>

namespace {

bool readUnsigned(const QByteArray &bytes, quint64 *value)
{
    if (bytes.isEmpty() || bytes.size() > 8)
        return false;
    quint64 result = 0;
    for (int i = bytes.size() - 1; i >= 0; --i)
        result = (result << 8) | quint64(quint8(bytes.at(i)));
    if (value)
        *value = result;
    return true;
}

bool readSigned(const QByteArray &bytes, qint64 *value)
{
    quint64 raw = 0;
    if (!readUnsigned(bytes, &raw))
        return false;
    const int bits = bytes.size() * 8;
    if (bits < 64 && (raw & (1ULL << (bits - 1))))
        raw |= ~0ULL << bits;
    if (value)
        *value = qint64(raw);
    return true;
}

QByteArray initialBytesFor(const Elf32 &elf, quint32 address, quint32 size)
{
    if (size == 0)
        return {};
    for (const ElfSection &section : elf.sections) {
        if (!(section.flags & ElfSection::kFlagAlloc)
            || section.type == ElfSection::kTypeNoBits || section.size == 0)
            continue;
        if (address < section.address || address - section.address >= section.size)
            continue;
        const quint64 delta = address - section.address;
        const quint64 available = section.size - delta;
        const quint64 take = qMin<quint64>(size, available);
        const quint64 filePosition = quint64(section.offset) + delta;
        if (filePosition + take <= quint64(elf.data.size()))
            return elf.data.mid(qsizetype(filePosition), qsizetype(take));
        return {};
    }
    return {};
}

bool readFloat(const QByteArray &bytes, double *value)
{
    if (bytes.size() == 4) {
        quint32 bits = 0;
        std::memcpy(&bits, bytes.constData(), 4);
        bits = qFromLittleEndian(bits);
        float number = 0;
        std::memcpy(&number, &bits, 4);
        if (value)
            *value = double(number);
        return true;
    }
    if (bytes.size() == 8) {
        quint64 bits = 0;
        std::memcpy(&bits, bytes.constData(), 8);
        bits = qFromLittleEndian(bits);
        double number = 0;
        std::memcpy(&number, &bits, 8);
        if (value)
            *value = number;
        return true;
    }
    return false;
}

QString escapedChar(ushort code)
{
    if (code >= 0x20 && code != 0x7f)
        return QString(QChar(code));
    return QStringLiteral("\\x%1").arg(code, 2, 16, QLatin1Char('0'));
}

} // namespace

QString DebugSymbol::key() const
{
    return debugSymbolKey(name, address);
}

QString debugSymbolKey(const QString &name, quint32 address)
{
    return QStringLiteral("0x%1:%2").arg(address, 8, 16, QLatin1Char('0')).arg(name);
}

QVector<DebugSymbol> debugSymbolsFromElf(const Elf32 &elf)
{
    const DwarfTypeIndex dwarfTypes = parseDwarfTypes(elf);
    QVector<DebugSymbol> result;
    for (const ElfSymbol &symbol : elf.symbols) {
        if (symbol.name.isEmpty() || symbol.name.startsWith(QLatin1Char('$')) || symbol.size == 0)
            continue;
        if (symbol.sectionIndex == 0 || symbol.sectionIndex >= elf.sections.size())
            continue;
        const ElfSection &section = elf.sections.at(symbol.sectionIndex);
        if (!(section.flags & ElfSection::kFlagAlloc))
            continue;
        const bool data = symbol.type == ElfSymbol::kTypeObject
                || symbol.type == ElfSymbol::kTypeNoType;
        if (!data)
            continue;
        DebugSymbol item;
        item.name = symbol.name;
        item.address = symbol.value;
        item.size = symbol.size;
        item.type = symbol.type;
        item.initialBytes = initialBytesFor(elf, symbol.value, symbol.size);
        item.typeInfo = dwarfTypes.byAddress.value(symbol.value);
        if (!item.typeInfo.isKnown()) {
            const auto byName = dwarfTypes.byName.constFind(symbol.name);
            if (byName != dwarfTypes.byName.cend()
                && (byName->byteSize == 0 || byName->byteSize == symbol.size)) {
                item.typeInfo = byName.value();
            }
        }
        result.append(item);
    }
    return result;
}

ArmDebugImageFingerprint debugFirmwareFingerprint(const Elf32 &elf)
{
    for (const ElfSegment &segment : elf.segments) {
        if (segment.type != ElfSegment::kTypeLoad)
            continue;
        if (segment.fileSize < 16 || segment.physicalAddress == 0
            || segment.virtualAddress != segment.physicalAddress) {
            continue;
        }
        const quint32 take = qMin<quint32>(segment.fileSize, 64);
        const quint64 filePosition = segment.offset;
        if (filePosition + take > quint64(elf.data.size()))
            continue;
        ArmDebugImageFingerprint fingerprint;
        fingerprint.address = segment.physicalAddress;
        fingerprint.bytes = elf.data.mid(qsizetype(filePosition), qsizetype(take));
        return fingerprint;
    }
    return {};
}

QString debugFormatToString(DebugValueFormat format)
{
    switch (format) {
    case DebugValueFormat::Char:
        return QStringLiteral("char");
    case DebugValueFormat::String:
        return QStringLiteral("string");
    case DebugValueFormat::Decimal:
        return QStringLiteral("decimal");
    case DebugValueFormat::Binary:
        return QStringLiteral("binary");
    case DebugValueFormat::Hex:
        return QStringLiteral("hex");
    }
    return QStringLiteral("hex");
}

DebugValueFormat debugFormatFromString(const QString &text)
{
    const QString key = text.trimmed().toLower();
    if (key == QLatin1String("char"))
        return DebugValueFormat::Char;
    if (key == QLatin1String("string"))
        return DebugValueFormat::String;
    if (key == QLatin1String("decimal"))
        return DebugValueFormat::Decimal;
    if (key == QLatin1String("binary"))
        return DebugValueFormat::Binary;
    return DebugValueFormat::Hex;
}

bool debugFormatIsNumeric(DebugValueFormat format)
{
    return format == DebugValueFormat::Decimal || format == DebugValueFormat::Binary
            || format == DebugValueFormat::Hex;
}

bool debugTypeIsNumeric(const DebugTypeInfo &type, quint32 symbolSize)
{
    if (!type.isKnown())
        return symbolSize >= 1 && symbolSize <= 8;
    if (type.kind != DebugTypeKind::Scalar && type.kind != DebugTypeKind::Enum)
        return false;
    const quint32 size = type.byteSize ? type.byteSize : symbolSize;
    return size >= 1 && size <= 8;
}

DebugValueFormat debugDefaultFormatForType(const DebugTypeInfo &type, quint32 symbolSize)
{
    if (type.isKnown()) {
        if (type.kind == DebugTypeKind::Array)
            return type.elementIsChar ? DebugValueFormat::String : DebugValueFormat::Hex;
        if (type.kind == DebugTypeKind::Scalar && type.isChar && type.byteSize == 1)
            return DebugValueFormat::Char;
        if (debugTypeIsNumeric(type, symbolSize))
            return DebugValueFormat::Decimal;
        return DebugValueFormat::Hex;
    }
    return symbolSize <= 8 ? DebugValueFormat::Decimal : DebugValueFormat::Hex;
}

bool debugValueToNumber(const QByteArray &bytes, double *value, const DebugTypeInfo &type)
{
    if (type.isKnown()) {
        if (!debugTypeIsNumeric(type, quint32(bytes.size())))
            return false;
        if (type.isFloat)
            return readFloat(bytes, value);
        if (type.isSigned) {
            qint64 number = 0;
            if (!readSigned(bytes, &number))
                return false;
            if (value)
                *value = double(number);
            return true;
        }
    }
    quint64 number = 0;
    if (!readUnsigned(bytes, &number))
        return false;
    if (value)
        *value = double(number);
    return true;
}

QString formatDebugValue(const QByteArray &bytes, DebugValueFormat format,
                         const DebugTypeInfo &type)
{
    if (bytes.isEmpty())
        return QString();

    switch (format) {
    case DebugValueFormat::Char:
        return escapedChar(quint8(bytes.at(0)));
    case DebugValueFormat::String: {
        const int nul = bytes.indexOf('\0');
        const QByteArray raw = nul >= 0 ? bytes.left(nul) : bytes;
        const QString text = QString::fromUtf8(raw);
        QString out;
        out.reserve(text.size());
        for (const QChar ch : text)
            out.append(ch.unicode() >= 0x20 && ch.unicode() != 0x7f
                               ? QString(ch)
                               : escapedChar(ch.unicode()));
        return out;
    }
    case DebugValueFormat::Decimal: {
        if (type.isKnown() && type.isFloat) {
            double number = 0;
            if (!readFloat(bytes, &number))
                return QStringLiteral("--");
            return QString::number(number, 'g', bytes.size() == 4 ? 7 : 15);
        }
        if (type.isKnown() && type.isSigned) {
            qint64 number = 0;
            if (!readSigned(bytes, &number))
                return QStringLiteral("--");
            return QString::number(number);
        }
        quint64 number = 0;
        if (!readUnsigned(bytes, &number))
            return QStringLiteral("--");
        return QString::number(number);
    }
    case DebugValueFormat::Binary: {
        const bool numericType = type.isKnown()
                && (type.kind == DebugTypeKind::Scalar || type.kind == DebugTypeKind::Enum
                    || type.kind == DebugTypeKind::Pointer);
        if (numericType && bytes.size() <= 8) {
            quint64 number = 0;
            if (!readUnsigned(bytes, &number))
                return QStringLiteral("--");
            const int bits = bytes.size() * 8;
            QString out = QStringLiteral("0b");
            out.reserve(2 + bits);
            for (int bit = bits - 1; bit >= 0; --bit)
                out.append(number & (1ULL << bit) ? QLatin1Char('1') : QLatin1Char('0'));
            return out;
        }
        QString out = QStringLiteral("0b");
        out.reserve(2 + bytes.size() * 8);
        for (const char byte : bytes) {
            const quint8 value = quint8(byte);
            for (int bit = 7; bit >= 0; --bit)
                out.append(value & (1u << bit) ? QLatin1Char('1') : QLatin1Char('0'));
        }
        return out;
    }
    case DebugValueFormat::Hex: {
        const bool numericType = type.isKnown()
                && (type.kind == DebugTypeKind::Scalar || type.kind == DebugTypeKind::Enum
                    || type.kind == DebugTypeKind::Pointer);
        if (numericType && bytes.size() <= 8) {
            quint64 number = 0;
            if (!readUnsigned(bytes, &number))
                return QStringLiteral("--");
            return QStringLiteral("0x")
                    + QString::number(number, 16).toUpper().rightJustified(bytes.size() * 2,
                                                                             QLatin1Char('0'));
        }
        return QStringLiteral("0x") + QString::fromLatin1(bytes.toHex().toUpper());
    }
    }
    return QString();
}

ArmDebugWorker::ArmDebugWorker(QObject *parent)
    : QObject(parent)
{
}

void ArmDebugWorker::setSymbols(const QVector<ArmDebugSymbolRequest> &symbols)
{
    QMutexLocker lock(&m_mutex);
    m_symbols = symbols;
}

void ArmDebugWorker::setFirmwareFingerprint(quint32 address, const QByteArray &bytes)
{
    QMutexLocker lock(&m_mutex);
    m_fingerprintAddress = address;
    m_fingerprintBytes = bytes;
    m_hasFingerprint = address != 0 && !bytes.isEmpty();
}

void ArmDebugWorker::setIntervalMs(int intervalMs)
{
    m_intervalMs = qBound(20, intervalMs, 60000);
}

void ArmDebugWorker::run(const ArmDebugRequest &request)
{
    FlasherCli::ProbeServer::Config config;
    config.kind = request.dapLink ? FlasherCli::ProbeServer::Kind::OpenOcdCmsisDap
                                  : FlasherCli::ProbeServer::Kind::JLink;
    config.device = request.device.toStdString();
    config.speedKHz = request.speedKHz;
    config.noHalt = true;

    FlasherCli::ProbeServer server;
    std::string startError;
    if (!server.start(config, &startError)) {
        emit failed(QString::fromStdString(startError));
        emit finished();
        return;
    }

    FlasherCli::GdbRemoteProbe probe;
    probe.setCancelCheck([this] { return m_cancel.load(); });
    probe.setLeaveRunningOnClose(true);
    if (!probe.open(server.port(), 10000, [&server] { return server.isAlive(); })) {
        const bool cancelled = m_cancel.load();
        QString message = QString::fromStdString(probe.lastError());
        const QString output = QString::fromStdString(server.output()).trimmed();
        if (!output.isEmpty())
            message += QStringLiteral("\n\n") + output;
        probe.close();
        server.stop();
        if (!cancelled)
            emit failed(message);
        emit finished();
        return;
    }

    // 连接后让目标继续跑起来（J-Link 带 -nohalt 时本来就在跑，重复 resume 无副作用；
    // OpenOCD 可能在 attach 时停住内核）
    if (!probe.resume()) {
        const bool cancelled = m_cancel.load();
        const QString message = QString::fromStdString(probe.lastError());
        probe.close();
        server.stop();
        if (!cancelled)
            emit failed(message);
        emit finished();
        return;
    }

    emit connected();

    {
        quint32 fingerprintAddress = 0;
        QByteArray fingerprintBytes;
        bool hasFingerprint = false;
        {
            QMutexLocker lock(&m_mutex);
            fingerprintAddress = m_fingerprintAddress;
            fingerprintBytes = m_fingerprintBytes;
            hasFingerprint = m_hasFingerprint;
        }
        if (hasFingerprint && !m_cancel.load()) {
            std::vector<std::uint8_t> actualData;
            if (probe.readMemory(fingerprintAddress, fingerprintBytes.size(), &actualData)) {
                const QByteArray actual(reinterpret_cast<const char *>(actualData.data()),
                                        int(actualData.size()));
                if (actual != fingerprintBytes)
                    emit firmwareMismatch(fingerprintAddress, fingerprintBytes, actual);
            }
        }
    }

    int consecutiveFailures = 0;
    while (!m_cancel.load()) {
        QVector<ArmDebugSymbolRequest> symbols;
        {
            QMutexLocker lock(&m_mutex);
            symbols = m_symbols;
        }

        if (!symbols.isEmpty()) {
            auto readSymbols = [&](const QVector<ArmDebugSymbolRequest> &wanted,
                                   QVector<ArmDebugValue> *out) {
                out->clear();
                out->reserve(wanted.size());
                int failed = 0;
                for (const ArmDebugSymbolRequest &symbol : wanted) {
                    if (m_cancel.load())
                        break;
                    ArmDebugValue value;
                    value.key = symbol.key;
                    if (symbol.address == 0 || symbol.size == 0) {
                        value.error = tr("Invalid symbol address or size");
                        ++failed;
                        out->append(value);
                        continue;
                    }
                    const int length = symbol.size > 4096 ? 4096 : int(symbol.size);
                    std::vector<std::uint8_t> data;
                    if (!probe.readMemory(symbol.address, length, &data)) {
                        value.error = QString::fromStdString(probe.lastError());
                        ++failed;
                    } else {
                        value.bytes = QByteArray(reinterpret_cast<const char *>(data.data()),
                                                 int(data.size()));
                        value.valid = true;
                    }
                    out->append(value);
                }
                return failed;
            };

            QVector<ArmDebugValue> values;
            int failedCount = readSymbols(symbols, &values);

            // OpenOCD 一类后端可能不允许在内核运行时读内存：失败时短暂停住内核读取并立即恢复运行
            bool fatalReadError = false;
            if (request.dapLink && failedCount > 0 && !m_cancel.load() && probe.isOpen()) {
                if (probe.halt()) {
                    QVector<ArmDebugValue> haltedValues;
                    failedCount = readSymbols(symbols, &haltedValues);
                    values = haltedValues;
                    if (!probe.resume() && !m_cancel.load()) {
                        fatalReadError = true;
                        if (!symbols.isEmpty() && failedCount == symbols.size())
                            values.last().error = QString::fromStdString(probe.lastError());
                    }
                }
            }

            if (fatalReadError) {
                const QString detail = values.isEmpty() ? QString() : values.last().error;
                probe.close();
                server.stop();
                if (!m_cancel.load())
                    emit failed(detail.isEmpty() ? tr("Cannot read target memory") : detail);
                emit finished();
                return;
            }

            if (!symbols.isEmpty() && failedCount == symbols.size()) {
                if (++consecutiveFailures >= 3) {
                    const bool cancelled = m_cancel.load();
                    const QString detail = values.isEmpty() ? QString() : values.last().error;
                    probe.close();
                    server.stop();
                    if (!cancelled)
                        emit failed(detail.isEmpty() ? tr("Cannot read target memory") : detail);
                    emit finished();
                    return;
                }
            } else {
                consecutiveFailures = 0;
            }

            if (!m_cancel.load() && !values.isEmpty())
                emit valuesUpdated(values);
            if (!probe.isOpen())
                break;
        }

        const int waitMs = m_intervalMs.load();
        QElapsedTimer timer;
        timer.start();
        while (!m_cancel.load() && timer.elapsed() < waitMs) {
            const int remaining = waitMs - int(timer.elapsed());
            QThread::msleep(quint64(qBound(5, remaining, 25)));
        }
    }

    probe.close();
    server.stop();
    emit finished();
}
