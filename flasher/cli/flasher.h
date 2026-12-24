#ifndef RTS_FLASHER_CLI_FLASHER_H
#define RTS_FLASHER_CLI_FLASHER_H

#include "flasher/cli/flashalgo.h"

#include <cstdint>
#include <string>

namespace FlasherCli {

// 一次烧录/擦除/校验任务的参数
struct FlashRequest
{
    enum class Operation { Program, Erase, Verify };
    enum class ProbeType { JLink, DapLink };

    Operation operation = Operation::Program;
    std::string firmwarePath;
    std::string flmPath;
    ProbeType probe = ProbeType::JLink;
    std::string device;               // J-Link 需要的芯片名（DAPLink 不用）
    uint32_t binAddress = 0x08000000; // .bin 固件的写入地址（.hex/.elf 自带地址）
    uint32_t ramAddress = 0x20000000; // 下载算法用的 RAM 起点
    uint32_t ramSize = 0;             // 0 = 按算法需要的大小，不检查总容量
    int speedKHz = 4000;
    bool useJLinkCommander = false;   // 用 JLinkExe 自带的下载/擦除，不需要 FLM（仅 J-Link 且芯片在其列表里）
    bool runAfter = true;             // 烧录/校验完成后复位让程序跑起来
    bool timing = false;              // 输出分阶段耗时（诊断用，正常烧录关闭）
};

struct FlashResult
{
    bool success = false;
    std::string message;
};

// 完整执行一次任务：启动 GDB Server → 连接 → 下载算法 → 擦除/编程/校验 → 收尾。
// 不依赖 Qt；进度/日志/取消通过回调向前台汇报，可在任意线程调用。
FlashResult runFlash(const FlashRequest &request, const FlashCallbacks &callbacks = {});

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_FLASHER_H
