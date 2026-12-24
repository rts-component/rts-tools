#ifndef RTS_FLASHER_CLI_PROBE_H
#define RTS_FLASHER_CLI_PROBE_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace FlasherCli {

// 探针抽象：GDB 远程协议（J-Link GDB Server / OpenOCD）或测试用的假探针都实现它。
class Probe
{
public:
    enum Register
    {
        R0   = 0,
        R1   = 1,
        R2   = 2,
        R3   = 3,
        R9   = 9,
        SP   = 13,
        LR   = 14,
        PC   = 15,
        XPSR = 25,
    };

    virtual ~Probe() = default;

    virtual bool reset()                   = 0;
    virtual bool halt()                    = 0;
    virtual bool resume()                  = 0;
    virtual bool waitHalted(int timeoutMs) = 0;

    virtual bool readMemory(std::uint32_t address, int length, std::vector<std::uint8_t> *out) = 0;
    virtual bool writeMemory(std::uint32_t address, const std::vector<std::uint8_t> &data)     = 0;
    virtual bool readRegister(int index, std::uint32_t *value)                                 = 0;
    virtual bool writeRegister(int index, std::uint32_t value)                                 = 0;

    virtual bool writeRegisters(const std::vector<std::pair<int, std::uint32_t>> &values)
    {
        for (const auto &value : values) {
            if (!writeRegister(value.first, value.second))
                return false;
        }
        return true;
    }
    virtual bool readRegisters(const std::vector<int> &indexes, std::vector<std::uint32_t> *values)
    {
        values->clear();
        for (int index : indexes) {
            std::uint32_t value = 0;
            if (!readRegister(index, &value))
                return false;
            values->push_back(value);
        }
        return true;
    }

    std::string lastError() const { return m_error; }

protected:
    bool setError(const std::string &message)
    {
        m_error = message;
        return false;
    }

private:
    std::string m_error;
};

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_PROBE_H
