#include "flasher/cli/probeserver.h"

#include "flasher/cli/process.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <functional>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace FlasherCli {
namespace {

constexpr std::size_t kMaxOutputBytes = 8192;

#ifdef _WIN32
void ensureWinsock()
{
    static bool initialized = [] {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
        return true;
    }();
    (void)initialized;
}

std::string readJLinkRegistry()
{
    const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
    const REGSAM views[] = {
        KEY_READ | KEY_WOW64_64KEY,
        KEY_READ | KEY_WOW64_32KEY,
    };
    for (HKEY root : roots) {
        for (REGSAM view : views) {
            HKEY key = nullptr;
            if (RegOpenKeyExA(root, "Software\\SEGGER\\J-Link", 0, view, &key) != ERROR_SUCCESS)
                continue;
            char buffer[1024];
            DWORD size = sizeof(buffer);
            DWORD type = 0;
            const LONG result = RegQueryValueExA(key, "InstallPath", nullptr, &type,
                                                 reinterpret_cast<BYTE *>(buffer), &size);
            RegCloseKey(key);
            if (result == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)
                && size > 0) {
                buffer[std::min<std::size_t>(size, sizeof(buffer) - 1)] = '\0';
                return buffer;
            }
        }
    }
    return std::string();
}
#endif

uint16_t pickFreePort()
{
#ifdef _WIN32
    ensureWinsock();
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return 0;
#else
    const int s = ::socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0)
        return 0;
#endif
    sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    uint16_t port = 0;
    if (::bind(
#ifdef _WIN32
                s,
#else
                s,
#endif
                reinterpret_cast<const sockaddr *>(&address), sizeof(address)) == 0) {
#ifdef _WIN32
        int length = sizeof(address);
#else
        socklen_t length = sizeof(address);
#endif
        if (::getsockname(
#ifdef _WIN32
                    s,
#else
                    s,
#endif
                    reinterpret_cast<sockaddr *>(&address), &length) == 0) {
            port = ntohs(address.sin_port);
        }
    }
#ifdef _WIN32
    ::closesocket(s);
#else
    ::close(s);
#endif
    return port;
}

std::vector<std::string> jlinkArgs(const ProbeServer::Config &config, uint16_t port)
{
    std::vector<std::string> args = {
        "-device", config.device,
        "-if", "SWD",
        "-speed", std::to_string(config.speedKHz),
        "-port", std::to_string(port),
        "-localhostonly", "1", // 只接受本机连接，别把内核读写开放给局域网
        "-noir",
        "-singlerun",
        "-nogui",
        "-silent",
    };
    if (config.noHalt)
        args.push_back("-nohalt");
    return args;
}

std::vector<std::string> gdbServerCommands(const ProbeServer::Config &config, uint16_t port)
{
    (void)config;
    return {
        "gdb_port " + std::to_string(port),
        "gdb_memory_map disable",
        "gdb_flash_program disable",
        "chip.cpu configure -event gdb-detach { shutdown }",
    };
}

} // namespace

// DAPLink（CMSIS-DAP）：不带芯片专用脚本，直接建一个通用的 Cortex-M 目标。
// preInit 在 init 之前执行，postInit 在 init 之后执行
std::vector<std::string> ProbeServer::openOcdArguments(
        int speedKHz, const std::vector<std::string> &preInit,
        const std::vector<std::string> &postInit)
{
    std::vector<std::string> commands = {
        "bindto 127.0.0.1", // 只接受本机连接
        "telnet_port disabled",
        "tcl_port disabled",
        "transport select swd",
        "adapter speed " + std::to_string(speedKHz),
        // 没有 srst 线，靠 SYSRESETREQ 做真正的系统复位；少了这两行，OpenOCD 只复位内核，
        // 外设（时钟树、Flash 控制器）还留着应用程序配好的状态，算法写 Flash 会悄悄失败
        "reset_config srst_nogate",
        "swd newdap chip cpu -enable",
        "dap create chip.dap -chain-position chip.cpu",
        "target create chip.cpu cortex_m -dap chip.dap",
        "chip.cpu cortex_m reset_config sysresetreq",
    };
    commands.insert(commands.end(), preInit.begin(), preInit.end());
    commands.push_back("init");
    commands.insert(commands.end(), postInit.begin(), postInit.end());
    std::vector<std::string> args = {"-f", "interface/cmsis-dap.cfg"};
    for (const std::string &command : commands) {
        args.push_back("-c");
        args.push_back(command);
    }
    return args;
}

std::string ProbeServer::findJLinkTool(const std::string &name)
{
    const std::string inPath = findExecutableInPath(name);
    if (!inPath.empty())
        return inPath;

#ifdef _WIN32
    const std::string installPath = readJLinkRegistry();
    if (!installPath.empty()) {
        const std::filesystem::path candidate = std::filesystem::u8path(installPath) / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec))
            return candidate.u8string();
    }
#endif

    // 再检查 SEGGER 的默认安装位置，兼容未写入注册表的安装。
    std::vector<std::string> roots;
#ifdef _WIN32
    roots = {"C:/Program Files/SEGGER", "C:/Program Files (x86)/SEGGER"};
#elif defined(__APPLE__)
    roots = {"/Applications/SEGGER"};
#else
    roots = {"/opt/SEGGER"};
#endif
    for (const std::string &root : roots) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec))
            continue;
        std::vector<std::string> dirs;
        for (const auto &entry :
             std::filesystem::directory_iterator(std::filesystem::u8path(root), ec)) {
            if (ec)
                break;
            const std::string dirName = entry.path().filename().u8string();
            if (dirName.compare(0, 4, "JLink") == 0 && entry.is_directory(ec))
                dirs.push_back(dirName);
        }
        std::sort(dirs.begin(), dirs.end(), std::greater<std::string>());
        for (const std::string &dir : dirs) {
            const std::filesystem::path candidate =
                    std::filesystem::u8path(root) / dir / name;
            if (std::filesystem::is_regular_file(candidate, ec))
                return candidate.u8string();
        }
    }
    return std::string();
}

std::string ProbeServer::findOpenOcd()
{
#ifdef _WIN32
    const std::string name = "openocd.exe";
#else
    const std::string name = "openocd";
#endif
    // 先找随程序带的，再查 PATH
    const std::string appDir = executableDirectory();
    if (!appDir.empty()) {
        const std::filesystem::path bundled =
                std::filesystem::u8path(appDir) / "openocd" / "bin" / name;
        if (isExecutableFile(bundled.u8string()))
            return bundled.u8string();
    }
    return findExecutableInPath(name);
}

struct ProbeServer::Impl
{
    std::unique_ptr<Process> process;
    uint16_t port = 0;
};

ProbeServer::ProbeServer()
    : m_impl(new Impl)
{
}

ProbeServer::~ProbeServer()
{
    stop();
}

bool ProbeServer::start(const Config &config, std::string *error)
{
    stop();
    m_impl->process = std::make_unique<Process>();
    m_impl->port = 0;

    const bool openOcd = config.kind == Kind::OpenOcdCmsisDap;
    std::string program;
    if (openOcd) {
        program = ProbeServer::findOpenOcd();
        if (program.empty()) {
            if (error)
                *error = "OpenOCD not found. Install OpenOCD and make sure it is in PATH.";
            return false;
        }
    } else {
#ifdef _WIN32
        const std::string name = "JLinkGDBServerCL.exe";
#else
        const std::string name = "JLinkGDBServerCLExe";
#endif
        program = findJLinkTool(name);
        if (program.empty()) {
            if (error) {
                *error = "J-Link software not found (" + name
                        + "). Install the SEGGER J-Link package.";
            }
            return false;
        }
    }

    const uint16_t port = pickFreePort();
    if (port == 0) {
        if (error)
            *error = "No free local port for the GDB server";
        return false;
    }

    const std::vector<std::string> args = openOcd
            ? openOcdArguments(config.speedKHz, gdbServerCommands(config, port))
            : jlinkArgs(config, port);

    if (!m_impl->process->start(program, args)) {
        if (error)
            *error = "Cannot start " + program + ": " + m_impl->process->errorString();
        return false;
    }
    m_impl->port = port;
    return true;
}

void ProbeServer::stop()
{
    if (!m_impl || !m_impl->process)
        return;
    Process &process = *m_impl->process;
    if (!process.isRunning())
        return;
    // 客户端先 detach，-singlerun 的服务器会自己退出；给它一点时间，不行再杀
    if (!process.waitForFinished(1500)) {
        process.terminate();
        if (!process.waitForFinished(1500)) {
            process.kill();
            process.waitForFinished(1500);
        }
    }
}

uint16_t ProbeServer::port() const
{
    return m_impl ? m_impl->port : 0;
}

bool ProbeServer::isAlive()
{
    if (!m_impl || !m_impl->process)
        return false;
    return m_impl->process->isRunning();
}

std::string ProbeServer::output()
{
    if (!m_impl || !m_impl->process)
        return std::string();
    return m_impl->process->output(kMaxOutputBytes);
}

} // namespace FlasherCli
