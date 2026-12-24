#ifndef RTS_CLI_DWARF_H
#define RTS_CLI_DWARF_H

#include "mapper/cli/elf32.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// 从 ELF 的 DWARF 调试信息中提取地址到源文件/编译单元的归属，
// 纯标准库实现，不依赖 Qt。
namespace MapperCli {

struct DwarfSourceRange
{
    uint32_t begin = 0;
    uint32_t end = 0;
    std::string file;
};

struct DwarfSourceIndex
{
    std::vector<DwarfSourceRange> ranges; // 代码地址范围到源文件（来自 .debug_line）
    std::unordered_map<uint32_t, std::string> variables; // 变量地址到源文件（来自 .debug_info）
    std::string fileForAddress(uint32_t address) const;
};

// 解析 ELF 里的 DWARF 调试信息，建立代码/变量地址到源文件的索引。
// 没有调试信息时返回空索引。
DwarfSourceIndex parseDwarfSources(const Elf32 &elf);

} // namespace MapperCli

#endif // RTS_CLI_DWARF_H
