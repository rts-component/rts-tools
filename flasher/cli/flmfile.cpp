#include "flasher/cli/flmfile.h"

#include "flasher/cli/elf32.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace FlasherCli {
namespace {

constexpr uint32_t kMaxImageBytes = 64 * 1024;

// struct FlashDevice 的字段偏移（Vers u16 / DevName[128] / DevType u16 / 之后都是 32 位对齐）
constexpr uint32_t kDevNameOffset = 2;
constexpr uint32_t kDevNameSize = 128;
constexpr uint32_t kDevAdrOffset = 132;
constexpr uint32_t kSzDevOffset = 136;
constexpr uint32_t kSzPageOffset = 140;
constexpr uint32_t kValEmptyOffset = 148;
constexpr uint32_t kToProgOffset = 152;
constexpr uint32_t kToEraseOffset = 156;
constexpr uint32_t kSectorsOffset = 160;
constexpr uint32_t kSectorEnd = 0xFFFFFFFFu;

uint32_t readU32(const std::string &data, uint64_t offset)
{
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i)
        value |= uint32_t(uint8_t(data[std::size_t(offset + i)])) << (8 * i);
    return value;
}

bool readFile(const std::string &path, std::string *data, std::string *error)
{
    errno = 0;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file) {
        if (error)
            *error = "Cannot open " + path + ": " + std::strerror(errno);
        return false;
    }
    std::string contents;
    char buffer[65536];
    while (file) {
        file.read(buffer, sizeof(buffer));
        contents.append(buffer, std::size_t(file.gcount()));
    }
    if (!file.eof()) {
        if (error)
            *error = "Cannot read " + path + ": " + std::strerror(errno);
        return false;
    }
    *data = std::move(contents);
    return true;
}

} // namespace

bool FlmFile::load(const std::string &path, FlmFile *out, std::string *error)
{
    std::string bytes;
    if (!readFile(path, &bytes, error))
        return false;
    return parse(bytes, out, error);
}

bool FlmFile::parse(const std::string &bytes, FlmFile *out, std::string *error)
{
    auto fail = [error](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };

    Elf32 elf;
    std::string elfError;
    if (!Elf32::parse(bytes, &elf, &elfError))
        return fail(elfError);

    FlmFile flm;

    // 镜像：优先用 PT_LOAD 段；没有程序头时退回到带 ALLOC 标志的节
    struct Piece
    {
        uint32_t address;
        uint32_t fileOffset;
        uint32_t fileSize;
        uint32_t memSize;
    };
    std::vector<Piece> pieces;
    for (const ElfSegment &seg : elf.segments) {
        if (seg.type == ElfSegment::kTypeLoad && seg.memorySize > 0)
            pieces.push_back({seg.virtualAddress, seg.offset, seg.fileSize, seg.memorySize});
    }
    if (pieces.empty()) {
        for (const ElfSection &sec : elf.sections) {
            if (!(sec.flags & ElfSection::kFlagAlloc) || sec.size == 0)
                continue;
            const uint32_t fileSize = sec.type == ElfSection::kTypeNoBits ? 0 : sec.size;
            pieces.push_back({sec.address, sec.offset, fileSize, sec.size});
        }
    }
    // DevDscr（FlashDevice 描述和扇区表，可能有几 KB）只是给上位机读的，不下载到 RAM
    if (const ElfSection *devDscr = elf.findSection("DevDscr")) {
        pieces.erase(std::remove_if(pieces.begin(), pieces.end(),
                                    [devDscr](const Piece &piece) {
                                        return piece.address >= devDscr->address;
                                    }),
                     pieces.end());
    }
    if (pieces.empty())
        return fail("FLM file has no loadable code");

    uint32_t extent = 0;
    for (const Piece &piece : pieces) {
        if (uint64_t(piece.address) + piece.memSize > kMaxImageBytes)
            return fail("FLM algorithm is too large or not linked at address 0");
        extent = std::max(extent, piece.address + piece.memSize);
    }
    flm.image.assign(std::size_t(extent), '\0');
    for (const Piece &piece : pieces) {
        if (piece.fileSize > 0) {
            const uint64_t end = uint64_t(piece.fileOffset) + piece.fileSize;
            if (end > elf.data.size())
                return fail("FLM algorithm is outside the ELF file");
            flm.image.replace(std::size_t(piece.address), std::size_t(piece.fileSize),
                              elf.data, std::size_t(piece.fileOffset),
                              std::size_t(piece.fileSize));
        }
    }

    // R9：PrgData 起始；没有这个节时放在镜像末尾（算法没有静态数据）
    const ElfSection *prgData = elf.findSection("PrgData");
    flm.staticBase = prgData ? prgData->address : extent;

    auto entry = [&](const char *name, bool required, int *target) {
        const ElfSymbol *symbol = elf.findSymbol(name);
        if (!symbol) {
            if (required)
                return false;
            return true;
        }
        const uint32_t offset = symbol->value & ~1u; // 去掉 Thumb 位
        if (offset >= extent)
            return false;
        *target = int(offset);
        return true;
    };
    if (!entry("Init", true, &flm.initOffset) || !entry("UnInit", true, &flm.uninitOffset)
        || !entry("EraseSector", true, &flm.eraseSectorOffset)
        || !entry("ProgramPage", true, &flm.programPageOffset))
        return fail("FLM file is missing required functions "
                    "(Init, UnInit, EraseSector, ProgramPage)");
    entry("EraseChip", false, &flm.eraseChipOffset);

    // FlashDevice 描述符
    const ElfSymbol *device = elf.findSymbol("FlashDevice");
    if (!device || device->sectionIndex >= elf.sections.size())
        return fail("FLM file has no FlashDevice description");
    const ElfSection &devSection = elf.sections[device->sectionIndex];
    if (device->value < devSection.address)
        return fail("FLM FlashDevice description is invalid");
    const uint32_t devFileOffset = devSection.offset + (device->value - devSection.address);
    if (uint64_t(devFileOffset) + kSectorsOffset + 8 > uint64_t(elf.data.size()))
        return fail("FLM FlashDevice description is truncated");

    const std::string &d = elf.data;
    const char *base = d.data() + devFileOffset;
    std::string rawName(base + kDevNameOffset, kDevNameSize);
    const std::string::size_type nul = rawName.find('\0');
    if (nul != std::string::npos)
        rawName.resize(nul);
    flm.deviceName = rawName;
    flm.deviceAddress = readU32(d, devFileOffset + kDevAdrOffset);
    flm.deviceSize = readU32(d, devFileOffset + kSzDevOffset);
    flm.pageSize = readU32(d, devFileOffset + kSzPageOffset);
    flm.emptyValue = uint8_t(base[kValEmptyOffset]);
    flm.programTimeoutMs = readU32(d, devFileOffset + kToProgOffset);
    flm.eraseTimeoutMs = readU32(d, devFileOffset + kToEraseOffset);

    for (uint32_t pos = devFileOffset + kSectorsOffset;
         uint64_t(pos) + 8 <= uint64_t(d.size()); pos += 8) {
        const uint32_t size = readU32(d, pos);
        const uint32_t offset = readU32(d, pos + 4);
        if (size == kSectorEnd && offset == kSectorEnd)
            break;
        flm.sectors.push_back({size, offset});
    }

    if (flm.deviceSize == 0 || flm.pageSize == 0 || flm.sectors.empty())
        return fail("FLM FlashDevice description is invalid");
    for (const FlmSector &sector : flm.sectors) {
        if (sector.size == 0)
            return fail("FLM FlashDevice description is invalid");
    }

    *out = std::move(flm);
    return true;
}

bool FlmFile::contains(uint32_t address, uint32_t length) const
{
    const uint64_t start = address;
    const uint64_t end = start + length;
    return start >= deviceAddress && end <= uint64_t(deviceAddress) + deviceSize;
}

std::vector<uint32_t> FlmFile::sectorsCovering(uint64_t start, uint64_t end) const
{
    std::vector<uint32_t> result;
    const uint64_t deviceStart = deviceAddress;
    if (start >= end || start < deviceStart || end > deviceStart + deviceSize)
        return result;

    const uint64_t deviceEnd = uint64_t(deviceAddress) + deviceSize;
    for (std::size_t i = 0; i < sectors.size(); ++i) {
        const uint64_t regionStart = uint64_t(deviceAddress) + sectors[i].offset;
        const uint64_t regionEnd = i + 1 < sectors.size()
                ? uint64_t(deviceAddress) + sectors[i + 1].offset
                : deviceEnd;
        if (regionEnd <= start || regionStart >= end)
            continue;
        const uint64_t size = sectors[i].size;
        uint64_t first = regionStart;
        if (start > regionStart)
            first += (start - regionStart) / size * size; // 落在区域中间时对齐到所在扇区
        for (uint64_t addr = first; addr < regionEnd && addr < end; addr += size)
            result.push_back(uint32_t(addr));
    }
    return result;
}

} // namespace FlasherCli
