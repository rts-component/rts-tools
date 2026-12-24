#include "flasher/cli/elf32.h"

#include <cstddef>

namespace FlasherCli {
namespace {

constexpr uint64_t kHeaderSize = 52;
constexpr uint16_t kMachineArm = 40;
constexpr uint32_t kSectionSymtab = 2;

uint16_t readLE16(const std::string &data, uint64_t offset)
{
    return uint16_t(uint8_t(data[std::size_t(offset)]))
            | (uint16_t(uint8_t(data[std::size_t(offset + 1)])) << 8);
}

uint32_t readLE32(const std::string &data, uint64_t offset)
{
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i)
        value |= uint32_t(uint8_t(data[std::size_t(offset + i)])) << (8 * i);
    return value;
}

// 带边界检查的小端读取
class Reader
{
public:
    explicit Reader(const std::string &data) : m_data(data) {}

    bool has(uint64_t offset, uint64_t length) const
    {
        return offset <= uint64_t(m_data.size())
                && length <= uint64_t(m_data.size()) - offset;
    }
    uint8_t u8(uint64_t offset) const
    {
        return uint8_t(m_data[std::size_t(offset)]);
    }
    uint16_t u16(uint64_t offset) const
    {
        return readLE16(m_data, offset);
    }
    uint32_t u32(uint64_t offset) const
    {
        return readLE32(m_data, offset);
    }
    std::string cString(uint64_t offset, uint64_t limitEnd) const
    {
        std::string text;
        const uint64_t end = limitEnd < uint64_t(m_data.size()) ? limitEnd
                                                                : uint64_t(m_data.size());
        for (uint64_t pos = offset; pos < end; ++pos) {
            const char ch = m_data[std::size_t(pos)];
            if (ch == '\0')
                break;
            text.push_back(ch);
        }
        return text;
    }

private:
    const std::string &m_data;
};

} // namespace

bool Elf32::parse(const std::string &bytes, Elf32 *out, std::string *error)
{
    auto fail = [error](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };

    Elf32 elf;
    elf.data = bytes;
    const Reader r(elf.data);

    if (!r.has(0, kHeaderSize) || bytes.compare(0, 4, "\x7f" "ELF", 4) != 0)
        return fail("Not an ELF file");
    if (uint8_t(bytes[4]) != 1 || uint8_t(bytes[5]) != 1)
        return fail("Only 32-bit little-endian ELF is supported");
    if (r.u16(18) != kMachineArm)
        return fail("ELF file is not for ARM");

    const uint32_t phOffset = r.u32(28);
    const uint32_t shOffset = r.u32(32);
    const uint16_t phEntSize = r.u16(42);
    const uint16_t phNum = r.u16(44);
    const uint16_t shEntSize = r.u16(46);
    const uint16_t shNum = r.u16(48);
    const uint16_t shStrIndex = r.u16(50);

    if (phNum > 0) {
        if (phEntSize < 32 || !r.has(phOffset, uint64_t(phEntSize) * phNum))
            return fail("ELF program header table is truncated");
        for (int i = 0; i < phNum; ++i) {
            const uint64_t base = uint64_t(phOffset) + uint64_t(i) * phEntSize;
            ElfSegment seg;
            seg.type = r.u32(base);
            seg.offset = r.u32(base + 4);
            seg.virtualAddress = r.u32(base + 8);
            seg.physicalAddress = r.u32(base + 12);
            seg.fileSize = r.u32(base + 16);
            seg.memorySize = r.u32(base + 20);
            if (seg.fileSize > 0 && !r.has(seg.offset, seg.fileSize))
                return fail("ELF segment is outside the file");
            elf.segments.push_back(std::move(seg));
        }
    }

    if (shNum > 0) {
        if (shEntSize < 40 || !r.has(shOffset, uint64_t(shEntSize) * shNum))
            return fail("ELF section header table is truncated");

        std::vector<uint32_t> nameOffsets;
        nameOffsets.reserve(shNum);
        for (int i = 0; i < shNum; ++i) {
            const uint64_t base = uint64_t(shOffset) + uint64_t(i) * shEntSize;
            ElfSection sec;
            nameOffsets.push_back(r.u32(base));
            sec.type = r.u32(base + 4);
            sec.flags = r.u32(base + 8);
            sec.address = r.u32(base + 12);
            sec.offset = r.u32(base + 16);
            sec.size = r.u32(base + 20);
            if (sec.type != ElfSection::kTypeNoBits && sec.size > 0
                && !r.has(sec.offset, sec.size)) {
                return fail("ELF section is outside the file");
            }
            elf.sections.push_back(std::move(sec));
        }

        if (shStrIndex < shNum) {
            const ElfSection &strtab = elf.sections[shStrIndex];
            for (int i = 0; i < shNum; ++i) {
                elf.sections[std::size_t(i)].name =
                        r.cString(uint64_t(strtab.offset) + nameOffsets[std::size_t(i)],
                                  uint64_t(strtab.offset) + strtab.size);
            }
        }

        for (int i = 0; i < shNum; ++i) {
            if (elf.sections[std::size_t(i)].type != kSectionSymtab)
                continue;
            const uint64_t base = uint64_t(shOffset) + uint64_t(i) * shEntSize;
            const uint32_t link = r.u32(base + 24);
            if (link >= uint32_t(shNum))
                break;
            const ElfSection &symtab = elf.sections[std::size_t(i)];
            const ElfSection &strtab = elf.sections[std::size_t(int(link))];
            for (uint32_t pos = 0; uint64_t(pos) + 16 <= symtab.size; pos += 16) {
                const uint64_t sym = uint64_t(symtab.offset) + pos;
                ElfSymbol symbol;
                symbol.name = r.cString(uint64_t(strtab.offset) + r.u32(sym),
                                        uint64_t(strtab.offset) + strtab.size);
                symbol.value = r.u32(sym + 4);
                symbol.size = r.u32(sym + 8);
                const uint8_t info = r.u8(sym + 12);
                symbol.type = info & 0x0F;
                symbol.binding = info >> 4;
                symbol.sectionIndex = r.u16(sym + 14);
                if (!symbol.name.empty())
                    elf.symbols.push_back(std::move(symbol));
            }
            break;
        }
    }

    if (out)
        *out = std::move(elf);
    if (error)
        error->clear();
    return true;
}

const ElfSection *Elf32::findSection(const std::string &name) const
{
    for (const ElfSection &section : sections) {
        if (section.name == name)
            return &section;
    }
    return nullptr;
}

const ElfSymbol *Elf32::findSymbol(const std::string &name) const
{
    for (const ElfSymbol &symbol : symbols) {
        if (symbol.name == name)
            return &symbol;
    }
    return nullptr;
}

} // namespace FlasherCli
