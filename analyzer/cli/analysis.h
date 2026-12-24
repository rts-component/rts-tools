#ifndef RTS_CLI_ANALYSIS_H
#define RTS_CLI_ANALYSIS_H

#include <cstdint>
#include <string>
#include <vector>

// ARM Memory Analyzer 的纯解析/统计逻辑（ELF/AXF、DWARF、MAP），
// 与 GUI 版的 BuildAnalysis 保持相同的分析结果，但不依赖 Qt。
namespace MemCli {

enum class SymbolKind {
    Text,
    Data,
    Bss,
};

struct MemoryRegionConfig
{
    std::string name;
    uint32_t origin = 0;
    uint32_t length = 0;
    std::string attributes;
};

struct InputSection
{
    std::string name;
    uint32_t address = 0;
    uint32_t size = 0;
    uint32_t loadAddress = 0;
    bool hasLoadAddress = false;
    std::string object;
};

struct MapSymbol
{
    std::string name;
    uint32_t address = 0;
    uint64_t size = 0; // Keil 符号表带大小；GNU ld map 的符号行只有地址
    std::string object;
};

// GNU ld map 文件里对分析有用的部分：内存配置、输入节到目标文件的映射、符号行
struct MapInfo
{
    std::vector<MemoryRegionConfig> regions;
    std::vector<InputSection> inputSections;
    std::vector<MapSymbol> symbols;
};

struct BuildSection
{
    std::string name;
    uint32_t address = 0;
    uint64_t size = 0;
    uint32_t loadAddress = 0; // .data 等有初始值节的加载地址（通常在 FLASH）
    bool hasLoadAddress = false;
    uint32_t elfType = 0;
    uint32_t flags = 0;
    SymbolKind kind = SymbolKind::Text;
    std::string region;
    std::vector<int> symbolIndices;
};

struct BuildSymbol
{
    std::string name;
    uint32_t address = 0;
    uint64_t size = 0;
    SymbolKind kind = SymbolKind::Text;
    std::string section;
    std::string file;       // 显示用的目标文件名（仅 basename）
    std::string objectPath; // map 中的原始目标文件路径
    uint8_t type = 0;
    uint8_t binding = 0;
};

struct MemoryRegion
{
    std::string name;
    uint32_t origin = 0;
    uint64_t length = 0;
    std::string attributes;
    uint64_t used = 0;
    std::vector<int> sectionIndices;     // 执行地址落在本区域的节
    std::vector<int> loadSectionIndices; // 初始值镜像存放在本区域的节（如 FLASH 中的 .data）
};

struct FileSummary
{
    std::string file;       // 显示用的目标文件名；空表示无法归属
    std::string objectPath; // 分组键，map 中的原始路径
    uint64_t text = 0;
    uint64_t data = 0;
    uint64_t bss = 0;
    std::vector<int> symbolIndices;
};

struct BuildAnalysis
{
    std::vector<BuildSymbol> symbols;
    std::vector<BuildSection> sections;
    std::vector<MemoryRegion> regions;
    std::vector<FileSummary> files;
    std::vector<std::string> warnings;
};

// 解析 GNU ld map 文本。不是所有 map 都有 Memory Configuration，缺少时仍会解析输入节和符号
bool parseMap(const std::string &data, MapInfo *out, std::string *error = nullptr);

// 解析 ELF（必需）与 map（可选，传空表示没有），生成符号、内存区域和按文件汇总
bool analyze(const std::string &elfData, const std::string &mapData, BuildAnalysis *out,
             std::string *error = nullptr);

} // namespace MemCli

#endif // RTS_CLI_ANALYSIS_H
