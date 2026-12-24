#ifndef RTS_FLASHER_CLI_PROBESERVER_H
#define RTS_FLASHER_CLI_PROBESERVER_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace FlasherCli {

// 启动并管理 GDB Server 工具（SEGGER 的 JLinkGDBServerCLExe，或者 DAPLink 用的 OpenOCD），
// 我们只通过它开的本机 TCP 端口说 GDB 协议，不链接任何厂商库。不依赖 Qt。
// 同步使用，和 GdbRemoteProbe 在同一个线程里。
class ProbeServer
{
public:
    enum class Kind { JLink, OpenOcdCmsisDap };

    struct Config
    {
        Kind kind = Kind::JLink;
        std::string device; // 芯片名，J-Link 必须知道（如 STM32F103C8，不确定时可用 Cortex-M3）；OpenOCD 不用
        int speedKHz = 4000;
        // 仅 J-Link：连接时不要停住内核（在线变量监视用；烧录仍需要在连接后由流程自己 halt）
        bool noHalt = false;
    };

    // OpenOCD（CMSIS-DAP）的命令行；RTT 也用它，所以单独提供。preInit 在 init 前执行，postInit 在 init 后
    static std::vector<std::string> openOcdArguments(
            int speedKHz, const std::vector<std::string> &preInit = {},
            const std::vector<std::string> &postInit = {});
    // OpenOCD 的路径，找不到返回空
    static std::string findOpenOcd();
    // J-Link 工具路径（公开给测试/诊断）
    static std::string findJLinkTool(const std::string &name);

    ProbeServer();
    ~ProbeServer();

    // 启动进程；找不到工具或进程起不来时返回 false 并写出原因
    bool start(const Config &config, std::string *error);
    void stop();

    uint16_t port() const;
    bool isAlive();
    // 服务器目前输出的内容（用于连接失败时说明原因）
    std::string output();

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_PROBESERVER_H
