#include "flasher/cli/flashalgo.h"
#include "flasher/cli/flmfile.h"
#include "tests/elfbuilder.h"

#include <QtTest>

#include <algorithm>
#include <cstdio>
#include <cstring>

using namespace FlasherCli;

namespace {

constexpr uint32_t kRam = 0x20000000;
constexpr uint32_t kRamSize = 0x4000;
constexpr uint32_t kFlash = 0x08000000;
constexpr uint32_t kFlashSize = 0x10000;

std::string bytes(const QByteArray &data)
{
    return std::string(data.constData(), std::size_t(data.size()));
}

std::string hexText(uint32_t value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%x", unsigned(value));
    return buffer;
}

// 假探针：内存 + 寄存器 + 一个"执行"函数——resume() 时按 PC 模拟 FLM 里各函数的行为
class FakeProbe : public Probe
{
public:
    FakeProbe()
        : ram(kRamSize, '\0')
        , flash(kFlashSize, char(0xFF))
    {
    }

    bool reset() override { return true; }
    bool halt() override { return true; }
    bool resume() override
    {
        const uint32_t pc = regs[PC];
        const uint32_t code = kRam + 8;
        calls.push_back(hexText(pc - code));
        // 调用约定有任何一项不对就记下来，由测试用例统一断言
        if (regs[LR] != (kRam | 1u))
            violations.push_back("LR");
        if (regs[R9] != code + ElfBuilder::FlmLayout::staticBase)
            violations.push_back("R9");
        if (regs[SP] % 8 != 0)
            violations.push_back("SP alignment");
        if (regs[XPSR] != 0x01000000u)
            violations.push_back("xPSR");

        uint32_t result = 0;
        if (failProgramAt && pc == code + ElfBuilder::FlmLayout::programPage
            && regs[R0] == failProgramAt) {
            result = 1;
        } else if (pc == code + ElfBuilder::FlmLayout::eraseSector) {
            const uint32_t offset = regs[R0] - kFlash;
            flash.replace(int(offset), 0x400, std::string(0x400, char(0xFF)));
            erasedSectors.push_back(regs[R0]);
        } else if (pc == code + ElfBuilder::FlmLayout::eraseChip) {
            flash.assign(kFlashSize, char(0xFF));
            chipErased = true;
        } else if (pc == code + ElfBuilder::FlmLayout::programPage) {
            const uint32_t offset = regs[R0] - kFlash;
            const std::string page = ram.substr(std::size_t(regs[R2] - kRam), regs[R1]);
            for (std::size_t i = 0; i < page.size(); ++i) // Flash 只能把 1 写成 0
                flash[std::size_t(offset) + i] = char(flash[std::size_t(offset) + i] & page[i]);
            programmedPages.push_back(regs[R0]);
        } else if (pc != code + ElfBuilder::FlmLayout::init
                   && pc != code + ElfBuilder::FlmLayout::uninit) {
            return false;
        }
        regs[R0] = result;
        regs[PC] = kRam; // 停在返回落点的 BKPT 上
        return true;
    }
    bool waitHalted(int) override { return true; }

    bool readMemory(uint32_t address, int length, std::vector<uint8_t> *out) override
    {
        const std::string *source = nullptr;
        uint32_t base = 0;
        if (address >= kFlash && address + length <= kFlash + kFlashSize) {
            source = &flash;
            base = kFlash;
        } else if (address >= kRam && address + length <= kRam + kRamSize) {
            source = &ram;
            base = kRam;
        } else {
            return setError("bad read");
        }
        const std::string chunk = source->substr(std::size_t(address - base), std::size_t(length));
        out->assign(chunk.begin(), chunk.end());
        return true;
    }
    bool writeMemory(uint32_t address, const std::vector<uint8_t> &data) override
    {
        if (address < kRam || address + data.size() > kRam + kRamSize)
            return setError("bad write");
        ram.replace(std::size_t(address - kRam), data.size(),
                    reinterpret_cast<const char *>(data.data()), data.size());
        return true;
    }
    bool readRegister(int index, uint32_t *value) override
    {
        *value = regs[index];
        return true;
    }
    bool writeRegister(int index, uint32_t value) override
    {
        regs[index] = value;
        return true;
    }

    uint32_t regs[32] = {};
    std::string ram;
    std::string flash;
    std::vector<std::string> calls;
    std::vector<std::string> violations;
    std::vector<uint32_t> erasedSectors;
    std::vector<uint32_t> programmedPages;
    bool chipErased = false;
    uint32_t failProgramAt = 0;
};

std::string pattern(int size)
{
    std::string data(std::size_t(size), '\0');
    for (int i = 0; i < size; ++i)
        data[std::size_t(i)] = char(0x10 + i % 0xE0);
    return data;
}

} // namespace

class TestFlashAlgo : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        std::string error;
        QVERIFY2(FlmFile::parse(bytes(ElfBuilder::buildTestFlm()), &m_flm, &error),
                 error.c_str());
    }

    void programErasesThenWritesPages()
    {
        FlmFile flm; // 没有 EraseChip 的算法：只擦固件覆盖的扇区
        QVERIFY(FlmFile::parse(bytes(ElfBuilder::buildTestFlm(false)), &flm, nullptr));
        FakeProbe probe;
        probe.flash.assign(kFlashSize, '\0'); // 先全部置 0：不擦除就写不进去，能证明擦除生效
        FlashAlgo algo(probe, flm, kRam, kRamSize, {});
        QVERIFY(algo.load());

        const std::string data = pattern(0x300);
        QVERIFY2(algo.program({{kFlash + 0x100, data}}), algo.error().c_str());

        QVERIFY(probe.erasedSectors == std::vector<uint32_t>({kFlash}));
        QVERIFY(probe.programmedPages
                == std::vector<uint32_t>({kFlash + 0x100, kFlash + 0x200, kFlash + 0x300}));
        QVERIFY(probe.flash.substr(0x100, 0x300) == data);
        QVERIFY(probe.flash.substr(0, 0x100) == std::string(0x100, char(0xFF))); // 同扇区其余部分被擦成了空
        QCOMPARE(probe.flash[0x400], '\0');                                     // 扇区外不受影响

        // 调用顺序：Init → EraseSector → UnInit → Init → ProgramPage… → UnInit
        QCOMPARE(QString::fromStdString(probe.calls.front()), QStringLiteral("10"));
        QCOMPARE(QString::fromStdString(probe.calls.back()), QStringLiteral("20"));
        QCOMPARE(probe.calls.size(), std::size_t(1 + 1 + 1 + 1 + 3 + 1)); // Init, Erase, UnInit, Init, 3×Program, UnInit
        QVERIFY2(probe.violations.empty(), "call convention violation");
    }

    void partialPagesAreFilledWithEmptyValue()
    {
        FakeProbe probe;
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        // 从页中间开始、到页中间结束
        const std::string data = pattern(0x20);
        QVERIFY2(algo.program({{kFlash + 0x1F0, data}}), algo.error().c_str());
        QVERIFY(probe.programmedPages == std::vector<uint32_t>({kFlash + 0x100, kFlash + 0x200}));
        QVERIFY(probe.flash.substr(0x1F0, 0x20) == data);
        QCOMPARE(probe.flash[0x1EF], char(0xFF));
    }

    void skipsEmptyPages()
    {
        FakeProbe probe;
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        std::string data(0x200, char(0xFF));
        data[0x1FF] = 1; // 只有第二页有内容
        QVERIFY(algo.program({{kFlash, data}}));
        QVERIFY(probe.programmedPages == std::vector<uint32_t>({kFlash + 0x100}));
    }

    void rejectsFirmwareOutsideDevice()
    {
        FakeProbe probe;
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        QVERIFY(!algo.program({{kFlash + kFlashSize - 4, pattern(8)}}));
        QVERIFY(algo.error().find("outside") != std::string::npos);
        QVERIFY(probe.calls.empty());
    }

    void reportsProgramFailure()
    {
        FakeProbe probe;
        probe.failProgramAt = kFlash + 0x200;
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        QVERIFY(!algo.program({{kFlash + 0x100, pattern(0x300)}}));
        QVERIFY(algo.error().find("0x08000200") != std::string::npos);
    }

    void ramTooSmall()
    {
        FakeProbe probe;
        FlashAlgo algo(probe, m_flm, kRam, 0x400, {});
        QVERIFY(!algo.load());
        QVERIFY(algo.error().find("RAM") != std::string::npos);
    }

    void programUsesChipEraseWhenAvailable()
    {
        FakeProbe probe;
        probe.flash.assign(kFlashSize, '\0');
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        const std::string data = pattern(0x300);
        QVERIFY2(algo.program({{kFlash + 0x100, data}}), algo.error().c_str());
        QVERIFY(probe.chipErased);
        QVERIFY(probe.erasedSectors.empty());
        QVERIFY(probe.flash.substr(0x100, 0x300) == data);
        QCOMPARE(probe.flash[0x400], char(0xFF)); // 整片擦除：固件之外也被擦了
    }

    void eraseChipUsesAlgorithmFunction()
    {
        FakeProbe probe;
        probe.flash.assign(kFlashSize, '\0');
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        QVERIFY2(algo.eraseChip(), algo.error().c_str());
        QVERIFY(probe.chipErased);
        QVERIFY(probe.flash == std::string(kFlashSize, char(0xFF)));
    }

    void eraseChipFallsBackToSectors()
    {
        FlmFile flm;
        QVERIFY(FlmFile::parse(bytes(ElfBuilder::buildTestFlm(false)), &flm, nullptr));
        FakeProbe probe;
        FlashAlgo algo(probe, flm, kRam, kRamSize, {});
        QVERIFY(algo.load());
        QVERIFY2(algo.eraseChip(), algo.error().c_str());
        QVERIFY(!probe.chipErased);
        QCOMPARE(probe.erasedSectors.size(), std::size_t(kFlashSize / 0x400));
    }

    void cancelStopsBetweenSteps()
    {
        FakeProbe probe;
        FlashCallbacks callbacks;
        callbacks.cancelled = [] { return true; };
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, callbacks);
        QVERIFY(algo.load());
        QVERIFY(!algo.program({{kFlash, pattern(0x100)}}));
        QVERIFY(algo.error().find("Cancelled") != std::string::npos);
        QVERIFY(probe.programmedPages.empty());
    }

    void progressReachesHundred()
    {
        FakeProbe probe;
        int last = -1;
        FlashCallbacks callbacks;
        callbacks.progress = [&last](int percent) { last = percent; };
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, callbacks);
        QVERIFY(algo.load());
        QVERIFY(algo.program({{kFlash, pattern(0x500)}}));
        QCOMPARE(last, 100);
    }

    void logsPhaseTiming()
    {
        FakeProbe probe;
        std::vector<std::string> logs;
        FlashCallbacks callbacks;
        callbacks.log = [&logs](const std::string &line) { logs.push_back(line); };
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, callbacks, true);
        QVERIFY(algo.load());
        QVERIFY(algo.program({{kFlash, pattern(0x100)}}));

        const auto hasTiming = [&logs](const std::string &phase) {
            const std::string prefix = "Timing: " + phase + ": ";
            return std::any_of(logs.begin(), logs.end(), [&prefix](const std::string &line) {
                return line.compare(0, prefix.size(), prefix) == 0
                        && line.size() > prefix.size() + 3
                        && line.compare(line.size() - 3, 3, " ms") == 0;
            });
        };
        QVERIFY(hasTiming("flash algorithm load"));
        QVERIFY(hasTiming("erase"));
        QVERIFY(hasTiming("program"));
    }

    void timingIsDisabledByDefault()
    {
        FakeProbe probe;
        std::vector<std::string> logs;
        FlashCallbacks callbacks;
        callbacks.log = [&logs](const std::string &line) { logs.push_back(line); };
        FlashAlgo algo(probe, m_flm, kRam, kRamSize, callbacks);
        QVERIFY(algo.load());
        QVERIFY(algo.program({{kFlash, pattern(0x100)}}));

        const auto hasTiming = [&logs](const std::string &line) {
            return line.compare(0, 8, "Timing: ") == 0;
        };
        QVERIFY(!std::any_of(logs.begin(), logs.end(), hasTiming));
    }

    void verifyReportsFirstMismatch()
    {
        FakeProbe probe;
        const std::string data = pattern(0x20);
        probe.flash.replace(0x10, 0x20, data);
        std::string error;
        QVERIFY2(FlashAlgo::verify(probe, {{kFlash + 0x10, data}}, {}, &error), error.c_str());

        probe.flash[0x15] = char(uint8_t(data[5]) ^ 0xFF);
        QVERIFY(!FlashAlgo::verify(probe, {{kFlash + 0x10, data}}, {}, &error));
        QVERIFY(error.find("0x08000015") != std::string::npos);
    }

private:
    FlmFile m_flm;
};

QTEST_APPLESS_MAIN(TestFlashAlgo)
#include "test_flashalgo.moc"
