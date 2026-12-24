#ifndef RTS_FLASHER_CLI_PROCESS_H
#define RTS_FLASHER_CLI_PROCESS_H

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace FlasherCli {

// 纯标准库/系统 API 的子进程封装：启动外部命令行工具、读取合并后的 stdout/stderr、
// 轮询退出状态和超时/取消时终止。不依赖 Qt，也不要求在 GUI 线程里运行。
class Process
{
public:
    Process();
    ~Process();
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;

    // 启动 program；输出（stdout+stderr 合并）写到临时文件里，运行期间也可以读。
    bool start(const std::string &program, const std::vector<std::string> &args);
    // 最多等 timeoutMs；返回 true 表示进程已经结束
    bool waitForFinished(int timeoutMs);
    // 非阻塞查询进程是否仍在运行；进程结束后返回 false 并记录退出码
    bool isRunning();
    void terminate();
    void kill();

    bool normalExit() const;
    int exitCode() const;
    std::string errorString() const { return m_error; }
    // 读取输出；maxBytes > 0 时只取末尾 maxBytes 字节
    std::string output(std::size_t maxBytes = 0) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
    std::string m_error;
};

// 在系统临时目录创建一个空文件并返回其路径
bool createTemporaryFile(const std::string &prefix, std::string *path, std::string *error);

// 当前可执行文件所在目录（找不到时返回空）
std::string executableDirectory();

// 在 PATH 中查找可执行文件；找不到返回空
std::string findExecutableInPath(const std::string &name);
bool isExecutableFile(const std::string &path);

} // namespace FlasherCli

#endif // RTS_FLASHER_CLI_PROCESS_H
