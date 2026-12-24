#include "analyzer/cli/analysis.h"
#include "analyzer/cli/output.h"

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#ifndef RTS_TOOLS_VERSION
#define RTS_TOOLS_VERSION "0.0.0"
#endif

namespace {

constexpr const char *kProgramName = "rts-mem-analyzer";
constexpr const char *kVersion = RTS_TOOLS_VERSION;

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
            "Usage: rts-mem-analyzer [options] <elf> [map]\n"
            "\n"
            "Analyze ARM ELF/AXF and linker MAP files without the GUI.\n"
            "Outputs JSON by default for integration with editors such as VS Code.\n"
            "\n"
            "Arguments:\n"
            "  elf                   ELF/AXF file to analyze (alternative to --elf).\n"
            "  map                   Optional MAP file (alternative to --map).\n"
            "\n"
            "Options:\n"
            "  -e, --elf <path>      ELF/AXF file to analyze.\n"
            "  -m, --map <path>      Optional linker MAP file.\n"
            "  -f, --format <format> Output format: json (default) or text.\n"
            "  -v, --view <view>     Text view: all (default), layout, or files.\n"
            "      --compact         Emit compact JSON without indentation.\n"
            "  -h, --help            Displays help on commandline options.\n"
            "  -V, --version         Displays version information.\n");
}

void printVersion()
{
    writeStdout(std::string(kProgramName) + " " + kVersion + "\n");
}

bool isSpace(char ch)
{
    return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f' || ch == '\v';
}

std::string trimmed(const std::string &text)
{
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && isSpace(text[begin]))
        ++begin;
    while (end > begin && isSpace(text[end - 1]))
        --end;
    return text.substr(begin, end - begin);
}

std::string toLowerAscii(std::string text)
{
    for (char &ch : text) {
        if (ch >= 'A' && ch <= 'Z')
            ch = char(ch - 'A' + 'a');
    }
    return text;
}

bool readFile(const std::string &path, std::string *data, std::string *error)
{
    errno = 0;
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file) {
        *error = "Cannot open " + path + ": " + std::strerror(errno);
        return false;
    }
    std::string contents;
    char buffer[65536];
    while (file) {
        file.read(buffer, sizeof(buffer));
        contents.append(buffer, std::size_t(file.gcount()));
    }
    if (!file.eof()) {
        *error = "Cannot read " + path + ": " + std::strerror(errno);
        return false;
    }
    *data = std::move(contents);
    return true;
}

std::string absolutePath(const std::string &path)
{
    std::error_code ec;
    const std::filesystem::path absolute =
            std::filesystem::absolute(std::filesystem::u8path(path), ec);
    if (ec)
        return path;
    return absolute.lexically_normal().u8string();
}

struct Options
{
    std::string elfPath;
    std::string mapPath;
    std::string format = "json";
    std::string view = "all";
    bool compact = false;
};

} // namespace

int main(int argc, char *argv[])
{
#ifdef _WIN32
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif

    std::vector<std::string> args;
    args.reserve(argc > 0 ? std::size_t(argc - 1) : 0);
    for (int i = 1; i < argc; ++i)
        args.emplace_back(argv[i]);

    Options options;
    std::vector<std::string> positional;
    std::string parseError;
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
            if (name == "--compact") {
                if (hasEquals)
                    return usageError("Option '--compact' does not take a value.");
                options.compact = true;
                continue;
            }
            if (name == "--elf") {
                if (!takeValue("--elf", hasEquals, inlineValue, &options.elfPath))
                    return usageError(parseError);
                index = currentIndex;
                continue;
            }
            if (name == "--map") {
                if (!takeValue("--map", hasEquals, inlineValue, &options.mapPath))
                    return usageError(parseError);
                index = currentIndex;
                continue;
            }
            if (name == "--format") {
                if (!takeValue("--format", hasEquals, inlineValue, &options.format))
                    return usageError(parseError);
                index = currentIndex;
                continue;
            }
            if (name == "--view") {
                if (!takeValue("--view", hasEquals, inlineValue, &options.view))
                    return usageError(parseError);
                index = currentIndex;
                continue;
            }
            return usageError("Unknown option '" + token + "'.");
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
            if (option != 'e' && option != 'm' && option != 'f' && option != 'v')
                return usageError("Unknown option '" + token + "'.");
            std::string value;
            if (token.size() > 2) {
                value = token[2] == '=' ? token.substr(3) : token.substr(2);
            } else {
                if (index + 1 >= args.size())
                    return usageError(std::string("Missing value after '-") + option + "'.");
                value = args[++index];
            }
            if (option == 'e')
                options.elfPath = value;
            else if (option == 'm')
                options.mapPath = value;
            else if (option == 'f')
                options.format = value;
            else
                options.view = value;
            continue;
        }
    }

    std::size_t positionalIndex = 0;
    if (options.elfPath.empty() && positionalIndex < positional.size())
        options.elfPath = positional[positionalIndex++];
    if (options.mapPath.empty() && positionalIndex < positional.size())
        options.mapPath = positional[positionalIndex++];
    if (positionalIndex < positional.size())
        return usageError("Unexpected argument: " + positional[positionalIndex]);

    if (trimmed(options.elfPath).empty())
        return usageError("No ELF/AXF file specified.");

    const std::string format = toLowerAscii(trimmed(options.format));
    if (format != "json" && format != "text")
        return usageError("Invalid format: " + options.format);
    const std::string view = toLowerAscii(trimmed(options.view));
    if (view != "all" && view != "layout" && view != "files")
        return usageError("Invalid view: " + options.view);

    std::string elfData;
    std::string error;
    if (!readFile(options.elfPath, &elfData, &error)) {
        writeStderr(std::string(kProgramName) + ": " + error + "\n");
        return 1;
    }

    const std::string mapPathInput = trimmed(options.mapPath);
    std::string mapData;
    if (!mapPathInput.empty() && !readFile(mapPathInput, &mapData, &error)) {
        writeStderr(std::string(kProgramName) + ": " + error + "\n");
        return 1;
    }

    MemCli::BuildAnalysis analysis;
    if (!MemCli::analyze(elfData, mapData, &analysis, &error)) {
        writeStderr(std::string(kProgramName) + ": " + error + "\n");
        return 1;
    }

    const std::string elfAbs = absolutePath(options.elfPath);
    const std::string mapAbs =
            mapPathInput.empty() ? std::string() : absolutePath(mapPathInput);
    std::string output;
    if (format == "json") {
        output = MemCli::toJson(analysis, elfAbs, mapAbs, kVersion, options.compact);
        output.push_back('\n');
    } else {
        output = MemCli::toText(analysis, elfAbs, mapAbs, kVersion, view);
    }
    writeStdout(output);
    return 0;
}
