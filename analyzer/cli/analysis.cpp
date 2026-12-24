#include "analyzer/cli/analysis.h"

#include "analyzer/cli/dwarf.h"
#include "analyzer/cli/elf32.h"

#include <algorithm>
#include <limits>
#include <regex>
#include <unordered_map>
#include <unordered_set>

namespace MemCli {
namespace {

constexpr uint32_t kFlagWrite = 1;

bool isSpace(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

std::string trimmed(const std::string &text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isSpace(text[begin]))
        ++begin;
    while (end > begin && isSpace(text[end - 1]))
        --end;
    return text.substr(begin, end - begin);
}

std::string toLowerAscii(std::string text)
{
    for (char &ch : text) {
        if (ch >= 'A' && ch <= 'Z')
            ch = char(ch - 'A' + 'a');
    }
    return text;
}

bool startsWith(const std::string &text, const char *prefix)
{
    const std::size_t length = std::char_traits<char>::length(prefix);
    return text.size() >= length && text.compare(0, length, prefix) == 0;
}

bool contains(const std::string &text, const char *needle)
{
    return text.find(needle) != std::string::npos;
}

bool endsWithChar(const std::string &text, char ch)
{
    return !text.empty() && text.back() == ch;
}

bool parseUInt(const std::string &text, uint64_t *out)
{
    const std::string value = trimmed(text);
    if (value.empty())
        return false;
    bool hex = false;
    std::size_t pos = 0;
    if (value.size() >= 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) {
        hex = true;
        pos = 2;
    }
    if (pos >= value.size())
        return false;
    const uint64_t base = hex ? 16 : 10;
    uint64_t result = 0;
    for (; pos < value.size(); ++pos) {
        const char ch = value[pos];
        int digit = -1;
        if (ch >= '0' && ch <= '9')
            digit = ch - '0';
        else if (hex && ch >= 'a' && ch <= 'f')
            digit = ch - 'a' + 10;
        else if (hex && ch >= 'A' && ch <= 'F')
            digit = ch - 'A' + 10;
        if (digit < 0 || uint64_t(digit) >= base)
            return false;
        if (result > (std::numeric_limits<uint64_t>::max() - uint64_t(digit)) / base)
            return false;
        result = result * base + uint64_t(digit);
    }
    if (out)
        *out = result;
    return true;
}

bool looksLikeObjectFile(const std::string &text)
{
    const std::string value = trimmed(text);
    if (value.empty() || contains(value, "="))
        return false;
    const std::string lower = toLowerAscii(value);
    return contains(lower, ".o") || contains(lower, ".obj") || contains(lower, ".a(");
}

std::string cleanObjectField(std::string text)
{
    text = trimmed(text);
    static const std::regex suffix(
            R"(\s*\(\s*size before relaxing\s*\)\s*$)");
    text = std::regex_replace(text, suffix, "");
    return trimmed(text);
}

// Keil 的 Object(Section) 列可能是 main.o(.text) 或 lib.a(obj.o)；去掉节名后缀，
// 但保留压缩库成员（括号里是 .o/.obj）
std::string normalizeMapObject(std::string text)
{
    text = trimmed(text);
    const std::size_t open = text.find_last_of('(');
    if (open != std::string::npos && open > 0 && endsWithChar(text, ')')) {
        const std::string base = text.substr(0, open);
        const std::string inner = text.substr(open + 1, text.size() - open - 2);
        const std::string lowerBase = toLowerAscii(base);
        const std::string lowerInner = toLowerAscii(inner);
        const bool baseIsObject = contains(lowerBase, ".o") || contains(lowerBase, ".obj");
        const bool innerIsObject = contains(lowerInner, ".o") || contains(lowerInner, ".obj");
        if (baseIsObject && !innerIsObject)
            text = base;
    }
    return text;
}

std::string baseName(std::string path)
{
    for (char &ch : path) {
        if (ch == '\\')
            ch = '/';
    }
    const std::size_t slash = path.find_last_of('/');
    return slash != std::string::npos ? path.substr(slash + 1) : path;
}

std::string displayFileName(const std::string &objectPath)
{
    if (objectPath.empty())
        return {};
    const std::size_t open = objectPath.find_last_of('(');
    if (open != std::string::npos && open > 0 && endsWithChar(objectPath, ')')) {
        const std::string member = objectPath.substr(open + 1, objectPath.size() - open - 2);
        const std::string memberName = baseName(member);
        if (!memberName.empty())
            return memberName;
    }
    return baseName(objectPath);
}

std::vector<std::string> splitLines(const std::string &data)
{
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (true) {
        const std::size_t pos = data.find('\n', start);
        if (pos == std::string::npos) {
            lines.push_back(data.substr(start));
            break;
        }
        lines.push_back(data.substr(start, pos - start));
        start = pos + 1;
    }
    return lines;
}

SymbolKind classifySection(const ElfSection &section)
{
    if (!(section.flags & kFlagWrite))
        return SymbolKind::Text;
    if (section.type == ElfSection::kTypeNoBits)
        return SymbolKind::Bss;
    return SymbolKind::Data;
}

const InputSection *findInputSection(const std::vector<InputSection> &sections, uint32_t address)
{
    const InputSection *best = nullptr;
    for (const InputSection &section : sections) {
        if (section.object.empty())
            continue;
        if (address < section.address)
            continue;
        if (uint64_t(address) >= uint64_t(section.address) + uint64_t(section.size))
            continue;
        if (!best || section.size < best->size)
            best = &section;
    }
    return best;
}

std::string mapObjectForSymbol(const MapInfo &map, const std::string &name, uint32_t address)
{
    for (const MapSymbol &symbol : map.symbols) {
        if (symbol.address == address && symbol.name == name && !symbol.object.empty())
            return symbol.object;
    }
    return {};
}

int sectionIndexForAddress(const std::vector<BuildSection> &sections, uint32_t address)
{
    int best = -1;
    for (int i = 0; i < int(sections.size()); ++i) {
        const BuildSection &section = sections[std::size_t(i)];
        if (address < section.address)
            continue;
        if (uint64_t(address) >= uint64_t(section.address) + section.size)
            continue;
        if (best < 0 || section.size < sections[std::size_t(best)].size)
            best = i;
    }
    return best;
}

} // namespace

bool parseMap(const std::string &data, MapInfo *out, std::string *error)
{
    if (error)
        error->clear();
    const std::vector<std::string> lines = splitLines(data);

    MapInfo info;

    // 1. Memory Configuration 表：Name Origin Length Attributes
    {
        bool inMemoryConfig = false;
        bool headerSeen = false;
        bool haveRegion = false;
        static const std::regex regionPattern(
                R"(^\s*(\S+)\s+(0[xX][0-9A-Fa-f]+|\d+)\s+(0[xX][0-9A-Fa-f]+|\d+)(?:\s+(.*?))?\s*$)");
        for (const std::string &rawLine : lines) {
            const std::string line = trimmed(rawLine);
            if (!inMemoryConfig) {
                if (contains(line, "Memory Configuration")) {
                    inMemoryConfig = true;
                    headerSeen = false;
                    haveRegion = false;
                }
                continue;
            }
            if (!headerSeen) {
                if (startsWith(line, "Name") && contains(line, "Origin")
                    && contains(line, "Length")) {
                    headerSeen = true;
                } else if (startsWith(line, "Linker script")) {
                    inMemoryConfig = false;
                }
                continue;
            }
            if (line.empty()) {
                if (haveRegion)
                    inMemoryConfig = false;
                continue;
            }
            if (startsWith(line, "Linker script")) {
                inMemoryConfig = false;
                continue;
            }
            std::smatch match;
            if (!std::regex_match(rawLine, match, regionPattern)) {
                if (haveRegion)
                    inMemoryConfig = false;
                continue;
            }
            const std::string name = match[1].str();
            uint64_t origin = 0;
            uint64_t length = 0;
            if (name == "*default*" || !parseUInt(match[2].str(), &origin)
                || !parseUInt(match[3].str(), &length)) {
                continue;
            }
            // 默认区域长度为 0xffffffff，只是兜底范围，不代表真实内存
            if (length == 0 || length >= 0xFFFFFFFFull)
                continue;
            MemoryRegionConfig region;
            region.name = name;
            region.origin = uint32_t(origin);
            region.length = uint32_t(length);
            region.attributes = match[4].matched ? trimmed(match[4].str()) : std::string();
            info.regions.push_back(std::move(region));
            haveRegion = true;
        }
    }

    // 2. Linker script and memory map：输入节（含目标文件）与符号行
    {
        static const std::regex inputSectionPattern(
                R"(^\s+(\.[^\s]+|COMMON)\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(.+?)\s*$)");
        static const std::regex loadAddressPattern(
                R"(^\s*(\.[^\s]+)\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+load address\s+(0[xX][0-9A-Fa-f]+)\s*$)");
        static const std::regex wrappedInputPattern(
                R"(^\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(.+?)\s*$)");
        static const std::regex pendingSectionPattern(
                R"(^\s+(\.[^\s]+)\s*$)");
        static const std::regex symbolPattern(
                R"(^\s+(0[xX][0-9A-Fa-f]+)\s+([A-Za-z_.$][A-Za-z0-9_.$]*)\s*$)");

        std::string pendingSection;
        std::string currentObject;
        uint64_t currentAddress = 0;
        uint64_t currentSize = 0;

        auto addInputSection = [&info, &currentObject, &currentAddress, &currentSize](
                                       const std::string &name, uint64_t address, uint64_t size,
                                       const std::string &object) {
            if (size == 0 || address > 0xFFFFFFFFull || size > 0xFFFFFFFFull)
                return;
            InputSection section;
            section.name = name;
            section.address = uint32_t(address);
            section.size = uint32_t(size);
            section.object = cleanObjectField(object);
            info.inputSections.push_back(section);
            currentObject = section.object;
            currentAddress = address;
            currentSize = size;
        };

        for (const std::string &rawLine : lines) {
            std::string line = rawLine;
            if (endsWithChar(line, '\r'))
                line.pop_back();
            if (trimmed(line).empty()) {
                pendingSection.clear();
                continue;
            }

            std::smatch loadMatch;
            if (std::regex_match(line, loadMatch, loadAddressPattern)) {
                uint64_t address = 0;
                uint64_t size = 0;
                uint64_t loadAddress = 0;
                if (parseUInt(loadMatch[2].str(), &address)
                    && parseUInt(loadMatch[3].str(), &size)
                    && parseUInt(loadMatch[4].str(), &loadAddress)
                    && size > 0 && address <= 0xFFFFFFFFull && size <= 0xFFFFFFFFull
                    && loadAddress <= 0xFFFFFFFFull) {
                    InputSection section;
                    section.name = loadMatch[1].str();
                    section.address = uint32_t(address);
                    section.size = uint32_t(size);
                    section.loadAddress = uint32_t(loadAddress);
                    section.hasLoadAddress = true;
                    info.inputSections.push_back(std::move(section));
                }
                pendingSection.clear();
                continue;
            }

            std::smatch inputMatch;
            const bool inputMatched = std::regex_match(line, inputMatch, inputSectionPattern);
            const std::string inputObject =
                    inputMatched ? cleanObjectField(inputMatch[4].str()) : std::string();
            if (inputMatched && looksLikeObjectFile(inputObject)) {
                uint64_t address = 0;
                uint64_t size = 0;
                if (parseUInt(inputMatch[2].str(), &address)
                    && parseUInt(inputMatch[3].str(), &size)) {
                    addInputSection(inputMatch[1].str(), address, size, inputObject);
                }
                pendingSection.clear();
                continue;
            }

            if (!pendingSection.empty()) {
                std::smatch wrappedMatch;
                if (std::regex_match(line, wrappedMatch, wrappedInputPattern)) {
                    const std::string object = cleanObjectField(wrappedMatch[3].str());
                    uint64_t address = 0;
                    uint64_t size = 0;
                    if (looksLikeObjectFile(object) && parseUInt(wrappedMatch[1].str(), &address)
                        && parseUInt(wrappedMatch[2].str(), &size)) {
                        addInputSection(pendingSection, address, size, object);
                        pendingSection.clear();
                        continue;
                    }
                }
                pendingSection.clear();
            }

            std::smatch pendingMatch;
            if (std::regex_match(line, pendingMatch, pendingSectionPattern)) {
                pendingSection = pendingMatch[1].str();
                continue;
            }

            std::smatch symbolMatch;
            if (std::regex_match(line, symbolMatch, symbolPattern)) {
                uint64_t address = 0;
                if (!parseUInt(symbolMatch[1].str(), &address) || address > 0xFFFFFFFFull)
                    continue;
                MapSymbol symbol;
                symbol.name = symbolMatch[2].str();
                symbol.address = uint32_t(address);
                if (!currentObject.empty() && address >= currentAddress
                    && (address < currentAddress + currentSize
                        || (currentSize == 0 && address == currentAddress))) {
                    symbol.object = currentObject;
                }
                info.symbols.push_back(std::move(symbol));
            }
        }
    }

    // 3. Keil / armlink map：Execution Region 与 Memory Map of the image 的输入节行
    {
        static const std::regex executionRegionPattern(
                R"(^\s*Execution Region\s+(\S+)\s*\(([^)]*)\))");
        static const std::regex originPattern(
                R"((?:Exec base|Base)\s*:\s*(0[xX][0-9A-Fa-f]+))");
        static const std::regex sizePattern(
                R"(\bSize\s*:\s*(0[xX][0-9A-Fa-f]+))");
        static const std::regex maxPattern(
                R"(\bMax\s*:\s*(0[xX][0-9A-Fa-f]+))");
        static const std::regex sectionPattern(
                R"(^\s*(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(0[xX][0-9A-Fa-f]+)\s+(\S+)\s+(\S+)\s+(\d+)\s+(\*?)\s*(\S+)\s+(.+?)\s*$)");

        for (const std::string &rawLine : lines) {
            std::string line = rawLine;
            if (endsWithChar(line, '\r'))
                line.pop_back();

            std::smatch regionMatch;
            if (std::regex_search(line, regionMatch, executionRegionPattern)) {
                const std::string inside = regionMatch[2].str();
                std::smatch originMatch;
                std::smatch sizeMatch;
                std::smatch maxMatch;
                const bool hasOrigin = std::regex_search(inside, originMatch, originPattern);
                const bool hasSize = std::regex_search(inside, sizeMatch, sizePattern);
                const bool hasMax = std::regex_search(inside, maxMatch, maxPattern);
                uint64_t origin = 0;
                uint64_t size = 0;
                uint64_t maxSize = 0;
                if (hasOrigin && parseUInt(originMatch[1].str(), &origin)
                    && parseUInt(hasSize ? sizeMatch[1].str() : std::string(), &size)) {
                    if (hasMax)
                        parseUInt(maxMatch[1].str(), &maxSize);
                    // Max 是 scatter 文件里区域的上限；没有或为 0xffffffff 时退回已用大小
                    uint64_t length = 0;
                    if (maxSize > 0 && maxSize < 0xffffffffull)
                        length = maxSize;
                    else
                        length = size;
                    if (length > 0 && origin <= 0xFFFFFFFFull && length <= 0xFFFFFFFFull) {
                        MemoryRegionConfig region;
                        region.name = regionMatch[1].str();
                        region.origin = uint32_t(origin);
                        region.length = uint32_t(length);
                        info.regions.push_back(std::move(region));
                    }
                }
                continue;
            }

            std::smatch sectionMatch;
            if (!std::regex_match(line, sectionMatch, sectionPattern))
                continue;
            uint64_t address = 0;
            uint64_t size = 0;
            if (!parseUInt(sectionMatch[1].str(), &address)
                || !parseUInt(sectionMatch[3].str(), &size)
                || address > 0xFFFFFFFFull || size == 0 || size > 0xFFFFFFFFull) {
                continue;
            }
            const std::string object = normalizeMapObject(cleanObjectField(sectionMatch[9].str()));
            if (object.empty() || !looksLikeObjectFile(object))
                continue;
            InputSection input;
            input.name = sectionMatch[8].str();
            input.address = uint32_t(address);
            input.size = uint32_t(size);
            uint64_t loadAddress = 0;
            if (parseUInt(sectionMatch[2].str(), &loadAddress)
                && loadAddress <= 0xFFFFFFFFull) {
                input.loadAddress = uint32_t(loadAddress);
                input.hasLoadAddress = true;
            }
            input.object = object;
            info.inputSections.push_back(std::move(input));
        }
    }

    // 4. Keil Image Symbol Table：无 ELF 符号表时可用，也能给边界符号补目标文件归属
    {
        static const std::regex symbolRowPattern(
                R"(^\s+(\S+)\s+(0[xX][0-9A-Fa-f]+)\s+(.+?)\s+(\d+|0[xX][0-9A-Fa-f]+)\s+(\S+)\s*$)");
        bool inSymbolTable = false;
        for (const std::string &rawLine : lines) {
            std::string line = rawLine;
            if (endsWithChar(line, '\r'))
                line.pop_back();
            const std::string lineTrimmed = trimmed(line);
            if (startsWith(lineTrimmed, "Image Symbol Table")) {
                inSymbolTable = true;
                continue;
            }
            if (!inSymbolTable)
                continue;
            if (startsWith(lineTrimmed, "Memory Map of the image")
                || startsWith(lineTrimmed, "Image component sizes")) {
                inSymbolTable = false;
                continue;
            }
            std::smatch match;
            if (!std::regex_match(line, match, symbolRowPattern))
                continue;
            uint64_t address = 0;
            uint64_t size = 0;
            if (!parseUInt(match[2].str(), &address) || !parseUInt(match[4].str(), &size)
                || address > 0xFFFFFFFFull) {
                continue;
            }
            const std::string kind = match[3].str();
            if ((contains(kind, "Code") || contains(kind, "Thumb")) && (address & 1))
                address &= ~uint64_t(1);
            std::string object = normalizeMapObject(cleanObjectField(match[5].str()));
            if (!object.empty() && !looksLikeObjectFile(object))
                object.clear();
            MapSymbol symbol;
            symbol.name = match[1].str();
            symbol.address = uint32_t(address);
            symbol.size = size;
            symbol.object = std::move(object);
            info.symbols.push_back(std::move(symbol));
        }
    }

    if (out)
        *out = std::move(info);
    return true;
}

bool analyze(const std::string &elfData, const std::string &mapData, BuildAnalysis *out,
             std::string *error)
{
    auto fail = [error](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };
    if (elfData.empty())
        return fail("ELF file is empty");

    Elf32 elf;
    if (!Elf32::parse(elfData, &elf, error))
        return false;

    MapInfo map;
    if (!mapData.empty())
        parseMap(mapData, &map);

    BuildAnalysis result;
    if (mapData.empty()) {
        result.warnings.emplace_back(
                "No map file loaded; memory regions were inferred from ELF sections");
    } else if (map.regions.empty()) {
        result.warnings.emplace_back(
                "No memory configuration found in map file; regions were inferred");
    }

    // 分配节（只要 SHF_ALLOC 的节；调试节、符号表等不占运行时内存）
    std::vector<int> elfSectionToBuild(elf.sections.size(), -1);
    for (int i = 0; i < int(elf.sections.size()); ++i) {
        const ElfSection &section = elf.sections[std::size_t(i)];
        if (section.size == 0 || section.name.empty()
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
                const uint64_t sectionStart = section.offset;
                const uint64_t sectionEnd = sectionStart + section.size;
                const uint64_t segmentStart = segment.offset;
                const uint64_t segmentEnd = segmentStart + segment.fileSize;
                if (sectionStart < segmentStart || sectionEnd > segmentEnd)
                    continue;
                const uint64_t loadAddress =
                        uint64_t(segment.physicalAddress) + (sectionStart - segmentStart);
                if (loadAddress <= 0xFFFFFFFFull) {
                    build.loadAddress = uint32_t(loadAddress);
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
                    if (uint64_t(build.address) >= uint64_t(input.address) + input.size)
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
        elfSectionToBuild[std::size_t(i)] = int(result.sections.size());
        result.sections.push_back(std::move(build));
    }

    // 没有 MAP（或 map 覆盖不到）时，用 DWARF 调试信息把符号归到源文件
    DwarfSourceIndex sourceIndex;
    bool sourceIndexLoaded = false;
    auto resolveDwarfSource = [&elf, &sourceIndex, &sourceIndexLoaded](uint32_t address) {
        if (!sourceIndexLoaded) {
            sourceIndex = parseDwarfSources(elf);
            sourceIndexLoaded = true;
        }
        const auto variable = sourceIndex.variables.find(address);
        if (variable != sourceIndex.variables.end() && !variable->second.empty())
            return variable->second;
        return sourceIndex.fileForAddress(address);
    };

    // ELF 符号表：符号所属节已知，按地址在 map 的输入节里找到目标文件
    for (const ElfSymbol &symbol : elf.symbols) {
        if (symbol.name.empty() || symbol.name[0] == '$')
            continue;
        if (symbol.type == 3 || symbol.type == 4) // STT_SECTION / STT_FILE
            continue;
        if (symbol.sectionIndex == 0 || symbol.sectionIndex >= elf.sections.size())
            continue;
        const int buildSectionIndex = elfSectionToBuild[std::size_t(symbol.sectionIndex)];
        if (buildSectionIndex < 0)
            continue;

        uint32_t address = symbol.value;
        // ARM Thumb 函数符号的 bit0 是状态位，不是地址的一部分
        if (symbol.type == ElfSymbol::kTypeFunc)
            address &= ~uint32_t(1);

        std::string objectPath;
        if (const InputSection *input = findInputSection(map.inputSections, address))
            objectPath = input->object;
        else
            objectPath = mapObjectForSymbol(map, symbol.name, address);
        const std::string sourceFile =
                objectPath.empty() ? resolveDwarfSource(address) : std::string();

        BuildSymbol item;
        item.name = symbol.name;
        item.address = address;
        item.size = symbol.size;
        item.kind = result.sections[std::size_t(buildSectionIndex)].kind;
        item.section = result.sections[std::size_t(buildSectionIndex)].name;
        item.objectPath = objectPath;
        item.file = displayFileName(objectPath);
        if (item.file.empty())
            item.file = sourceFile;
        item.type = symbol.type;
        item.binding = symbol.binding;
        const int symbolIndex = int(result.symbols.size());
        result.symbols.push_back(std::move(item));
        result.sections[std::size_t(buildSectionIndex)].symbolIndices.push_back(symbolIndex);
    }

    // ELF 被 strip 掉符号表时，退回使用 map 里记录的符号名（大小未知）
    if (result.symbols.empty() && !map.symbols.empty()) {
        std::unordered_set<std::string> seen;
        for (const MapSymbol &mapSymbol : map.symbols) {
            if (mapSymbol.name.empty() || mapSymbol.name[0] == '$')
                continue;
            const int sectionIndex = sectionIndexForAddress(result.sections, mapSymbol.address);
            if (sectionIndex < 0)
                continue;
            const std::string key = mapSymbol.name + '@' + std::to_string(mapSymbol.address);
            if (seen.count(key))
                continue;
            seen.insert(key);

            std::string objectPath = mapSymbol.object;
            if (objectPath.empty()) {
                if (const InputSection *input =
                            findInputSection(map.inputSections, mapSymbol.address)) {
                    objectPath = input->object;
                }
            }
            const std::string sourceFile =
                    objectPath.empty() ? resolveDwarfSource(mapSymbol.address) : std::string();
            BuildSymbol item;
            item.name = mapSymbol.name;
            item.address = mapSymbol.address;
            item.size = mapSymbol.size;
            item.kind = result.sections[std::size_t(sectionIndex)].kind;
            item.section = result.sections[std::size_t(sectionIndex)].name;
            item.objectPath = objectPath;
            item.file = displayFileName(objectPath);
            if (item.file.empty())
                item.file = sourceFile;
            const int symbolIndex = int(result.symbols.size());
            result.symbols.push_back(std::move(item));
            result.sections[std::size_t(sectionIndex)].symbolIndices.push_back(symbolIndex);
        }
    }

    // 内存区域：优先用 map 的 Memory Configuration，否则从 ELF 节范围推断
    if (map.regions.empty()) {
        bool flashFound = false;
        bool ramFound = false;
        uint32_t flashOrigin = 0;
        uint32_t ramOrigin = 0;
        uint64_t flashEnd = 0;
        uint64_t ramEnd = 0;
        auto includeRange = [](bool *found, uint32_t *origin, uint64_t *end, uint32_t address,
                               uint64_t size) {
            if (!*found || address < *origin)
                *origin = address;
            *end = std::max(*end, uint64_t(address) + size);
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
            const uint64_t loadAddress = section.loadAddress;
            if (ramFound && loadAddress >= ramOrigin && loadAddress < ramEnd)
                continue;
            includeRange(&flashFound, &flashOrigin, &flashEnd, section.loadAddress, section.size);
        }
        auto appendInferred = [&result](const std::string &name, bool found, uint32_t origin,
                                        uint64_t end) {
            if (!found)
                return;
            MemoryRegion region;
            region.name = name;
            region.origin = origin;
            region.length = end > origin ? end - origin : 0;
            result.regions.push_back(std::move(region));
        };
        appendInferred("FLASH", flashFound, flashOrigin, flashEnd);
        appendInferred("RAM", ramFound, ramOrigin, ramEnd);
    } else {
        for (const MemoryRegionConfig &config : map.regions) {
            MemoryRegion region;
            region.name = config.name;
            region.origin = config.origin;
            region.length = config.length;
            region.attributes = config.attributes;
            result.regions.push_back(std::move(region));
        }
    }

    std::vector<int> sectionRegionIndices(result.sections.size(), -1);
    std::vector<int> unassignedSections;
    for (int sectionIndex = 0; sectionIndex < int(result.sections.size()); ++sectionIndex) {
        BuildSection &section = result.sections[std::size_t(sectionIndex)];
        int regionIndex = -1;
        for (int i = 0; i < int(result.regions.size()); ++i) {
            const MemoryRegion &region = result.regions[std::size_t(i)];
            if (region.length == 0)
                continue;
            if (uint64_t(section.address) >= region.origin
                && uint64_t(section.address) < uint64_t(region.origin) + region.length) {
                regionIndex = i;
                break;
            }
        }
        if (regionIndex < 0) {
            unassignedSections.push_back(sectionIndex);
            continue;
        }
        MemoryRegion &region = result.regions[std::size_t(regionIndex)];
        section.region = region.name;
        region.sectionIndices.push_back(sectionIndex);
        region.used += section.size;
        sectionRegionIndices[std::size_t(sectionIndex)] = regionIndex;
    }

    // map 区域覆盖不到的节放到 Other，避免直接丢掉
    if (!unassignedSections.empty()) {
        bool found = false;
        uint32_t origin = 0;
        uint64_t end = 0;
        for (int sectionIndex : unassignedSections) {
            const BuildSection &section = result.sections[std::size_t(sectionIndex)];
            if (!found || section.address < origin)
                origin = section.address;
            end = std::max(end, uint64_t(section.address) + section.size);
            found = true;
        }
        MemoryRegion other;
        other.name = "Other";
        other.origin = origin;
        other.length = end > origin ? end - origin : 0;
        const int otherIndex = int(result.regions.size());
        result.regions.push_back(other);
        for (int sectionIndex : unassignedSections) {
            BuildSection &section = result.sections[std::size_t(sectionIndex)];
            section.region = other.name;
            result.regions[std::size_t(otherIndex)].sectionIndices.push_back(sectionIndex);
            result.regions[std::size_t(otherIndex)].used += section.size;
            sectionRegionIndices[std::size_t(sectionIndex)] = otherIndex;
        }
    }

    // 有初始值的节（如 .data）的加载地址落在另一个区域时，把镜像大小计入那个区域
    for (int sectionIndex = 0; sectionIndex < int(result.sections.size()); ++sectionIndex) {
        const BuildSection &section = result.sections[std::size_t(sectionIndex)];
        if (!section.hasLoadAddress || section.elfType == ElfSection::kTypeNoBits)
            continue;
        if (section.loadAddress == section.address)
            continue;
        int loadRegionIndex = -1;
        for (int i = 0; i < int(result.regions.size()); ++i) {
            const MemoryRegion &region = result.regions[std::size_t(i)];
            if (region.length == 0)
                continue;
            if (uint64_t(section.loadAddress) >= region.origin
                && uint64_t(section.loadAddress) < uint64_t(region.origin) + region.length) {
                loadRegionIndex = i;
                break;
            }
        }
        if (loadRegionIndex < 0
            || loadRegionIndex == sectionRegionIndices[std::size_t(sectionIndex)]) {
            continue;
        }
        MemoryRegion &loadRegion = result.regions[std::size_t(loadRegionIndex)];
        loadRegion.used += section.size;
        loadRegion.loadSectionIndices.push_back(sectionIndex);
    }

    // 按目标文件汇总 text/data/bss
    std::unordered_map<std::string, int> fileIndexByPath;
    for (int symbolIndex = 0; symbolIndex < int(result.symbols.size()); ++symbolIndex) {
        const BuildSymbol &symbol = result.symbols[std::size_t(symbolIndex)];
        const std::string key = symbol.objectPath.empty() ? symbol.file : symbol.objectPath;
        int fileIndex = -1;
        const auto existing = fileIndexByPath.find(key);
        if (existing != fileIndexByPath.end()) {
            fileIndex = existing->second;
        } else {
            FileSummary summary;
            summary.objectPath = key;
            summary.file = symbol.file;
            fileIndex = int(result.files.size());
            result.files.push_back(std::move(summary));
            fileIndexByPath.emplace(key, fileIndex);
        }
        FileSummary &summary = result.files[std::size_t(fileIndex)];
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
        summary.symbolIndices.push_back(symbolIndex);
    }
    auto fileLess = [](const FileSummary &left, const FileSummary &right) {
        const bool leftEmpty = left.file.empty();
        const bool rightEmpty = right.file.empty();
        if (leftEmpty != rightEmpty)
            return !leftEmpty;
        if (left.file != right.file)
            return left.file < right.file;
        return left.objectPath < right.objectPath;
    };
    std::sort(result.files.begin(), result.files.end(), fileLess);

    if (out)
        *out = std::move(result);
    return true;
}

} // namespace MemCli
