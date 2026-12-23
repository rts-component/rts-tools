#include "analyzer/buildanalysis.h"

#include "flash/dwarf.h"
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

// Keil 的 Object(Section) 列可能是 main.o(.text) 或 lib.a(obj.o)；去掉节名后缀，
// 但保留压缩库成员（括号里是 .o/.obj）
QString normalizeMapObject(QString text)
{
    text = text.trimmed();
    const int open = text.lastIndexOf(QLatin1Char('('));
    if (open > 0 && text.endsWith(QLatin1Char(')'))) {
        const QString base = text.left(open);
        const QString inner = text.mid(open + 1, text.size() - open - 2);
        const QString lowerBase = base.toLower();
        const QString lowerInner = inner.toLower();
        const bool baseIsObject = lowerBase.contains(QLatin1String(".o"))
                || lowerBase.contains(QLatin1String(".obj"));
        const bool innerIsObject = lowerInner.contains(QLatin1String(".o"))
                || lowerInner.contains(QLatin1String(".obj"));
        if (baseIsObject && !innerIsObject)
            text = base;
    }
    return text;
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
        if (section.object.isEmpty())
            continue;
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
        static const QRegularExpression loadAddressPattern(QStringLiteral(
                R"(^\s*(\.[^\s]+)\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+load address\s+(0[xX][0-9A-Fa-f]+)\s*$)"));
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

            const QRegularExpressionMatch loadMatch = loadAddressPattern.match(line);
            if (loadMatch.hasMatch()) {
                quint64 address = 0;
                quint64 size = 0;
                quint64 loadAddress = 0;
                if (parseUInt(loadMatch.captured(2), &address)
                    && parseUInt(loadMatch.captured(3), &size)
                    && parseUInt(loadMatch.captured(4), &loadAddress)
                    && size > 0 && address <= 0xFFFFFFFFull && size <= 0xFFFFFFFFull
                    && loadAddress <= 0xFFFFFFFFull) {
                    InputSection section;
                    section.name = loadMatch.captured(1);
                    section.address = quint32(address);
                    section.size = quint32(size);
                    section.loadAddress = quint32(loadAddress);
                    section.hasLoadAddress = true;
                    info.inputSections.append(section);
                }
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

    // 3. Keil / armlink map：Execution Region 与 Memory Map of the image 的输入节行
    {
        static const QRegularExpression executionRegionPattern(
                QStringLiteral(R"(^\s*Execution Region\s+(\S+)\s*\(([^)]*)\))"));
        static const QRegularExpression originPattern(
                QStringLiteral(R"((?:Exec base|Base)\s*:\s*(0[xX][0-9A-Fa-f]+))"));
        static const QRegularExpression sizePattern(
                QStringLiteral(R"(\bSize\s*:\s*(0[xX][0-9A-Fa-f]+))"));
        static const QRegularExpression maxPattern(
                QStringLiteral(R"(\bMax\s*:\s*(0[xX][0-9A-Fa-f]+))"));
        static const QRegularExpression sectionPattern(QStringLiteral(
                R"(^\s*(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(\S+)\s+(\S+)\s+(\d+)\s+(\*?)\s*(\S+)\s+(.+?)\s*$)"));

        for (const QString &rawLine : lines) {
            QString line = rawLine;
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);

            const QRegularExpressionMatch regionMatch = executionRegionPattern.match(line);
            if (regionMatch.hasMatch()) {
                const QString inside = regionMatch.captured(2);
                const QRegularExpressionMatch originMatch = originPattern.match(inside);
                const QRegularExpressionMatch sizeMatch = sizePattern.match(inside);
                const QRegularExpressionMatch maxMatch = maxPattern.match(inside);
                quint64 origin = 0;
                quint64 size = 0;
                quint64 maxSize = 0;
                if (originMatch.hasMatch() && parseUInt(originMatch.captured(1), &origin)
                    && parseUInt(sizeMatch.hasMatch() ? sizeMatch.captured(1) : QString(), &size)) {
                    if (maxMatch.hasMatch())
                        parseUInt(maxMatch.captured(1), &maxSize);
                    // Max 是 scatter 文件里区域的上限；没有或为 0xffffffff 时退回已用大小
                    quint64 length = 0;
                    if (maxSize > 0 && maxSize < 0xFFFFFFFFull)
                        length = maxSize;
                    else
                        length = size;
                    if (length > 0 && origin <= 0xFFFFFFFFull && length <= 0xFFFFFFFFull) {
                        MemoryRegionConfig region;
                        region.name = regionMatch.captured(1);
                        region.origin = quint32(origin);
                        region.length = quint32(length);
                        info.regions.append(region);
                    }
                }
                continue;
            }

            const QRegularExpressionMatch sectionMatch = sectionPattern.match(line);
            if (!sectionMatch.hasMatch())
                continue;
            quint64 address = 0;
            quint64 size = 0;
            if (!parseUInt(sectionMatch.captured(1), &address)
                || !parseUInt(sectionMatch.captured(3), &size)
                || address > 0xFFFFFFFFull || size == 0 || size > 0xFFFFFFFFull) {
                continue;
            }
            const QString object = normalizeMapObject(cleanObjectField(sectionMatch.captured(9)));
            if (object.isEmpty() || !looksLikeObjectFile(object))
                continue;
            InputSection input;
            input.name = sectionMatch.captured(8);
            input.address = quint32(address);
            input.size = quint32(size);
            quint64 loadAddress = 0;
            if (parseUInt(sectionMatch.captured(2), &loadAddress)
                && loadAddress <= 0xFFFFFFFFull) {
                input.loadAddress = quint32(loadAddress);
                input.hasLoadAddress = true;
            }
            input.object = object;
            info.inputSections.append(input);
        }
    }

    // 4. Keil Image Symbol Table：无 ELF 符号表时可用，也能给边界符号补目标文件归属
    {
        static const QRegularExpression symbolRowPattern(QStringLiteral(
                R"(^\s+(\S+)\s+(0[xX][0-9A-Fa-f]+)\s+(.+?)\s+(\d+|0[xX][0-9A-Fa-f]+)\s+(\S+)\s*$)"));
        bool inSymbolTable = false;
        for (const QString &rawLine : lines) {
            QString line = rawLine;
            if (line.endsWith(QLatin1Char('\r')))
                line.chop(1);
            const QString trimmed = line.trimmed();
            if (trimmed.startsWith(QLatin1String("Image Symbol Table"))) {
                inSymbolTable = true;
                continue;
            }
            if (!inSymbolTable)
                continue;
            if (trimmed.startsWith(QLatin1String("Memory Map of the image"))
                || trimmed.startsWith(QLatin1String("Image component sizes"))) {
                inSymbolTable = false;
                continue;
            }
            const QRegularExpressionMatch match = symbolRowPattern.match(line);
            if (!match.hasMatch())
                continue;
            quint64 address = 0;
            quint64 size = 0;
            if (!parseUInt(match.captured(2), &address)
                || !parseUInt(match.captured(4), &size)
                || address > 0xFFFFFFFFull) {
                continue;
            }
            const QString kind = match.captured(3);
            if ((kind.contains(QLatin1String("Code")) || kind.contains(QLatin1String("Thumb")))
                && (address & 1)) {
                address &= ~quint64(1);
            }
            QString object = normalizeMapObject(cleanObjectField(match.captured(5)));
            if (!object.isEmpty() && !looksLikeObjectFile(object))
                object.clear();
            MapSymbol symbol;
            symbol.name = match.captured(1);
            symbol.address = quint32(address);
            symbol.size = size;
            symbol.object = object;
            info.symbols.append(symbol);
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
        if (section.type != ElfSection::kTypeNoBits) {
            // 节文件内容位于某个 PT_LOAD 段中时，用 p_paddr + 段内偏移得到 LMA
            for (const ElfSegment &segment : elf.segments) {
                if (segment.type != ElfSegment::kTypeLoad || segment.fileSize == 0)
                    continue;
                const quint64 sectionStart = section.offset;
                const quint64 sectionEnd = sectionStart + section.size;
                const quint64 segmentStart = segment.offset;
                const quint64 segmentEnd = segmentStart + segment.fileSize;
                if (sectionStart < segmentStart || sectionEnd > segmentEnd)
                    continue;
                const quint64 loadAddress =
                        quint64(segment.physicalAddress) + (sectionStart - segmentStart);
                if (loadAddress <= 0xFFFFFFFFull) {
                    build.loadAddress = quint32(loadAddress);
                    build.hasLoadAddress = true;
                }
                if (build.hasLoadAddress)
                    break;
            }
            // 没有可用的 ELF 程序头时，使用 MAP 中记录的加载地址（GNU/Keil）
            if (!build.hasLoadAddress) {
                const InputSection *bestLoad = nullptr;
                for (const InputSection &input : map.inputSections) {
                    if (!input.hasLoadAddress || build.address < input.address)
                        continue;
                    if (quint64(build.address) >= quint64(input.address) + input.size)
                        continue;
                    if (!bestLoad || input.size < bestLoad->size)
                        bestLoad = &input;
                }
                if (bestLoad) {
                    build.loadAddress = bestLoad->loadAddress;
                    build.hasLoadAddress = true;
                }
            }
        }
        elfSectionToBuild[i] = result.sections.size();
        result.sections.append(build);
    }

    // 没有 MAP（或 map 覆盖不到）时，用 DWARF 调试信息把符号归到源文件
    DwarfSourceIndex sourceIndex;
    bool sourceIndexLoaded = false;
    auto resolveDwarfSource = [&elf, &sourceIndex, &sourceIndexLoaded](quint32 address) {
        if (!sourceIndexLoaded) {
            sourceIndex = parseDwarfSources(elf);
            sourceIndexLoaded = true;
        }
        const QString variableFile = sourceIndex.variables.value(address);
        if (!variableFile.isEmpty())
            return variableFile;
        return sourceIndex.fileForAddress(address);
    };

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
        const QString sourceFile = objectPath.isEmpty() ? resolveDwarfSource(address) : QString();

        BuildSymbol item;
        item.name = symbol.name;
        item.address = address;
        item.size = symbol.size;
        item.kind = result.sections.at(buildSectionIndex).kind;
        item.section = result.sections.at(buildSectionIndex).name;
        item.objectPath = objectPath;
        item.file = displayFileName(objectPath);
        if (item.file.isEmpty())
            item.file = sourceFile;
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
            const QString sourceFile =
                    objectPath.isEmpty() ? resolveDwarfSource(mapSymbol.address) : QString();
            BuildSymbol item;
            item.name = mapSymbol.name;
            item.address = mapSymbol.address;
            item.size = mapSymbol.size;
            item.kind = result.sections.at(sectionIndex).kind;
            item.section = result.sections.at(sectionIndex).name;
            item.objectPath = objectPath;
            item.file = displayFileName(objectPath);
            if (item.file.isEmpty())
                item.file = sourceFile;
            const int symbolIndex = result.symbols.size();
            result.symbols.append(item);
            result.sections[sectionIndex].symbolIndices.append(symbolIndex);
        }
    }

    // 内存区域：优先用 map 的 Memory Configuration，否则从 ELF 节范围推断
    if (map.regions.isEmpty()) {
        bool flashFound = false;
        bool ramFound = false;
        quint32 flashOrigin = 0;
        quint32 ramOrigin = 0;
        quint64 flashEnd = 0;
        quint64 ramEnd = 0;
        auto includeRange = [](bool *found, quint32 *origin, quint64 *end, quint32 address,
                               quint64 size) {
            if (!*found || address < *origin)
                *origin = address;
            *end = qMax(*end, quint64(address) + size);
            *found = true;
        };
        for (const BuildSection &section : result.sections) {
            if (section.kind == SymbolKind::Text)
                includeRange(&flashFound, &flashOrigin, &flashEnd, section.address, section.size);
            else
                includeRange(&ramFound, &ramOrigin, &ramEnd, section.address, section.size);
        }
        // .data 等有初始值的节虽然执行地址在 RAM，镜像仍占用 FLASH
        for (const BuildSection &section : result.sections) {
            if (!section.hasLoadAddress || section.elfType == ElfSection::kTypeNoBits)
                continue;
            if (section.loadAddress == section.address)
                continue;
            const quint64 loadAddress = section.loadAddress;
            if (ramFound && loadAddress >= ramOrigin && loadAddress < ramEnd)
                continue;
            includeRange(&flashFound, &flashOrigin, &flashEnd, section.loadAddress, section.size);
        }
        auto appendInferred = [&result](const QString &name, bool found, quint32 origin,
                                        quint64 end) {
            if (!found)
                return;
            MemoryRegion region;
            region.name = name;
            region.origin = origin;
            region.length = end > origin ? end - origin : 0;
            result.regions.append(region);
        };
        appendInferred(QStringLiteral("FLASH"), flashFound, flashOrigin, flashEnd);
        appendInferred(QStringLiteral("RAM"), ramFound, ramOrigin, ramEnd);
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

    QVector<int> sectionRegionIndices(result.sections.size(), -1);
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
        sectionRegionIndices[sectionIndex] = regionIndex;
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
            sectionRegionIndices[sectionIndex] = otherIndex;
        }
    }

    // 有初始值的节（如 .data）的加载地址落在另一个区域时，把镜像大小计入那个区域
    for (int sectionIndex = 0; sectionIndex < result.sections.size(); ++sectionIndex) {
        const BuildSection &section = result.sections.at(sectionIndex);
        if (!section.hasLoadAddress || section.elfType == ElfSection::kTypeNoBits)
            continue;
        if (section.loadAddress == section.address)
            continue;
        int loadRegionIndex = -1;
        for (int i = 0; i < result.regions.size(); ++i) {
            const MemoryRegion &region = result.regions.at(i);
            if (region.length == 0)
                continue;
            if (quint64(section.loadAddress) >= region.origin
                && quint64(section.loadAddress) < quint64(region.origin) + region.length) {
                loadRegionIndex = i;
                break;
            }
        }
        if (loadRegionIndex < 0
            || loadRegionIndex == sectionRegionIndices.at(sectionIndex)) {
            continue;
        }
        MemoryRegion &loadRegion = result.regions[loadRegionIndex];
        loadRegion.used += section.size;
        loadRegion.loadSectionIndices.append(sectionIndex);
    }

    // 按目标文件汇总 text/data/bss
    QHash<QString, int> fileIndexByPath;
    for (int symbolIndex = 0; symbolIndex < result.symbols.size(); ++symbolIndex) {
        const BuildSymbol &symbol = result.symbols.at(symbolIndex);
        const QString key = symbol.objectPath.isEmpty() ? symbol.file : symbol.objectPath;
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
