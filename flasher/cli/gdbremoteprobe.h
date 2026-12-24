#ifndef RTS_FLASHER_CLI_GDBREMOTEPROBE_H
#define RTS_FLASHER_CLI_GDBREMOTEPROBE_H

#include "flasher/cli/probe.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace FlasherCli {

// 通过 GDB 远程串行协议（RSP）访问目标：J-Link 的 GDB Server、OpenOCD 等都说这个协议。
// 只实现烧录需要的那一小部分（m/M/p/P/c/D、qSupported、qRcmd、Ctrl-C）。
// 同步使用：对象和调用都应在同一个线程里；不依赖 Qt。
class GdbRemoteProbe : public Probe
{
public:
    GdbRemoteProbe();
    ~GdbRemoteProbe() override;

    // 连接本机 GDB Server 的端口。服务器刚启动时端口可能还没开，会在 timeoutMs 内重试；
    // alive 返回 false（服务器进程已退出）时立刻放弃
    bool open(uint16_t port, int timeoutMs, const std::function<bool()> &alive = {});
    // 先 detach 再断开；可重复调用
    void close();
    bool isOpen() const;

    // 长时间等待（连接、等内核停下）期间会轮询它，返回 true 就放弃并报 Cancelled
    void setCancelCheck(const std::function<bool()> &check) { m_cancelCheck = check; }

    // 复位用的 monitor 命令；J-Link 是 "reset"，OpenOCD 是 "reset halt"
    void setResetCommand(const std::string &command) { m_resetCommand = command; }

    // 关闭时如果内核在跑，默认先 Ctrl-C 停住再 detach（烧录流程需要目标停下）。
    // 在线监视场景应设为 true：直接 detach，让目标继续运行。
    void setLeaveRunningOnClose(bool leave) { m_leaveRunningOnClose = leave; }

    // 让内核直接跑起来并脱离控制（OpenOCD 用）：发 monitor 命令，之后不再认为内核在受控运行
    bool runFreely(const std::string &monitorCommand);

    bool reset() override;
    bool halt() override;
    bool resume() override;
    bool waitHalted(int timeoutMs) override;
    bool readMemory(std::uint32_t address, int length, std::vector<std::uint8_t> *out) override;
    bool writeMemory(std::uint32_t address, const std::vector<std::uint8_t> &data) override;
    bool readRegister(int index, std::uint32_t *value) override;
    bool writeRegister(int index, std::uint32_t value) override;

    // 从 target.xml 里解析出 Probe::Register 对应的 GDB 寄存器编号（单独暴露给单元测试）；
    // 解析不出来的寄存器不在结果里，调用方沿用默认编号
    static std::map<int, int> parseRegisterMap(
            const std::string &targetXml,
            const std::function<std::string(const std::string &)> &include = {});

    // 协议编解码（单独暴露给单元测试）
    static std::string encodePacket(const std::string &payload);
    static std::string escapePayload(const std::string &payload);
    static std::string decodePayload(const std::string &raw);

private:
    bool sendPacket(const std::string &payload);
    bool receivePacket(std::string *payload, int timeoutMs);
    bool transact(const std::string &payload, std::string *reply, int timeoutMs = 5000);
    bool monitor(const std::string &command);
    bool expectOk(const std::string &payload);
    bool fillBuffer(int timeoutMs);
    bool interrupt();
    bool cancelled() const { return m_cancelCheck && m_cancelCheck(); }
    bool readXml(const std::string &annex, std::string *xml);
    void resolveRegisters();
    int registerNumber(int index) const
    {
        const auto it = m_registerMap.find(index);
        return it == m_registerMap.end() ? index : it->second;
    }

    std::intptr_t m_socket = -1;
    std::string m_buffer;
    std::string m_resetCommand = "reset";
    std::function<bool()> m_cancelCheck;
    std::map<int, int> m_registerMap; // Probe::Register → GDB 寄存器编号；没有的就是同一个数
    int m_packetSize = 0x400;
    bool m_running = false;
    bool m_leaveRunningOnClose = false;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_GDBREMOTEPROBE_H
