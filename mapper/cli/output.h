#ifndef RTS_CLI_OUTPUT_H
#define RTS_CLI_OUTPUT_H

#include "mapper/cli/analysis.h"

#include <cstdint>
#include <string>

// Mapper 命令行输出：JSON 供 VS Code 插件等外部工具解析，
// 文本用于终端查看。两者都只依赖标准库。
namespace MapperCli {

std::string formatSize(uint64_t bytes);
std::string formatAddress(uint32_t address);
std::string kindToString(SymbolKind kind);

std::string toJson(const BuildAnalysis &analysis, const std::string &elfPath,
                   const std::string &mapPath, const std::string &toolVersion, bool compact);

std::string toText(const BuildAnalysis &analysis, const std::string &elfPath,
                   const std::string &mapPath, const std::string &toolVersion,
                   const std::string &view);

} // namespace MapperCli

#endif // RTS_CLI_OUTPUT_H
