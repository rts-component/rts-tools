#include "flasher/cli/process.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace FlasherCli {
namespace {

std::string tempDir()
{
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::temp_directory_path(ec);
    if (ec || dir.empty())
        return "/tmp";
    return dir.string();
}

#ifdef _WIN32
std::string quoteWindowsArg(const std::string &arg)
{
    if (arg.empty())
        return "\"\"";
    if (arg.find_first_of(" \t\n\r\"") == std::string::npos)
        return arg;
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (char ch : arg) {
        if (ch == '\\') {
            ++backslashes;
        } else if (ch == '"') {
            out.append(backslashes * 2 + 1, '\\');
            out.push_back('"');
            backslashes = 0;
        } else {
            out.append(backslashes, '\\');
            backslashes = 0;
            out.push_back(ch);
        }
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}
#else
std::string resolveExecutable(const std::string &program)
{
    if (program.find('/') != std::string::npos)
        return program;
    const char *pathEnv = std::getenv("PATH");
    if (!pathEnv)
        return std::string();
    std::string path(pathEnv);
    std::size_t begin = 0;
    while (begin <= path.size()) {
        std::size_t colon = path.find(':', begin);
        if (colon == std::string::npos)
            colon = path.size();
        const std::string dir = path.substr(begin, colon - begin);
        const std::filesystem::path candidate =
                std::filesystem::path(dir.empty() ? "." : dir) / program;
        std::error_code ec;
        if (std::filesystem::is_regular_file(candidate, ec)
            && ::access(candidate.c_str(), X_OK) == 0) {
            return candidate.string();
        }
        if (colon == path.size())
            break;
        begin = colon + 1;
    }
    return std::string();
}
#endif

} // namespace

struct Process::Impl
{
#ifdef _WIN32
    HANDLE process = nullptr;
    DWORD pid = 0;
#else
    pid_t pid = -1;
#endif
    std::string outputPath;
    bool running = false;
    bool waited = false;
    bool normal = false;
    int code = -1;

    ~Impl()
    {
        if (running) {
#ifdef _WIN32
            TerminateProcess(process, 1);
            WaitForSingleObject(process, INFINITE);
#else
            ::kill(pid, SIGKILL);
            int status = 0;
            ::waitpid(pid, &status, 0);
#endif
            running = false;
        }
        cleanup();
    }

    void terminateProcess()
    {
        if (!running)
            return;
#ifdef _WIN32
        TerminateProcess(process, 1);
#else
        ::kill(pid, SIGTERM);
#endif
    }

    void killProcess()
    {
        if (!running) {
            cleanup();
            return;
        }
#ifdef _WIN32
        TerminateProcess(process, 1);
#else
        ::kill(pid, SIGKILL);
#endif
    }

    void cleanup()
    {
#ifdef _WIN32
        if (process) {
            CloseHandle(process);
            process = nullptr;
        }
#else
        pid = -1;
#endif
        running = false;
        if (!outputPath.empty()) {
            std::error_code ec;
            std::filesystem::remove(outputPath, ec);
            outputPath.clear();
        }
    }

    bool poll()
    {
        if (!running)
            return false;
#ifdef _WIN32
        const DWORD wait = WaitForSingleObject(process, 0);
        if (wait == WAIT_TIMEOUT)
            return true;
        DWORD exitCode = 0;
        if (wait == WAIT_OBJECT_0 && GetExitCodeProcess(process, &exitCode)) {
            code = int(exitCode);
            normal = true;
        } else {
            code = -1;
            normal = false;
        }
        running = false;
        waited = true;
        return false;
#else
        int status = 0;
        const pid_t result = ::waitpid(pid, &status, WNOHANG);
        if (result == 0)
            return true;
        if (result == pid) {
            if (WIFEXITED(status)) {
                normal = true;
                code = WEXITSTATUS(status);
            } else if (WIFSIGNALED(status)) {
                normal = false;
                code = 128 + WTERMSIG(status);
            } else {
                normal = false;
                code = -1;
            }
        } else {
            normal = false;
            code = -1;
        }
        running = false;
        waited = true;
        return false;
#endif
    }
};

Process::Process()
    : m_impl(new Impl)
{
}

Process::~Process() = default;

bool Process::start(const std::string &program, const std::vector<std::string> &args)
{
    if (m_impl->running) {
        m_error = "Process is already running";
        return false;
    }
    m_impl->cleanup();
    std::string tempError;
    std::string outputPath;
    if (!createTemporaryFile("rts-flasher-out", &outputPath, &tempError)) {
        m_error = tempError;
        return false;
    }
    m_impl->outputPath = outputPath;
    m_impl->normal = false;
    m_impl->code = -1;
    m_impl->waited = false;

#ifdef _WIN32
    std::string commandLine = quoteWindowsArg(program);
    for (const std::string &arg : args) {
        commandLine.push_back(' ');
        commandLine.append(quoteWindowsArg(arg));
    }
    std::vector<char> mutableCommand(commandLine.begin(), commandLine.end());
    mutableCommand.push_back('\0');

    SECURITY_ATTRIBUTES attributes;
    std::memset(&attributes, 0, sizeof(attributes));
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    HANDLE outFile = CreateFileA(outputPath.c_str(), GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (outFile == INVALID_HANDLE_VALUE) {
        m_error = "failed to open temporary output file";
        std::error_code ec;
        std::filesystem::remove(outputPath, ec);
        m_impl->outputPath.clear();
        return false;
    }
    STARTUPINFOA startup;
    std::memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = outFile;
    startup.hStdError = outFile;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION info;
    std::memset(&info, 0, sizeof(info));
    const BOOL ok = CreateProcessA(program.c_str(), mutableCommand.data(), nullptr, nullptr,
                                   TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info);
    CloseHandle(outFile);
    if (!ok) {
        const DWORD error = GetLastError();
        m_error = "Windows error " + std::to_string(error);
        std::error_code ec;
        std::filesystem::remove(outputPath, ec);
        m_impl->outputPath.clear();
        return false;
    }
    CloseHandle(info.hThread);
    m_impl->process = info.hProcess;
    m_impl->pid = info.dwProcessId;
    m_impl->running = true;
    return true;
#else
    std::string resolved = resolveExecutable(program);
    if (resolved.empty()) {
        m_error = std::string(std::strerror(ENOENT));
        std::error_code ec;
        std::filesystem::remove(outputPath, ec);
        m_impl->outputPath.clear();
        return false;
    }

    const int outFd = ::open(outputPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (outFd < 0) {
        m_error = "cannot open temporary output file: " + std::string(std::strerror(errno));
        std::error_code ec;
        std::filesystem::remove(outputPath, ec);
        m_impl->outputPath.clear();
        return false;
    }

    std::vector<std::string> storage;
    storage.reserve(args.size() + 1);
    storage.push_back(resolved);
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char *> argv;
    argv.reserve(storage.size() + 1);
    for (std::string &item : storage)
        argv.push_back(item.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, outFd, STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, outFd, STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, outFd);

    pid_t pid = -1;
    const int spawnError = posix_spawnp(&pid, storage[0].c_str(), &actions, nullptr,
                                        argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(outFd);
    if (spawnError != 0) {
        m_error = std::strerror(spawnError);
        std::error_code ec;
        std::filesystem::remove(outputPath, ec);
        m_impl->outputPath.clear();
        return false;
    }
    m_impl->pid = pid;
    m_impl->running = true;
    return true;
#endif
}

bool Process::waitForFinished(int timeoutMs)
{
    if (!m_impl->running)
        return true;
    const auto start = std::chrono::steady_clock::now();
    while (true) {
        if (!m_impl->poll())
            return true;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeoutMs)
            return false;
#ifdef _WIN32
        WaitForSingleObject(m_impl->process, DWORD(std::min<int64_t>(10, timeoutMs - elapsed)));
#else
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
#endif
    }
}

bool Process::isRunning()
{
    return m_impl->poll();
}

void Process::terminate()
{
    if (m_impl->running)
        m_impl->terminateProcess();
}

void Process::kill()
{
    if (m_impl->running)
        m_impl->killProcess();
}

bool Process::normalExit() const
{
    return m_impl->normal;
}

int Process::exitCode() const
{
    return m_impl->code;
}

std::string Process::output(std::size_t maxBytes) const
{
    if (m_impl->outputPath.empty())
        return std::string();
    std::ifstream file(m_impl->outputPath, std::ios::binary);
    if (!file)
        return std::string();
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size < 0)
        return std::string();
    std::streamoff start = 0;
    if (maxBytes > 0 && std::size_t(size) > maxBytes)
        start = size - std::streamoff(maxBytes);
    file.seekg(start, std::ios::beg);
    std::string data;
    data.resize(std::size_t(size - start));
    if (!data.empty())
        file.read(data.data(), std::streamsize(data.size()));
    data.resize(std::size_t(std::max<std::streamsize>(0, file.gcount())));
    return data;
}

bool createTemporaryFile(const std::string &prefix, std::string *path, std::string *error)
{
    std::string pattern = tempDir() + "/" + prefix + "-XXXXXX";
    std::vector<char> buffer(pattern.begin(), pattern.end());
    buffer.push_back('\0');
#ifdef _WIN32
    char tempName[MAX_PATH];
    char tempPath[MAX_PATH];
    if (GetTempPathA(MAX_PATH, tempPath) == 0
        || GetTempFileNameA(tempPath, prefix.c_str(), 0, tempName) == 0) {
        if (error)
            *error = "Cannot create a temporary file";
        return false;
    }
    *path = tempName;
    return true;
#else
    const int fd = ::mkstemp(buffer.data());
    if (fd < 0) {
        if (error)
            *error = std::string("Cannot create a temporary file: ") + std::strerror(errno);
        return false;
    }
    ::close(fd);
    *path = buffer.data();
    return true;
#endif
}

std::string executableDirectory()
{
#ifdef _WIN32
    char buffer[MAX_PATH];
    const DWORD length = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return std::string();
    return std::filesystem::path(std::string(buffer, length)).parent_path().string();
#elif defined(__APPLE__)
    char buffer[4096];
    uint32_t size = sizeof(buffer);
    if (_NSGetExecutablePath(buffer, &size) != 0)
        return std::string();
    std::error_code ec;
    const auto resolved = std::filesystem::weakly_canonical(buffer, ec);
    return (ec ? std::filesystem::path(buffer) : resolved).parent_path().string();
#else
    char buffer[4096];
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length <= 0)
        return std::string();
    return std::filesystem::path(std::string(buffer, std::size_t(length))).parent_path().string();
#endif
}

bool isExecutableFile(const std::string &path)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec))
        return false;
#ifndef _WIN32
    return ::access(path.c_str(), X_OK) == 0;
#else
    return true;
#endif
}

std::string findExecutableInPath(const std::string &name)
{
    if (name.empty())
        return std::string();
    if (name.find('/') != std::string::npos
#ifdef _WIN32
        || name.find('\\') != std::string::npos
#endif
    ) {
        return isExecutableFile(name) ? name : std::string();
    }
    const char *pathEnv = std::getenv("PATH");
    if (!pathEnv)
        return std::string();
    const std::string path(pathEnv);
    const char separator =
#ifdef _WIN32
            ';';
#else
            ':';
#endif
    std::size_t begin = 0;
    while (begin <= path.size()) {
        std::size_t end = path.find(separator, begin);
        if (end == std::string::npos)
            end = path.size();
        const std::string dir = path.substr(begin, end - begin);
        const std::filesystem::path candidate =
                std::filesystem::path(dir.empty() ? "." : dir) / name;
        if (isExecutableFile(candidate.string()))
            return candidate.string();
        if (end == path.size())
            break;
        begin = end + 1;
    }
    return std::string();
}

} // namespace FlasherCli
