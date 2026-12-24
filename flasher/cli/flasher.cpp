#include "flasher/cli/flasher.h"

#include "flasher/cli/firmwareimage.h"
#include "flasher/cli/flmfile.h"
#include "flasher/cli/gdbremoteprobe.h"
#include "flasher/cli/probeserver.h"
#include "flasher/cli/process.h"
#include "flasher/cli/timing.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

namespace FlasherCli {
namespace {

constexpr int kConnectTimeoutMs = 20000;
constexpr int kCommanderTimeoutMs = 10 * 60 * 1000;

std::string trim(const std::string &text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t'
                           || text[begin] == '\r' || text[begin] == '\n')) {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t'
                           || text[end - 1] == '\r' || text[end - 1] == '\n')) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool startsWith(const std::string &text, const std::string &prefix)
{
    return text.size() >= prefix.size()
            && text.compare(0, prefix.size(), prefix) == 0;
}

bool endsWithIgnoreCase(const std::string &text, const std::string &suffix)
{
    if (text.size() < suffix.size())
        return false;
    const std::size_t offset = text.size() - suffix.size();
    for (std::size_t i = 0; i < suffix.size(); ++i) {
        char a = text[offset + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z')
            a = char(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = char(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

std::string nativePath(std::string path)
{
#ifdef _WIN32
    std::replace(path.begin(), path.end(), '/', '\\');
#endif
    return path;
}

std::string hex32(uint32_t value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "0x%08x", unsigned(value));
    return buffer;
}

class TempFile
{
public:
    TempFile() = default;
    ~TempFile() { remove(); }
    TempFile(const TempFile &) = delete;
    TempFile &operator=(const TempFile &) = delete;

    bool create(const std::string &prefix, std::string *error)
    {
        return createTemporaryFile(prefix, &m_path, error);
    }
    const std::string &path() const { return m_path; }
    void remove()
    {
        if (!m_path.empty()) {
            std::error_code ec;
            std::filesystem::remove(m_path, ec);
            m_path.clear();
        }
    }

private:
    std::string m_path;
};

// 调 JLinkExe 跑一段命令脚本；输出里要出现 okMarker 才算成功
bool runJLinkCommander(const FlashRequest &request, const std::string &script,
                       const std::string &okMarker, const FlashCallbacks &callbacks,
                       std::string *error)
{
#ifdef _WIN32
    const std::string name = "JLink.exe";
#else
    const std::string name = "JLinkExe";
#endif
    const std::string program = ProbeServer::findJLinkTool(name);
    if (program.empty()) {
        *error = "J-Link software not found (" + name
                + "). Install the SEGGER J-Link package.";
        return false;
    }
    TempFile commandFile;
    std::string tempError;
    if (!commandFile.create("rts-flasher-jlink", &tempError)) {
        *error = tempError;
        return false;
    }
    {
        std::ofstream out(std::filesystem::u8path(commandFile.path()),
                          std::ios::binary | std::ios::trunc);
        if (!out) {
            *error = "Cannot write command file: " + commandFile.path();
            return false;
        }
        out << script << "exit\n";
        if (!out) {
            *error = "Cannot write command file: " + commandFile.path();
            return false;
        }
    }

    Process process;
    if (!process.start(program,
                       {"-device", request.device,
                        "-if", "SWD",
                        "-speed", std::to_string(request.speedKHz),
                        "-autoconnect", "1",
                        "-NoGui", "1",
                        "-ExitOnError", "1",
                        "-CommandFile", commandFile.path()})) {
        *error = "Cannot start " + program + ": " + process.errorString();
        return false;
    }
    const auto start = std::chrono::steady_clock::now();
    while (!process.waitForFinished(100)) {
        if (callbacks.cancelled && callbacks.cancelled()) {
            process.kill();
            process.waitForFinished(2000);
            *error = "Cancelled";
            return false;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
        if (elapsed > kCommanderTimeoutMs) {
            process.kill();
            process.waitForFinished(2000);
            *error = "J-Link timed out";
            return false;
        }
    }
    const std::string output = trim(process.output());
    if (callbacks.log)
        callbacks.log(output);
    // 标志要独占一行（连接时的 "Connecting to J-Link ...O.K." 不算）
    bool marked = false;
    std::string errorLine;
    std::size_t begin = 0;
    while (begin <= output.size()) {
        std::size_t newline = output.find('\n', begin);
        if (newline == std::string::npos)
            newline = output.size();
        const std::string text = trim(output.substr(begin, newline - begin));
        if (startsWith(text, okMarker))
            marked = true;
        if (startsWith(text, "Error") || startsWith(text, "****** Error")
            || startsWith(text, "Could not")) {
            errorLine = text;
        }
        if (newline == output.size())
            break;
        begin = newline + 1;
    }
    if (!process.normalExit() || process.exitCode() != 0 || !marked) {
        *error = errorLine.empty() ? "J-Link operation failed"
                                   : "J-Link operation failed: " + errorLine;
        return false;
    }
    return true;
}

} // namespace

FlashResult runFlash(const FlashRequest &request, const FlashCallbacks &callbacks)
{
    using Operation = FlashRequest::Operation;

    auto emitLog = [&callbacks](const std::string &text) {
        if (callbacks.log)
            callbacks.log(text);
    };
    const auto logTiming = [&emitLog](const std::string &line) { emitLog(line); };
    PhaseTimer totalTimer("total", request.timing, logTiming);
    auto emitProgress = [&callbacks](int percent) {
        if (callbacks.progress)
            callbacks.progress(percent);
    };
    auto isCancelled = [&callbacks]() {
        return callbacks.cancelled && callbacks.cancelled();
    };
    auto phase = [&callbacks, &emitLog](int from, int to) {
        FlashCallbacks result;
        result.log = [&emitLog](const std::string &text) { emitLog(text); };
        result.progress = [&callbacks, from, to](int percent) {
            if (callbacks.progress)
                callbacks.progress(from + percent * (to - from) / 100);
        };
        result.cancelled = callbacks.cancelled;
        return result;
    };
    auto done = [](bool success, const std::string &message) {
        return FlashResult{success, message};
    };

    const std::string cancelledMessage = "Cancelled";

    const bool useCommander = request.useJLinkCommander
            && request.probe == FlashRequest::ProbeType::JLink
            && request.operation != Operation::Verify;
    FlmFile flm;
    std::string error;
    const bool needFlm = request.operation != Operation::Verify && !useCommander;
    const bool needFirmware = request.operation != Operation::Erase;

    if (needFlm) {
        PhaseTimer timer("FLM parse", request.timing, logTiming);
        if (!FlmFile::load(request.flmPath, &flm, &error))
            return done(false, error);
        emitLog("Flash algorithm: " + flm.deviceName + ", "
                + std::to_string(flm.deviceSize / 1024) + " KB at "
                + hex32(flm.deviceAddress) + ", page "
                + std::to_string(flm.pageSize) + " bytes, "
                + std::to_string(flm.sectors.size()) + " sector group(s)");
    }

    std::vector<FirmwareSegment> firmware;
    if (needFirmware) {
        PhaseTimer timer("firmware parse", request.timing, logTiming);
        if (!FirmwareImage::load(request.firmwarePath, request.binAddress, &firmware, &error))
            return done(false, error);
        emitLog("Firmware: " + std::to_string(FirmwareImage::totalSize(firmware))
                + " bytes in " + std::to_string(firmware.size()) + " segment(s)");
    }

    if (isCancelled())
        return done(false, cancelledMessage);

    // 不用 FLM：先由 J-Link Commander 完成擦除/下载，之后下面的流程只做校验和复位
    if (useCommander) {
        PhaseTimer timer("J-Link Commander", request.timing, logTiming);
        std::string commanderError;
        if (request.operation == Operation::Erase) {
            emitLog("Erasing with J-Link");
            if (!runJLinkCommander(request, "erase\n", "Erasing done", callbacks,
                                   &commanderError)) {
                return done(false, isCancelled() ? cancelledMessage : commanderError);
            }
            emitProgress(100);
            return done(true, "Erase completed");
        }
        emitLog("Programming with J-Link");
        std::string script;
        if (firmware.size() == 1 && endsWithIgnoreCase(request.firmwarePath, ".bin")) {
            char address[32];
            std::snprintf(address, sizeof(address), "0x%x", unsigned(request.binAddress));
            script = "loadbin \"" + nativePath(request.firmwarePath) + "\", " + address + "\n";
        } else {
            script = "loadfile \"" + nativePath(request.firmwarePath) + "\"\n";
        }
        if (!runJLinkCommander(request, script, "O.K.", callbacks, &commanderError))
            return done(false, isCancelled() ? cancelledMessage : commanderError);
        emitProgress(50);
    }

    ProbeServer server;
    ProbeServer::Config config;
    const bool dapLink = request.probe == FlashRequest::ProbeType::DapLink;
    config.kind = dapLink ? ProbeServer::Kind::OpenOcdCmsisDap : ProbeServer::Kind::JLink;
    config.device = request.device;
    config.speedKHz = request.speedKHz;
    GdbRemoteProbe probe;
    probe.setCancelCheck([&isCancelled] { return isCancelled(); });
    if (dapLink)
        probe.setResetCommand("reset halt");

    // 服务器端口是先探测空闲再交给它绑定的，中间可能被别的进程抢走；这种情况下服务器会立刻退出，换端口重试一次
    std::string connectError;
    bool connected = false;
    {
        PhaseTimer timer("GDB server start/connect", request.timing, logTiming);
        for (int attempt = 0; attempt < 2 && !connected; ++attempt) {
            if (dapLink)
                emitLog("Starting OpenOCD for DAPLink");
            else
                emitLog("Starting J-Link GDB server for " + request.device);
            if (!server.start(config, &error))
                return done(false, error);
            if (probe.open(server.port(), kConnectTimeoutMs,
                           [&server] { return server.isAlive(); })) {
                connected = true;
                break;
            }
            connectError = probe.lastError();
            const std::string serverOutput = trim(server.output());
            if (!serverOutput.empty())
                connectError += '\n' + serverOutput;
            const bool targetProblem = serverOutput.find(dapLink ? "Error:" : "Could not connect")
                    != std::string::npos;
            if (isCancelled() || targetProblem || server.isAlive())
                break;
            server.stop();
        }
    }
    if (!connected)
        return done(false, isCancelled() ? cancelledMessage : connectError);
    emitLog("Connected to the target");

    if (isCancelled())
        return done(false, cancelledMessage);
    {
        PhaseTimer timer("initial reset/halt", request.timing, logTiming);
        if (!probe.reset()) {
            emitLog("Reset failed (" + probe.lastError() + "), trying to halt only");
            if (!probe.halt())
                return done(false, probe.lastError());
        }
    }

    bool success = false;
    std::string message;
    auto verifyFirmware = [&](int from, int to) {
        PhaseTimer timer("verify", request.timing, logTiming);
        return FlashAlgo::verify(probe, firmware, phase(from, to), &message);
    };

    switch (request.operation) {
    case Operation::Erase: {
        FlashAlgo algo(probe, flm, request.ramAddress, request.ramSize, phase(0, 100),
                       request.timing);
        success = algo.load() && algo.eraseChip();
        message = success ? "Erase completed" : algo.error();
        break;
    }
    case Operation::Program: {
        if (!useCommander) {
            FlashAlgo algo(probe, flm, request.ramAddress, request.ramSize, phase(0, 50),
                           request.timing);
            if (!algo.load() || !algo.program(firmware)) {
                message = algo.error();
                break;
            }
        }
        emitLog("Verifying");
        if (!verifyFirmware(50, 100))
            break;
        success = true;
        message = "Program completed and verified";
        break;
    }
    case Operation::Verify:
        emitLog("Verifying");
        success = verifyFirmware(0, 100);
        if (success)
            message = "Verify passed";
        break;
    }

    if (success)
        emitProgress(100);

    if (success && request.runAfter && request.operation != Operation::Erase) {
        PhaseTimer timer("reset/run", request.timing, logTiming);
        // 复位后内核停在复位向量，随后 detach，J-Link 服务器会放开内核让程序跑起来
        // OpenOCD 在 detach 时不会放开内核，所以复位后要明确让它跑起来
        if (!probe.reset() || (dapLink && !probe.runFreely("resume"))) {
            message += "\nWarning: the target could not be reset: " + probe.lastError();
        }
    } else if (!success) {
        PhaseTimer timer("reset after failure", request.timing, logTiming);
        // 失败/取消：内核可能还停在算法的 RAM 残片里，复位一次让目标回到干净的状态
        if (!probe.reset()) {
            emitLog("Reset after failure did not succeed: " + probe.lastError());
        }
    }
    {
        PhaseTimer timer("detach/cleanup", request.timing, logTiming);
        probe.close();
        server.stop();
    }
    return done(success, message);
}

} // namespace FlasherCli
