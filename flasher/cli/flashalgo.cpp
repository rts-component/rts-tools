#include "flasher/cli/flashalgo.h"

#include "flasher/cli/timing.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <utility>

namespace FlasherCli {
namespace {

constexpr uint32_t kHeaderSize = 8;       // 两组 "BKPT; B ." 作为函数的返回落点
constexpr uint32_t kStackSize = 0x400;
constexpr int kInitTimeoutMs = 5000;
constexpr int kMinTimeoutMs = 1000;
constexpr int kChipEraseTimeoutMs = 120000;
constexpr int kVerifyBlock = 4096;
constexpr uint32_t kThumbState = 0x01000000; // xPSR 的 T 位：Cortex-M 只能跑 Thumb

uint32_t alignUp(uint32_t value, uint32_t alignment)
{
    return (value + alignment - 1) / alignment * alignment;
}

std::vector<std::uint8_t> toBytes(const std::string &data)
{
    return std::vector<std::uint8_t>(
            reinterpret_cast<const std::uint8_t *>(data.data()),
            reinterpret_cast<const std::uint8_t *>(data.data()) + data.size());
}

std::string toString(const std::vector<std::uint8_t> &data)
{
    return std::string(reinterpret_cast<const char *>(data.data()), data.size());
}

std::string hex(uint32_t value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08x", unsigned(value));
    return buffer;
}

} // namespace

FlashAlgo::FlashAlgo(Probe &probe, const FlmFile &flm, uint32_t ramAddress, uint32_t ramSize,
                     const FlashCallbacks &callbacks, bool timing)
    : m_probe(probe)
    , m_flm(flm)
    , m_ramAddress(ramAddress)
    , m_ramSize(ramSize)
    , m_callbacks(callbacks)
    , m_timing(timing)
{
}

void FlashAlgo::log(const std::string &text) const
{
    if (m_callbacks.log)
        m_callbacks.log(text);
}

void FlashAlgo::reportProgress(int done, int total) const
{
    if (m_callbacks.progress && total > 0)
        m_callbacks.progress(int(int64_t(done) * 100 / total));
}

bool FlashAlgo::isCancelled() const
{
    return m_callbacks.cancelled && m_callbacks.cancelled();
}

bool FlashAlgo::fail(const std::string &message)
{
    m_error = message;
    return false;
}

bool FlashAlgo::load()
{
    PhaseTimer timer("flash algorithm load", m_timing,
                     [this](const std::string &line) { log(line); });
    m_codeAddress = m_ramAddress + kHeaderSize;
    const uint32_t imageEnd = m_codeAddress + alignUp(uint32_t(m_flm.image.size()), 4);
    const uint32_t stackStart = alignUp(imageEnd, 8);
    m_stackTop = stackStart + kStackSize;
    m_bufferAddress = m_stackTop;
    m_staticBase = m_codeAddress + m_flm.staticBase;

    const uint64_t needed = uint64_t(m_bufferAddress) + m_flm.pageSize - m_ramAddress;
    // ramSize 为 0 表示不限制：FLM 不带 RAM 信息，按算法实际需要的大小使用
    if (m_ramSize != 0 && needed > m_ramSize)
        return fail("RAM is too small: the algorithm needs " + std::to_string(needed)
                    + " bytes (code + stack + page buffer) but only "
                    + std::to_string(m_ramSize) + " bytes are configured");

    std::string block("\x00\xBE\xFE\xE7\x00\xBE\xFE\xE7", kHeaderSize); // BKPT #0; B .
    block.append(m_flm.image);
    log("Downloading flash algorithm to RAM at " + hex(m_ramAddress) + " ("
        + std::to_string(block.size()) + " bytes)");
    if (!m_probe.halt() || !m_probe.writeMemory(m_ramAddress, toBytes(block)))
        return fail(m_probe.lastError());

    std::vector<std::uint8_t> readBack;
    if (!m_probe.readMemory(m_ramAddress, int(block.size()), &readBack)
        || toString(readBack) != block)
        return fail("The flash algorithm in target RAM does not read back correctly; "
                    "check the RAM address/size");
    return true;
}

bool FlashAlgo::call(int entryOffset, const std::vector<uint32_t> &args, int timeoutMs,
                     uint32_t *result)
{
    const uint32_t entry = (m_codeAddress + uint32_t(entryOffset)) & ~1u;
    // 只写这个函数用到的参数寄存器：每写一个都是一次和探针的往返，调用又非常频繁（每页一次）
    std::vector<std::pair<int, std::uint32_t>> registers;
    for (std::size_t i = 0; i < args.size() && i < 4; ++i)
        registers.emplace_back(Probe::R0 + int(i), args[i]);
    registers.emplace_back(Probe::R9, m_staticBase);
    registers.emplace_back(Probe::SP, m_stackTop);
    registers.emplace_back(Probe::LR, m_ramAddress | 1u);
    registers.emplace_back(Probe::PC, entry);
    registers.emplace_back(Probe::XPSR, kThumbState);

    const bool ok = m_probe.writeRegisters(registers);
    if (!ok || !m_probe.resume())
        return fail(m_probe.lastError());
    if (!m_probe.waitHalted(timeoutMs))
        return fail(m_probe.lastError());

    std::vector<std::uint32_t> values;
    if (!m_probe.readRegisters({Probe::PC, Probe::R0}, &values) || values.size() != 2)
        return fail(m_probe.lastError());
    const uint32_t pc = values[0];
    *result = values[1];
    if ((pc & ~1u) != m_ramAddress && (pc & ~1u) != m_ramAddress + 4)
        return fail("The flash algorithm stopped abnormally at PC=" + hex(pc));
    return true;
}

bool FlashAlgo::initAlgo(Function function)
{
    uint32_t result = 0;
    if (!call(m_flm.initOffset, {m_flm.deviceAddress, 0, uint32_t(function)},
              kInitTimeoutMs, &result))
        return false;
    if (result != 0)
        return fail("Flash algorithm Init failed (code " + std::to_string(result) + ")");
    return true;
}

bool FlashAlgo::uninitAlgo(Function function)
{
    uint32_t result = 0;
    if (!call(m_flm.uninitOffset, {uint32_t(function)}, kInitTimeoutMs, &result))
        return false;
    if (result != 0)
        return fail("Flash algorithm UnInit failed (code " + std::to_string(result) + ")");
    return true;
}

bool FlashAlgo::eraseSectors(const std::vector<uint32_t> &sectors, int *done, int total)
{
    const int timeout = int(std::max<uint32_t>(m_flm.eraseTimeoutMs, uint32_t(kMinTimeoutMs)));
    for (uint32_t sector : sectors) {
        if (isCancelled())
            return fail("Cancelled");
        uint32_t result = 0;
        if (!call(m_flm.eraseSectorOffset, {sector}, timeout, &result))
            return false;
        if (result != 0) {
            return fail("Erase failed at " + hex(sector) + " (code "
                        + std::to_string(result) + ")");
        }
        reportProgress(++*done, total);
    }
    return true;
}

bool FlashAlgo::program(const std::vector<FirmwareSegment> &segments)
{
    const std::vector<FirmwareSegment> image = FirmwareImage::normalized(segments);

    // 固件落到的扇区和页
    std::set<uint32_t> sectorSet;
    std::map<uint32_t, std::string> pages;
    for (const FirmwareSegment &segment : image) {
        const uint32_t length = uint32_t(segment.data.size());
        if (!m_flm.contains(segment.address, length)) {
            return fail("Firmware range " + hex(segment.address) + " + "
                        + std::to_string(length) + " bytes is outside the flash device ("
                        + hex(m_flm.deviceAddress) + " – "
                        + hex(m_flm.deviceAddress + m_flm.deviceSize - 1) + ")");
        }
        const std::vector<uint32_t> covering =
                m_flm.sectorsCovering(segment.address, uint64_t(segment.address) + length);
        for (uint32_t sector : covering)
            sectorSet.insert(sector);

        uint32_t address = segment.address;
        std::size_t pos = 0;
        while (pos < segment.data.size()) {
            const uint32_t pageStart = m_flm.deviceAddress
                    + (address - m_flm.deviceAddress) / m_flm.pageSize * m_flm.pageSize;
            std::string &page = pages[pageStart];
            if (page.empty())
                page.assign(std::size_t(m_flm.pageSize), char(m_flm.emptyValue));
            const uint32_t inPage = address - pageStart;
            const std::size_t count = std::min<std::size_t>(
                    std::size_t(m_flm.pageSize - inPage), segment.data.size() - pos);
            page.replace(std::size_t(inPage), count, segment.data, pos, count);
            address += uint32_t(count);
            pos += count;
        }
    }

    // 全空的页擦除后已经是空的，不用再写
    for (auto it = pages.begin(); it != pages.end();) {
        const std::string empty(it->second.size(), char(m_flm.emptyValue));
        it = (it->second == empty) ? pages.erase(it) : std::next(it);
    }

    std::vector<uint32_t> sectors(sectorSet.begin(), sectorSet.end());
    std::sort(sectors.begin(), sectors.end());
    // 算法有整片擦除就整片擦（更快，但固件范围之外的数据也会被擦掉），没有才按固件覆盖的扇区擦
    const bool chipErase = m_flm.eraseChipOffset != FlmFile::kNoEntry;
    const int eraseSteps = chipErase ? 1 : int(sectors.size());
    const int total = int(eraseSteps + pages.size());
    int done = 0;

    {
        PhaseTimer timer("erase", m_timing,
                         [this](const std::string &line) { log(line); });
        if (!initAlgo(Erase))
            return false;
        if (chipErase) {
            log("Erasing the whole chip");
            uint32_t result = 0;
            if (!call(m_flm.eraseChipOffset, {}, kChipEraseTimeoutMs, &result))
                return false;
            if (result != 0)
                return fail("Chip erase failed (code " + std::to_string(result) + ")");
            reportProgress(++done, total);
        } else {
            log("Erasing " + std::to_string(sectors.size()) + " sector(s)");
            if (!eraseSectors(sectors, &done, total))
                return false;
        }
        if (!uninitAlgo(Erase))
            return false;
    }

    PhaseTimer timer("program", m_timing,
                     [this](const std::string &line) { log(line); });
    log("Programming " + std::to_string(pages.size()) + " page(s) of "
        + std::to_string(m_flm.pageSize) + " bytes");
    if (!initAlgo(Program))
        return false;
    const int timeout = int(std::max<uint32_t>(m_flm.programTimeoutMs, uint32_t(kMinTimeoutMs)));
    for (auto it = pages.cbegin(); it != pages.cend(); ++it) {
        if (isCancelled())
            return fail("Cancelled");
        if (!m_probe.writeMemory(m_bufferAddress, toBytes(it->second)))
            return fail(m_probe.lastError());
        uint32_t result = 0;
        if (!call(m_flm.programPageOffset,
                  {it->first, m_flm.pageSize, m_bufferAddress}, timeout, &result))
            return false;
        if (result != 0) {
            return fail("Programming failed at " + hex(it->first) + " (code "
                        + std::to_string(result) + ")");
        }
        reportProgress(++done, total);
    }
    return uninitAlgo(Program);
}

bool FlashAlgo::eraseChip()
{
    PhaseTimer timer("erase", m_timing,
                     [this](const std::string &line) { log(line); });
    if (!initAlgo(Erase))
        return false;

    uint32_t result = 0;
    if (m_flm.eraseChipOffset != FlmFile::kNoEntry) {
        log("Erasing the whole chip");
        if (!call(m_flm.eraseChipOffset, {}, kChipEraseTimeoutMs, &result))
            return false;
        if (result != 0)
            return fail("Chip erase failed (code " + std::to_string(result) + ")");
        reportProgress(1, 1);
    } else {
        const std::vector<uint32_t> sectors = m_flm.sectorsCovering(
                m_flm.deviceAddress, uint64_t(m_flm.deviceAddress) + m_flm.deviceSize);
        log("The algorithm has no EraseChip; erasing " + std::to_string(sectors.size())
            + " sector(s)");
        int done = 0;
        if (!eraseSectors(sectors, &done, int(sectors.size())))
            return false;
    }
    return uninitAlgo(Erase);
}

bool FlashAlgo::verify(Probe &probe, const std::vector<FirmwareSegment> &segments,
                       const FlashCallbacks &callbacks, std::string *error)
{
    const uint64_t total = FirmwareImage::totalSize(segments);
    uint64_t done = 0;
    for (const FirmwareSegment &segment : segments) {
        for (std::size_t pos = 0; pos < segment.data.size(); pos += kVerifyBlock) {
            if (callbacks.cancelled && callbacks.cancelled()) {
                if (error)
                    *error = "Cancelled";
                return false;
            }
            const int count = int(std::min<std::size_t>(kVerifyBlock,
                                                        segment.data.size() - pos));
            const uint32_t address = segment.address + uint32_t(pos);
            std::vector<std::uint8_t> actual;
            if (!probe.readMemory(address, count, &actual)) {
                if (error)
                    *error = probe.lastError();
                return false;
            }
            const std::string expected = segment.data.substr(std::size_t(pos), count);
            const std::string actualBytes = toString(actual);
            if (actualBytes != expected) {
                std::size_t index = 0;
                while (index < actualBytes.size()
                       && index < expected.size()
                       && actualBytes[index] == expected[index]) {
                    ++index;
                }
                const unsigned actualByte = index < actualBytes.size()
                        ? uint8_t(actualBytes[index]) : 0;
                const unsigned expectedByte = index < expected.size()
                        ? uint8_t(expected[index]) : 0;
                char actualText[8];
                char expectedText[8];
                std::snprintf(actualText, sizeof(actualText), "%02x", actualByte);
                std::snprintf(expectedText, sizeof(expectedText), "%02x", expectedByte);
                if (error) {
                    *error = "Verify failed at " + hex(address + uint32_t(index))
                            + ": target has 0x" + actualText + ", expected 0x"
                            + expectedText;
                }
                return false;
            }
            done += uint64_t(count);
            if (callbacks.progress && total > 0)
                callbacks.progress(int(done * 100 / total));
        }
    }
    return true;
}

} // namespace FlasherCli
