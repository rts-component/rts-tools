#ifndef RTS_FLASHER_CLI_ELF32_H
#define RTS_FLASHER_CLI_ELF32_H

#include <cstdint>
#include <string>
#include <vector>

// 纯标准库的 ELF32 小端 ARM 只读解析：FLM 算法文件和 .elf/.axf 固件共用。
namespace FlasherCli {

struct ElfSection
{
    std::string name;
    uint32_t type = 0;
    uint32_t flags = 0;
    uint32_t address = 0;
    uint32_t offset = 0;
    uint32_t size = 0;

    static constexpr uint32_t kTypeNoBits = 8;
    static constexpr uint32_t kFlagAlloc = 2;
};

struct ElfSegment
{
    uint32_t type = 0;
    uint32_t offset = 0;
    uint32_t virtualAddress = 0;
    uint32_t physicalAddress = 0;
    uint32_t fileSize = 0;
    uint32_t memorySize = 0;

    static constexpr uint32_t kTypeLoad = 1;
};

struct ElfSymbol
{
    std::string name;
    uint32_t value = 0;
    uint32_t size = 0;
    uint16_t sectionIndex = 0;
    uint8_t type = 0;    // st_info 低 4 位：STT_OBJECT / STT_FUNC 等
    uint8_t binding = 0; // st_info 高 4 位：LOCAL / GLOBAL / WEAK

    static constexpr uint8_t kTypeNoType = 0;
    static constexpr uint8_t kTypeObject = 1;
    static constexpr uint8_t kTypeFunc = 2;
};

struct Elf32
{
    std::string data;
    std::vector<ElfSection> sections;
    std::vector<ElfSegment> segments;
    std::vector<ElfSymbol> symbols;

    // 不是 ELF32 / 小端 / ARM，或者结构被截断时返回 false 并写出原因
    static bool parse(const std::string &bytes, Elf32 *out, std::string *error);

    const ElfSection *findSection(const std::string &name) const;
    const ElfSymbol *findSymbol(const std::string &name) const;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_ELF32_H
