#include "analyzer/buildanalysis.h"

#include "flash/elf32.h"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace BuildAnalysis {
namespace {

constexpr quint32 kFlagWrite = 1;

bool parseUInt(const QString &text, quint64 *out)
{
    const QString value = text.trimmed();
    bool ok = false;
    quint64 parsed = 0;
    if (value.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
        parsed = value.mid(2).toULongLong(&ok, 16);
    else
        parsed = value.toULongLong(&ok, 10);
    if (ok && out)
        *out = parsed;
    return ok;
}

bool looksLikeObjectFile(const QString &text)
{
    const QString value = text.trimmed();
    if (value.isEmpty() || value.contains(QLatin1Char('=')))
        return false;
    const QString lower = value.toLower();
    return lower.contains(QLatin1String(".o")) || lower.contains(QLatin1String(".obj"))
            || lower.contains(QLatin1String(".a("));
}

QString cleanObjectField(QString text)
{
    text = text.trimmed();
    static const QRegularExpression suffix(
            QStringLiteral(R"(\s*\(\s*size before relaxing\s*\)\s*$)"));
    text.remove(suffix);
    return text.trimmed();
}

QString baseName(const QString &path)
{
    QString normalized = path;
    normalized.replace(QLatin1Char('\\'), QLatin1Char('/'));
    const int slash = normalized.lastIndexOf(QLatin1Char('/'));
    return slash >= 0 ? normalized.mid(slash + 1) : normalized;
}

QString displayFileName(const QString &objectPath)
{
    if (objectPath.isEmpty())
        return {};
    const int open = objectPath.lastIndexOf(QLatin1Char('('));
    if (open > 0 && objectPath.endsWith(QLatin1Char(')'))) {
        const QString member = objectPath.mid(open + 1, objectPath.size() - open - 2);
        const QString memberName = baseName(member);
        if (!memberName.isEmpty())
            return memberName;
    }
    return baseName(objectPath);
}

SymbolKind classifySection(const ElfSection &section)
{
    if (!(section.flags & kFlagWrite))
        return SymbolKind::Text;
    if (section.type == ElfSection::kTypeNoBits)
        return SymbolKind::Bss;
    return SymbolKind::Data;
}

const InputSection *findInputSection(const QVector<InputSection> &sections, quint32 address)
{
    const InputSection *best = nullptr;
    for (const InputSection &section : sections) {
        if (address < section.address)
            continue;
        if (quint64(address) >= quint64(section.address) + quint64(section.size))
            continue;
        if (!best || section.size < best->size)
            best = &section;
    }
    return best;
}

QString mapObjectForSymbol(const MapInfo &map, const QString &name, quint32 address)
{
    for (const MapSymbol &symbol : map.symbols) {
        if (symbol.address == address && symbol.name == name && !symbol.object.isEmpty())
            return symbol.object;
    }
    return {};
}

int sectionIndexForAddress(const QVector<BuildSection> &sections, quint32 address)
{
    int best = -1;
    for (int i = 0; i < sections.size(); ++i) {
        const BuildSection &section = sections.at(i);
        if (address < section.address)
            continue;
        if (quint64(address) >= quint64(section.address) + section.size)
            continue;
        if (best < 0 || section.size < sections.at(best).size)
            best = i;
    }
    return best;
}

} // namespace

bool parseMap(const QByteArray &data, MapInfo *out, QString *error)
{
    if (error)
        error->clear();
    const QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'));

    MapInfo info;

    // 1. Memory Configuration 表：Name Origin Length Attributes
    {
        bool inMemoryConfig = false;
        bool headerSeen = false;
        bool haveRegion = false;
        static const QRegularExpression regionPattern(QStringLiteral(
                R"(^\s*(\S+)\s+(0[xX][0-9A-Fa-f]+|\d+)\s+(0[xX][0-9A-Fa-f]+|\d+)(?:\s+(.*?))?\s*$)"));
        for (const QString &rawLine : lines) {
            const QString line = rawLine.trimmed();
            if (!inMemoryConfig) {
                if (line.contains(QLatin1String("Memory Configuration"))) {
                    inMemoryConfig = true;
                    headerSeen = false;
                    haveRegion = false;
                }
                continue;
            }
            if (!headerSeen) {
                if (line.startsWith(QLatin1String("Name")) && line.contains(QLatin1String("Origin"))
                    && line.contains(QLatin1String("Length"))) {
                    headerSeen = true;
                } else if (line.startsWith(QLatin1String("Linker script"))) {
                    inMemoryConfig = false;
                }
                continue;
            }
            if (line.isEmpty()) {
                if (haveRegion)
                    inMemoryConfig = false;
                continue;
            }
            if (line.startsWith(QLatin1String("Linker script"))) {
                inMemoryConfig = false;
                continue;
            }
            const QRegularExpressionMatch match = regionPattern.match(rawLine);
            if (!match.hasMatch()) {
                if (haveRegion)
                    inMemoryConfig = false;
                continue;
            }
            const QString name = match.captured(1);
            quint64 origin = 0;
            quint64 length = 0;
            if (name == QLatin1String("*default*")
                || !parseUInt(match.captured(2), &origin)
                || !parseUInt(match.captured(3), &length)) {
                continue;
            }
            // 默认区域长度为 0xffffffff，只是兜底范围，不代表真实内存
            if (length == 0 || length >= 0xFFFFFFFFull)
                continue;
            MemoryRegionConfig region;
            region.name = name;
            region.origin = quint32(origin);
            region.length = quint32(length);
            region.attributes = match.captured(4).trimmed();
            info.regions.append(region);
            haveRegion = true;
        }
    }

    // 2. Linker script and memory map：输入节（含目标文件）与符号行
    {
        static const QRegularExpression inputSectionPattern(QStringLiteral(
                R"(^\s+(\.[^\s]+|COMMON)\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(.+?)\s*$)"));
        static const QRegularExpression wrappedInputPattern(QStringLiteral(
                R"(^\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(.+?)\s*$)"));
        static const QRegularExpression pendingSectionPattern(
                QStringLiteral(R"(^\s+(\.[^\s]+)\s*$)"));
        static const QRegularExpression symbolPattern(
                QStringLiteral(R"(^\s+(0[xX][0-9A-Fa-f]+)\s+([A-Za-z_.$][A-Za-z0-9_.$]*)\s*$)"));

        QString pendingSection;
        QString currentObject;
        quint64 currentAddress = 0;
        quint64 currentSize = 0;

        auto addInputSection = [&info, &currentObject, &currentAddress, &currentSize](
                                       const QString &name, quint64 address, quint64 size,
                                       const QString &object) {
            if (size == 0 || address > 0xFFFFFFFFull || size > 0xFFFFFFFFull)
                return;
            InputSection section;
            section.name = name;
            section.address = quint32(address);
            section.size = quint32(size);
            section.object = cleanObjectField(object);
            info.inputSections.append(section);
            currentObject = section.object;
            currentAddress = address;
            currentSize = size;
        };

        for (const QString &rawLine : lines) {
            QString line = rawLine;
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);
            if (line.trimmed().isEmpty()) {
                pendingSection.clear();
                continue;
            }

            const QRegularExpressionMatch inputMatch = inputSectionPattern.match(line);
            const QString inputObject = inputMatch.hasMatch() ? cleanObjectField(inputMatch.captured(4))
                                                              : QString();
            if (inputMatch.hasMatch() && looksLikeObjectFile(inputObject)) {
                quint64 address = 0;
                quint64 size = 0;
                if (parseUInt(inputMatch.captured(2), &address)
                    && parseUInt(inputMatch.captured(3), &size)) {
                    addInputSection(inputMatch.captured(1), address, size, inputObject);
                }
                pendingSection.clear();
                continue;
            }

            if (!pendingSection.isEmpty()) {
                const QRegularExpressionMatch wrappedMatch = wrappedInputPattern.match(line);
                if (wrappedMatch.hasMatch()) {
                    const QString object = cleanObjectField(wrappedMatch.captured(3));
                    quint64 address = 0;
                    quint64 size = 0;
                    if (looksLikeObjectFile(object) && parseUInt(wrappedMatch.captured(1), &address)
                        && parseUInt(wrappedMatch.captured(2), &size)) {
                        addInputSection(pendingSection, address, size, object);
                        pendingSection.clear();
                        continue;
                    }
                }
                pendingSection.clear();
            }

            const QRegularExpressionMatch pendingMatch = pendingSectionPattern.match(line);
            if (pendingMatch.hasMatch()) {
                pendingSection = pendingMatch.captured(1);
                continue;
            }

            const QRegularExpressionMatch symbolMatch = symbolPattern.match(line);
            if (symbolMatch.hasMatch()) {
                quint64 address = 0;
                if (!parseUInt(symbolMatch.captured(1), &address) || address > 0xFFFFFFFFull)
                    continue;
                MapSymbol symbol;
                symbol.name = symbolMatch.captured(2);
                symbol.address = quint32(address);
                if (!currentObject.isEmpty() && address >= currentAddress
                    && (address < currentAddress + currentSize
                        || (currentSize == 0 && address == currentAddress))) {
                    symbol.object = currentObject;
                }
                info.symbols.append(symbol);
            }
        }
    }

    if (out)
        *out = info;
    return true;
}

bool analyze(const QByteArray &elfData, const QByteArray &mapData, BuildAnalysis *out,
             QString *error)
{
    auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (elfData.isEmpty())
        return fail(QCoreApplication::translate("BuildAnalysis", "ELF file is empty"));

    Elf32 elf;
    if (!Elf32::parse(elfData, &elf, error))
        return false;

    MapInfo map;
    if (!mapData.isEmpty())
        parseMap(mapData, &map);

    BuildAnalysis result;
    if (mapData.isEmpty()) {
        result.warnings.append(QCoreApplication::translate(
                "BuildAnalysis",
                "No map file loaded; memory regions were inferred from ELF sections"));
    } else if (map.regions.isEmpty()) {
        result.warnings.append(QCoreApplication::translate(
                "BuildAnalysis",
                "No memory configuration found in map file; regions were inferred"));
    }

    // 分配节（只要 SHF_ALLOC 的节；调试节、符号表等不占运行时内存）
    QVector<int> elfSectionToBuild(elf.sections.size(), -1);
    for (int i = 0; i < elf.sections.size(); ++i) {
        const ElfSection &section = elf.sections.at(i);
        if (section.size == 0 || section.name.isEmpty()
            || !(section.flags & ElfSection::kFlagAlloc)) {
            continue;
        }
        BuildSection build;
        build.name = section.name;
        build.address = section.address;
        build.size = section.size;
        build.elfType = section.type;
        build.flags = section.flags;
        build.kind = classifySection(section);
        elfSectionToBuild[i] = result.sections.size();
        result.sections.append(build);
    }

    // ELF 符号表：符号所属节已知，按地址在 map 的输入节里找到目标文件
    for (const ElfSymbol &symbol : elf.symbols) {
        if (symbol.name.isEmpty() || symbol.name.startsWith(QLatin1Char('$')))
            continue;
        if (symbol.type == 3 || symbol.type == 4) // STT_SECTION / STT_FILE
            continue;
        if (symbol.sectionIndex == 0 || symbol.sectionIndex >= elf.sections.size())
            continue;
        const int buildSectionIndex = elfSectionToBuild.value(symbol.sectionIndex, -1);
        if (buildSectionIndex < 0)
            continue;

        quint32 address = symbol.value;
        // ARM Thumb 函数符号的 bit0 是状态位，不是地址的一部分
        if (symbol.type == ElfSymbol::kTypeFunc)
            address &= ~quint32(1);

        QString objectPath;
        if (const InputSection *input = findInputSection(map.inputSections, address))
            objectPath = input->object;
        else
            objectPath = mapObjectForSymbol(map, symbol.name, address);

        BuildSymbol item;
        item.name = symbol.name;
        item.address = address;
        item.size = symbol.size;
        item.kind = result.sections.at(buildSectionIndex).kind;
        item.section = result.sections.at(buildSectionIndex).name;
        item.objectPath = objectPath;
        item.file = displayFileName(objectPath);
        item.type = symbol.type;
        item.binding = symbol.binding;
        const int symbolIndex = result.symbols.size();
        result.symbols.append(item);
        result.sections[buildSectionIndex].symbolIndices.append(symbolIndex);
    }

    // ELF 被 strip 掉符号表时，退回使用 map 里记录的符号名（大小未知）
    if (result.symbols.isEmpty() && !map.symbols.isEmpty()) {
        QSet<QString> seen;
        for (const MapSymbol &mapSymbol : map.symbols) {
            if (mapSymbol.name.isEmpty() || mapSymbol.name.startsWith(QLatin1Char('$')))
                continue;
            const int sectionIndex = sectionIndexForAddress(result.sections, mapSymbol.address);
            if (sectionIndex < 0)
                continue;
            const QString key = mapSymbol.name + QLatin1Char('@')
                    + QString::number(mapSymbol.address);
            if (seen.contains(key))
                continue;
            seen.insert(key);

            QString objectPath = mapSymbol.object;
            if (objectPath.isEmpty()) {
                if (const InputSection *input =
                            findInputSection(map.inputSections, mapSymbol.address)) {
                    objectPath = input->object;
                }
            }
            BuildSymbol item;
            item.name = mapSymbol.name;
            item.address = mapSymbol.address;
            item.kind = result.sections.at(sectionIndex).kind;
            item.section = result.sections.at(sectionIndex).name;
            item.objectPath = objectPath;
            item.file = displayFileName(objectPath);
            const int symbolIndex = result.symbols.size();
            result.symbols.append(item);
            result.sections[sectionIndex].symbolIndices.append(symbolIndex);
        }
    }

    // 内存区域：优先用 map 的 Memory Configuration，否则从 ELF 节范围推断
    if (map.regions.isEmpty()) {
        auto appendInferred = [&result](const QString &name, bool textRegion) {
            bool found = false;
            quint32 origin = 0;
            quint64 end = 0;
            for (const BuildSection &section : result.sections) {
                const bool isText = section.kind == SymbolKind::Text;
                if (isText != textRegion)
                    continue;
                if (!found || section.address < origin)
                    origin = section.address;
                end = qMax(end, quint64(section.address) + section.size);
                found = true;
            }
            if (!found)
                return;
            MemoryRegion region;
            region.name = name;
            region.origin = origin;
            region.length = end > origin ? end - origin : 0;
            result.regions.append(region);
        };
        appendInferred(QStringLiteral("FLASH"), true);
        appendInferred(QStringLiteral("RAM"), false);
    } else {
        for (const MemoryRegionConfig &config : map.regions) {
            MemoryRegion region;
            region.name = config.name;
            region.origin = config.origin;
            region.length = config.length;
            region.attributes = config.attributes;
            result.regions.append(region);
        }
    }

    QVector<int> unassignedSections;
    for (int sectionIndex = 0; sectionIndex < result.sections.size(); ++sectionIndex) {
        BuildSection &section = result.sections[sectionIndex];
        int regionIndex = -1;
        for (int i = 0; i < result.regions.size(); ++i) {
            const MemoryRegion &region = result.regions.at(i);
            if (region.length == 0)
                continue;
            if (quint64(section.address) >= region.origin
                && quint64(section.address) < quint64(region.origin) + region.length) {
                regionIndex = i;
                break;
            }
        }
        if (regionIndex < 0) {
            unassignedSections.append(sectionIndex);
            continue;
        }
        MemoryRegion &region = result.regions[regionIndex];
        section.region = region.name;
        region.sectionIndices.append(sectionIndex);
        region.used += section.size;
    }

    // map 区域覆盖不到的节放到 Other，避免直接丢掉
    if (!unassignedSections.isEmpty()) {
        bool found = false;
        quint32 origin = 0;
        quint64 end = 0;
        for (int sectionIndex : std::as_const(unassignedSections)) {
            const BuildSection &section = result.sections.at(sectionIndex);
            if (!found || section.address < origin)
                origin = section.address;
            end = qMax(end, quint64(section.address) + section.size);
            found = true;
        }
        MemoryRegion other;
        other.name = QStringLiteral("Other");
        other.origin = origin;
        other.length = end > origin ? end - origin : 0;
        const int otherIndex = result.regions.size();
        result.regions.append(other);
        for (int sectionIndex : std::as_const(unassignedSections)) {
            BuildSection &section = result.sections[sectionIndex];
            section.region = other.name;
            result.regions[otherIndex].sectionIndices.append(sectionIndex);
            result.regions[otherIndex].used += section.size;
        }
    }

    // 按目标文件汇总 text/data/bss
    QHash<QString, int> fileIndexByPath;
    for (int symbolIndex = 0; symbolIndex < result.symbols.size(); ++symbolIndex) {
        const BuildSymbol &symbol = result.symbols.at(symbolIndex);
        const QString key = symbol.objectPath;
        int fileIndex = fileIndexByPath.value(key, -1);
        if (fileIndex < 0) {
            FileSummary summary;
            summary.objectPath = key;
            summary.file = symbol.file;
            fileIndex = result.files.size();
            result.files.append(summary);
            fileIndexByPath.insert(key, fileIndex);
        }
        FileSummary &summary = result.files[fileIndex];
        switch (symbol.kind) {
        case SymbolKind::Text:
            summary.text += symbol.size;
            break;
        case SymbolKind::Data:
            summary.data += symbol.size;
            break;
        case SymbolKind::Bss:
            summary.bss += symbol.size;
            break;
        }
        summary.symbolIndices.append(symbolIndex);
    }
    std::sort(result.files.begin(), result.files.end(),
              [](const FileSummary &left, const FileSummary &right) {
                  const QString leftName = left.file.isEmpty() ? QStringLiteral("\uffff") : left.file;
                  const QString rightName =
                          right.file.isEmpty() ? QStringLiteral("\uffff") : right.file;
                  const int cmp = QString::localeAwareCompare(leftName, rightName);
                  if (cmp != 0)
                      return cmp < 0;
                  return left.objectPath < right.objectPath;
              });

    if (out)
        *out = result;
    return true;
}

} // namespace BuildAnalysis
