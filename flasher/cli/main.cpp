#include "flasher/cli/flasher.h"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#ifndef RTS_TOOLS_VERSION
#define RTS_TOOLS_VERSION "0.0.0"
#endif

namespace {

constexpr const char *kProgramName = "Flasher_cli";
constexpr const char *kVersion = RTS_TOOLS_VERSION;

volatile std::sig_atomic_t g_cancelled = 0;

void handleSignal(int)
{
    g_cancelled = 1;
}

void writeStdout(const std::string &text)
{
    if (!text.empty())
        std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

void writeStderr(const std::string &text)
{
    if (!text.empty())
        std::fwrite(text.data(), 1, text.size(), stderr);
    std::fflush(stderr);
}

int usageError(const std::string &message)
{
    writeStderr(std::string(kProgramName) + ": " + message + "\n"
                + "Try '" + kProgramName + " --help' for more information.\n");
    return 2;
}

void printHelp()
{
    writeStdout(
            "Usage: Flasher_cli [options] [program|erase|verify]\n"
            "\n"
            "Program, erase, or verify ARM firmware with J-Link or DAPLink (OpenOCD),\n"
            "using Keil FLM flash algorithms. Does not depend on Qt.\n"
            "\n"
            "Arguments:\n"
            "  program               Program and verify firmware (default).\n"
            "  erase                 Erase the whole flash using the FLM algorithm.\n"
            "  verify                Verify firmware against target memory.\n"
            "\n"
            "Options:\n"
            "  -o, --operation <op>       Operation: program, erase, or verify.\n"
            "  -f, --firmware <path>      Firmware file (.bin / .hex / .elf / .axf).\n"
            "  -a, --flm <path>           Flash algorithm file (.FLM).\n"
            "  -p, --probe <probe>        Debug probe: jlink (default) or daplink.\n"
            "  -d, --device <name>        Chip name for J-Link (e.g. STM32F103C8).\n"
            "      --bin-address <addr>   Flash address for .bin firmware (default 0x08000000).\n"
            "      --ram-address <addr>   RAM start address for the flash algorithm (default 0x20000000).\n"
            "      --ram-size <size>      RAM size in bytes; 0 means as needed by the algorithm.\n"
            "  -s, --speed <kHz>          SWD clock in kHz (default 4000).\n"
            "      --jlink-commander      Use J-Link Commander's built-in flash download.\n"
            "      --no-run               Do not reset and run after programming/verifying.\n"
            "      --timing               Print per-phase timing measurements for diagnostics.\n"
            "  -h, --help                 Displays help on commandline options.\n"
            "  -V, --version              Displays version information.\n");
}

void printVersion()
{
    writeStdout(std::string(kProgramName) + " " + kVersion + "\n");
}

std::string toLowerAscii(std::string text)
{
    for (char &ch : text) {
        if (ch >= 'A' && ch <= 'Z')
            ch = char(ch - 'A' + 'a');
    }
    return text;
}

bool parseNumber(const std::string &text, uint32_t *value)
{
    if (text.empty())
        return false;
    const bool hex = text.size() > 2 && text[0] == '0'
            && (text[1] == 'x' || text[1] == 'X');
    errno = 0;
    char *end = nullptr;
    const char *start = hex ? text.c_str() + 2 : text.c_str();
    if (hex && *start == '\0')
        return false;
    const unsigned long long parsed = std::strtoull(start, &end, hex ? 16 : 10);
    if (errno != 0 || end == start || *end != '\0'
        || parsed > std::numeric_limits<uint32_t>::max()) {
        return false;
    }
    *value = uint32_t(parsed);
    return true;
}

struct Options
{
    FlasherCli::FlashRequest request;
    bool operationSet = false;
};

} // namespace

int main(int argc, char *argv[])
{
    std::vector<std::string> args;
    args.reserve(argc > 0 ? std::size_t(argc - 1) : 0);
    for (int i = 1; i < argc; ++i)
        args.emplace_back(argv[i]);

    Options options;
    std::string parseError;
    std::vector<std::string> positional;
    bool optionsEnded = false;
    std::size_t currentIndex = 0;

    auto takeValue = [&](const std::string &optionName, bool hasEquals,
                         const std::string &inlineValue, std::string *out) {
        if (hasEquals) {
            *out = inlineValue;
            return true;
        }
        if (currentIndex + 1 >= args.size()) {
            parseError = "Missing value after '" + optionName + "'.";
            return false;
        }
        *out = args[++currentIndex];
        return true;
    };

    auto setOperation = [&](const std::string &value) {
        const std::string op = toLowerAscii(value);
        if (op == "program")
            options.request.operation = FlasherCli::FlashRequest::Operation::Program;
        else if (op == "erase")
            options.request.operation = FlasherCli::FlashRequest::Operation::Erase;
        else if (op == "verify")
            options.request.operation = FlasherCli::FlashRequest::Operation::Verify;
        else
            return false;
        options.operationSet = true;
        return true;
    };

    for (std::size_t index = 0; index < args.size(); ++index) {
        currentIndex = index;
        const std::string &token = args[index];
        if (!optionsEnded && token == "--") {
            optionsEnded = true;
            continue;
        }
        if (optionsEnded || token.empty() || token[0] != '-' || token == "-") {
            positional.push_back(token);
            continue;
        }

        if (token.size() > 2 && token[0] == '-' && token[1] == '-') {
            std::string name = token;
            std::string inlineValue;
            bool hasEquals = false;
            const std::size_t equals = token.find('=');
            if (equals != std::string::npos) {
                name = token.substr(0, equals);
                inlineValue = token.substr(equals + 1);
                hasEquals = true;
            }
            if (name == "--help") {
                if (hasEquals)
                    return usageError("Option '--help' does not take a value.");
                printHelp();
                return 0;
            }
            if (name == "--version") {
                if (hasEquals)
                    return usageError("Option '--version' does not take a value.");
                printVersion();
                return 0;
            }
            if (name == "--jlink-commander") {
                if (hasEquals)
                    return usageError("Option '--jlink-commander' does not take a value.");
                options.request.useJLinkCommander = true;
                continue;
            }
            if (name == "--no-run") {
                if (hasEquals)
                    return usageError("Option '--no-run' does not take a value.");
                options.request.runAfter = false;
                continue;
            }
            if (name == "--timing") {
                if (hasEquals)
                    return usageError("Option '--timing' does not take a value.");
                options.request.timing = true;
                continue;
            }

            std::string value;
            if (name == "--operation" || name == "--firmware" || name == "--flm"
                || name == "--probe" || name == "--device" || name == "--bin-address"
                || name == "--ram-address" || name == "--ram-size" || name == "--speed") {
                if (!takeValue(name, hasEquals, inlineValue, &value))
                    return usageError(parseError);
                index = currentIndex;
            } else {
                return usageError("Unknown option '" + token + "'.");
            }

            if (name == "--operation") {
                if (!setOperation(value))
                    return usageError("Invalid operation: " + value);
            } else if (name == "--firmware") {
                options.request.firmwarePath = value;
            } else if (name == "--flm") {
                options.request.flmPath = value;
            } else if (name == "--probe") {
                const std::string probe = toLowerAscii(value);
                if (probe == "jlink")
                    options.request.probe = FlasherCli::FlashRequest::ProbeType::JLink;
                else if (probe == "daplink" || probe == "dap-link")
                    options.request.probe = FlasherCli::FlashRequest::ProbeType::DapLink;
                else
                    return usageError("Invalid probe: " + value);
            } else if (name == "--device") {
                options.request.device = value;
            } else if (name == "--bin-address") {
                if (!parseNumber(value, &options.request.binAddress))
                    return usageError("Invalid BIN address: " + value);
            } else if (name == "--ram-address") {
                if (!parseNumber(value, &options.request.ramAddress))
                    return usageError("Invalid RAM address: " + value);
            } else if (name == "--ram-size") {
                if (!parseNumber(value, &options.request.ramSize))
                    return usageError("Invalid RAM size: " + value);
            } else if (name == "--speed") {
                uint32_t speed = 0;
                if (!parseNumber(value, &speed) || speed == 0
                    || speed > std::numeric_limits<int>::max()) {
                    return usageError("Invalid speed: " + value);
                }
                options.request.speedKHz = int(speed);
            }
            continue;
        }

        if (token.size() >= 2 && token[0] == '-') {
            if (token == "-h" || token == "-?") {
                printHelp();
                return 0;
            }
            if (token == "-V") {
                printVersion();
                return 0;
            }
            const char option = token[1];
            if (option != 'o' && option != 'f' && option != 'a' && option != 'p'
                && option != 'd' && option != 's') {
                return usageError("Unknown option '" + token + "'.");
            }
            std::string value;
            if (token.size() > 2) {
                value = token[2] == '=' ? token.substr(3) : token.substr(2);
            } else {
                if (index + 1 >= args.size())
                    return usageError(std::string("Missing value after '-") + option + "'.");
                value = args[++index];
            }
            if (option == 'o') {
                if (!setOperation(value))
                    return usageError("Invalid operation: " + value);
            } else if (option == 'f') {
                options.request.firmwarePath = value;
            } else if (option == 'a') {
                options.request.flmPath = value;
            } else if (option == 'p') {
                const std::string probe = toLowerAscii(value);
                if (probe == "jlink")
                    options.request.probe = FlasherCli::FlashRequest::ProbeType::JLink;
                else if (probe == "daplink" || probe == "dap-link")
                    options.request.probe = FlasherCli::FlashRequest::ProbeType::DapLink;
                else
                    return usageError("Invalid probe: " + value);
            } else if (option == 'd') {
                options.request.device = value;
            } else if (option == 's') {
                uint32_t speed = 0;
                if (!parseNumber(value, &speed) || speed == 0
                    || speed > std::numeric_limits<int>::max()) {
                    return usageError("Invalid speed: " + value);
                }
                options.request.speedKHz = int(speed);
            }
            continue;
        }
    }

    for (const std::string &token : positional) {
        if (!options.operationSet && setOperation(token))
            continue;
        return usageError("Unexpected argument: " + token);
    }

    const auto operation = options.request.operation;
    if (options.request.useJLinkCommander
        && options.request.probe != FlasherCli::FlashRequest::ProbeType::JLink) {
        return usageError("Option '--jlink-commander' requires the jlink probe.");
    }
    if (operation != FlasherCli::FlashRequest::Operation::Erase
        && options.request.firmwarePath.empty()) {
        return usageError("No firmware file specified.");
    }
    const bool useCommander = options.request.useJLinkCommander
            && operation != FlasherCli::FlashRequest::Operation::Verify;
    const bool needFlm = operation != FlasherCli::FlashRequest::Operation::Verify
            && !useCommander;
    if (needFlm && options.request.flmPath.empty())
        return usageError("No FLM file specified.");
    if (options.request.probe == FlasherCli::FlashRequest::ProbeType::JLink
        && options.request.device.empty()) {
        return usageError("No chip name specified (use --device).");
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    FlasherCli::FlashCallbacks callbacks;
    callbacks.log = [](const std::string &text) {
        writeStdout(text + "\n");
    };
    callbacks.cancelled = [] { return g_cancelled != 0; };

    const FlasherCli::FlashResult result =
            FlasherCli::runFlash(options.request, callbacks);
    if (result.success) {
        writeStdout("Done: " + result.message + "\n");
        return 0;
    }
    writeStderr(std::string(kProgramName) + ": " + result.message + "\n");
    return 1;
}
