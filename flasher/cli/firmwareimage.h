#ifndef RTS_FLASHER_CLI_FIRMWAREIMAGE_H
#define RTS_FLASHER_CLI_FIRMWAREIMAGE_H

#include <cstdint>
#include <string>
#include <vector>

namespace FlasherCli {

// 固件里一段连续数据
struct FirmwareSegment
{
    uint32_t address = 0;
    std::string data;
};

namespace FirmwareImage {

// 按扩展名读取 .bin / .hex / .elf / .axf；.bin 放在 binAddress。
// 返回按地址排序、已合并相邻段的列表。
bool load(const std::string &path, uint32_t binAddress,
          std::vector<FirmwareSegment> *out, std::string *error);

bool parseIntelHex(const std::string &text, std::vector<FirmwareSegment> *out,
                   std::string *error);
bool parseElf(const std::string &bytes, std::vector<FirmwareSegment> *out,
              std::string *error);

// 排序并合并首尾相接的段
std::vector<FirmwareSegment> normalized(std::vector<FirmwareSegment> segments);

uint64_t totalSize(const std::vector<FirmwareSegment> &segments);

} // namespace FirmwareImage

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_FIRMWAREIMAGE_H
