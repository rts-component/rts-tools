#ifndef RTS_FLASHER_CLI_TIMING_H
#define RTS_FLASHER_CLI_TIMING_H

#include <chrono>
#include <cstdio>
#include <functional>
#include <string>
#include <utility>

namespace FlasherCli {

// RAII 计时器：作用域结束时通过日志回调输出 "Timing: <阶段>: <毫秒> ms"。
// 即使阶段中途失败返回，也会记录已经花费的时间。
class PhaseTimer
{
public:
    using LogFn = std::function<void(const std::string &)>;

    // enabled 为 false 时不读取时钟，也不输出日志，正常烧录没有计时开销
    PhaseTimer(std::string phase, bool enabled, LogFn log)
        : m_phase(std::move(phase))
        , m_log(enabled ? std::move(log) : LogFn{})
        , m_start(enabled ? std::chrono::steady_clock::now()
                          : std::chrono::steady_clock::time_point{})
    {
    }

    PhaseTimer(const PhaseTimer &) = delete;
    PhaseTimer &operator=(const PhaseTimer &) = delete;

    ~PhaseTimer()
    {
        if (!m_log)
            return;
        const double elapsedMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - m_start).count();
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%.1f", elapsedMs);
        m_log("Timing: " + m_phase + ": " + buffer + " ms");
    }

private:
    std::string m_phase;
    LogFn m_log;
    std::chrono::steady_clock::time_point m_start;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_TIMING_H
