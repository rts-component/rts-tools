#ifndef RTS_FLASHER_CLI_FLMFILE_H
#define RTS_FLASHER_CLI_FLMFILE_H

#include <cstdint>
#include <string>
#include <vector>

namespace FlasherCli {

// FLM 里 FlashDevice 的扇区表项：从 offset 开始（相对设备起始地址）每个扇区 size 字节
struct FlmSector
{
    uint32_t size = 0;
    uint32_t offset = 0;
};

// 解析后的 Keil Flash 算法（.FLM）：要下载到 RAM 的镜像、函数入口和 Flash 布局。
// 镜像按 ELF 虚拟地址排布（起始 0），函数入口/数据基址都是镜像内的偏移，
// 烧录时整体搬到 RAM 里某个地址即可（算法是位置无关的，靠 R9 访问数据）。
struct FlmFile
{
    static constexpr int kNoEntry = -1;

    std::string image;
    uint32_t staticBase = 0; // R9 指向的数据段起始偏移
    int initOffset = kNoEntry;
    int uninitOffset = kNoEntry;
    int eraseChipOffset = kNoEntry;
    int eraseSectorOffset = kNoEntry;
    int programPageOffset = kNoEntry;

    std::string deviceName;
    uint32_t deviceAddress = 0;
    uint32_t deviceSize = 0;
    uint32_t pageSize = 0;
    uint8_t emptyValue = 0xFF;
    uint32_t programTimeoutMs = 0;
    uint32_t eraseTimeoutMs = 0;
    std::vector<FlmSector> sectors;

    static bool load(const std::string &path, FlmFile *out, std::string *error);
    static bool parse(const std::string &bytes, FlmFile *out, std::string *error);

    // 地址是否在设备范围内
    bool contains(uint32_t address, uint32_t length) const;
    // 覆盖 [start, end) 的所有扇区起始地址（升序）；范围超出设备时返回空
    // 用 64 位，设备正好结束在 4GB 边界时 end 才不会回绕成 0
    std::vector<uint32_t> sectorsCovering(uint64_t start, uint64_t end) const;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_FLMFILE_H
