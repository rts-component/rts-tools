#ifndef RTS_FLASHER_CLI_FLASHALGO_H
#define RTS_FLASHER_CLI_FLASHALGO_H

#include "flasher/cli/firmwareimage.h"
#include "flasher/cli/flmfile.h"
#include "flasher/cli/probe.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace FlasherCli {

// 烧录过程中向前台汇报的回调；任何一个都可以不设
struct FlashCallbacks
{
    std::function<void(const std::string &)> log;
    std::function<void(int)> progress;   // 0–100
    std::function<bool()> cancelled;     // 返回 true 表示用户取消
};

// 在目标上执行 FLM 里的 Flash 算法：把算法下载到 RAM，设置寄存器后让内核跑函数，
// 函数返回到 RAM 开头的 BKPT 时内核停下，再从 R0 取返回值。
// 约定见 ARM 的 Flash 编程算法规范（CMSIS-Pack Flash Algorithm）。
class FlashAlgo
{
public:
    FlashAlgo(Probe &probe, const FlmFile &flm, uint32_t ramAddress, uint32_t ramSize,
              const FlashCallbacks &callbacks, bool timing = false);

    // 检查 RAM 是否放得下算法/栈/页缓冲，并把算法写进 RAM
    bool load();
    // 擦除固件覆盖的扇区后逐页编程（跳过全空页），整个过程不校验
    bool program(const std::vector<FirmwareSegment> &segments);
    // 整片擦除；算法没有 EraseChip 时逐扇区擦
    bool eraseChip();

    std::string error() const { return m_error; }

    // 把目标内存和固件逐字节比对，不需要算法；失败时 error 里带第一个不同的地址
    static bool verify(Probe &probe, const std::vector<FirmwareSegment> &segments,
                       const FlashCallbacks &callbacks, std::string *error);

private:
    enum Function { Erase = 1, Program = 2, Verify = 3 };

    // args 依次放进 R0–R3，只写给出的那几个
    bool call(int entryOffset, const std::vector<uint32_t> &args, int timeoutMs, uint32_t *result);
    bool initAlgo(Function function);
    bool uninitAlgo(Function function);
    bool eraseSectors(const std::vector<uint32_t> &sectors, int *done, int total);
    bool fail(const std::string &message);
    void log(const std::string &text) const;
    void reportProgress(int done, int total) const;
    bool isCancelled() const;

    Probe &m_probe;
    const FlmFile &m_flm;
    uint32_t m_ramAddress;
    uint32_t m_ramSize;
    FlashCallbacks m_callbacks;
    bool m_timing = false;

    uint32_t m_codeAddress = 0;   // 算法镜像在 RAM 里的起始地址
    uint32_t m_staticBase = 0;    // 传给 R9
    uint32_t m_stackTop = 0;
    uint32_t m_bufferAddress = 0; // 页缓冲区
    std::string m_error;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_FLASHALGO_H
