#include "flasher/cli/gdbremoteprobe.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace FlasherCli {
namespace {

constexpr int kMaxResend = 3;
constexpr int kPollSliceMs = 100; // 长等待按这个粒度切开，好响应取消
constexpr int kMaxXmlIncludeDepth = 4;
constexpr int kLegacyXpsr = 25; // 没有 target.xml 时 ARM Cortex-M 的传统编号
constexpr int kInterruptReplyMs = 2000;

using Socket = std::intptr_t;
constexpr Socket kInvalidSocket = -1;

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
#endif

Socket createTcpSocket()
{
#ifdef _WIN32
    ensureWinsock();
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    return s == INVALID_SOCKET ? kInvalidSocket : Socket(s);
#else
    return ::socket(AF_INET, SOCK_STREAM, 0);
#endif
}

void closeSocketHandle(Socket s)
{
    if (s == kInvalidSocket)
        return;
#ifdef _WIN32
    ::closesocket(SOCKET(s));
#else
    ::close(int(s));
#endif
}

int lastSocketError()
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

bool isWouldBlock(int error)
{
#ifdef _WIN32
    return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS
            || error == WSAEALREADY || error == WSAEINTR;
#else
    return error == EINPROGRESS || error == EWOULDBLOCK || error == EAGAIN || error == EINTR;
#endif
}

bool setNonBlocking(Socket s)
{
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(SOCKET(s), FIONBIO, &mode) == 0;
#else
    const int flags = ::fcntl(int(s), F_GETFL, 0);
    if (flags < 0)
        return false;
    return ::fcntl(int(s), F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

// 等待套接字可读（write=false）或可写（write=true），返回 >0 就绪，0 超时，<0 出错
int waitSocket(Socket s, bool write, int timeoutMs)
{
    if (timeoutMs < 0)
        timeoutMs = 0;
#ifdef _WIN32
    fd_set set;
    FD_ZERO(&set);
    FD_SET(SOCKET(s), &set);
    timeval tv;
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    const int rc = ::select(0, write ? nullptr : &set, write ? &set : nullptr, nullptr, &tv);
    return rc;
#else
    pollfd fd;
    fd.fd = int(s);
    fd.events = write ? POLLOUT : POLLIN;
    fd.revents = 0;
    int rc;
    do {
        rc = ::poll(&fd, 1, timeoutMs);
    } while (rc < 0 && errno == EINTR);
    if (rc > 0 && (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
        return 1; // 让调用方的 send/recv 返回具体错误
    return rc;
#endif
}

bool sendAll(Socket s, const std::string &data, int timeoutMs = 3000)
{
    std::size_t sent = 0;
    const auto start = std::chrono::steady_clock::now();
    while (sent < data.size()) {
#ifdef _WIN32
        const int flags = 0;
#elif defined(MSG_NOSIGNAL)
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;
#endif
        const auto n = ::send(
#ifdef _WIN32
                SOCKET(s),
#else
                int(s),
#endif
                data.data() + sent, int(data.size() - sent), flags);
        if (n > 0) {
            sent += std::size_t(n);
            continue;
        }
        const int error = lastSocketError();
        if (n < 0 && isWouldBlock(error)) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
            const int remaining = timeoutMs - int(elapsed);
            if (remaining <= 0)
                return false;
            if (waitSocket(s, true, (std::min)(remaining, kPollSliceMs)) < 0)
                return false;
            continue;
        }
        return false;
    }
    return true;
}

uint8_t checksum(const std::string &payload)
{
    uint8_t sum = 0;
    for (char c : payload)
        sum = uint8_t(sum + uint8_t(c));
    return sum;
}

std::string hexValue(uint32_t value, int width = 0)
{
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%0*x", width, unsigned(value));
    return buffer;
}

// 寄存器值在 RSP 里是目标字节序（小端）的十六进制
std::string littleEndianHex(uint32_t value)
{
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02x%02x%02x%02x",
                  unsigned(value & 0xFF), unsigned((value >> 8) & 0xFF),
                  unsigned((value >> 16) & 0xFF), unsigned((value >> 24) & 0xFF));
    return buffer;
}

std::string toHex(const std::string &bytes)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (char c : bytes) {
        const uint8_t value = uint8_t(c);
        out.push_back(digits[value >> 4]);
        out.push_back(digits[value & 0x0F]);
    }
    return out;
}

int hexDigit(char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

bool decodeHex(const std::string &text, std::string *out)
{
    if (text.size() % 2 != 0)
        return false;
    std::string result;
    result.reserve(text.size() / 2);
    for (std::size_t i = 0; i < text.size(); i += 2) {
        const int hi = hexDigit(text[i]);
        const int lo = hexDigit(text[i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        result.push_back(char((hi << 4) | lo));
    }
    *out = std::move(result);
    return true;
}

bool parseInt(const std::string &text, int base, int *value)
{
    if (text.empty())
        return false;
    int result = 0;
    for (char ch : text) {
        int digit;
        if (ch >= '0' && ch <= '9')
            digit = ch - '0';
        else if (base == 16 && ch >= 'a' && ch <= 'f')
            digit = ch - 'a' + 10;
        else if (base == 16 && ch >= 'A' && ch <= 'F')
            digit = ch - 'A' + 10;
        else
            return false;
        if (digit >= base)
            return false;
        result = result * base + digit;
    }
    *value = result;
    return true;
}

bool isStopReply(const std::string &payload)
{
    return !payload.empty() && (payload[0] == 'T' || payload[0] == 'S');
}

std::string toLowerAscii(std::string text)
{
    for (char &ch : text) {
        if (ch >= 'A' && ch <= 'Z')
            ch = char(ch - 'A' + 'a');
    }
    return text;
}

std::string decodeXmlEntities(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out.push_back(text[i]);
            continue;
        }
        const std::size_t semi = text.find(';', i + 1);
        if (semi == std::string::npos) {
            out.push_back(text[i]);
            continue;
        }
        const std::string entity = text.substr(i + 1, semi - i - 1);
        if (entity == "amp")
            out.push_back('&');
        else if (entity == "lt")
            out.push_back('<');
        else if (entity == "gt")
            out.push_back('>');
        else if (entity == "quot")
            out.push_back('"');
        else if (entity == "apos")
            out.push_back('\'');
        else if (!entity.empty() && entity[0] == '#') {
            int code = 0;
            const bool ok = entity.size() > 1 && entity[1] == 'x'
                    ? parseInt(entity.substr(2), 16, &code)
                    : parseInt(entity.substr(1), 10, &code);
            if (ok && code > 0 && code < 128)
                out.push_back(char(code));
        } else {
            out.append(text, i, semi - i + 1);
        }
        i = semi;
    }
    return out;
}

struct XmlTag
{
    std::string name;
    bool closing = false;
    std::map<std::string, std::string> attributes;
};

// 极简 XML 开始标签扫描：只用于 GDB target.xml 的 <reg>/<include> 属性
std::size_t parseXmlTag(const std::string &xml, std::size_t pos, XmlTag *tag)
{
    // pos 指向 '<'
    std::size_t i = pos + 1;
    if (i >= xml.size())
        return std::string::npos;
    if (xml.compare(i, 3, "!--") == 0) {
        const std::size_t end = xml.find("-->", i + 3);
        return end == std::string::npos ? std::string::npos : end + 3;
    }
    tag->closing = false;
    if (xml[i] == '/') {
        tag->closing = true;
        ++i;
    }
    // 跳过 <?...?> / <!DOCTYPE...> 等声明
    if (i < xml.size() && (xml[i] == '?' || xml[i] == '!')) {
        const std::size_t end = xml.find('>', i);
        return end == std::string::npos ? std::string::npos : end + 1;
    }
    const std::size_t nameStart = i;
    while (i < xml.size() && xml[i] != ' ' && xml[i] != '\t' && xml[i] != '\r'
           && xml[i] != '\n' && xml[i] != '/' && xml[i] != '>') {
        ++i;
    }
    std::string name = xml.substr(nameStart, i - nameStart);
    const std::size_t colon = name.rfind(':');
    if (colon != std::string::npos)
        name = name.substr(colon + 1);
    tag->name = name;
    tag->attributes.clear();

    while (i < xml.size()) {
        while (i < xml.size() && (xml[i] == ' ' || xml[i] == '\t' || xml[i] == '\r'
                                  || xml[i] == '\n' || xml[i] == '/')) {
            if (xml[i] == '/' && i + 1 < xml.size() && xml[i + 1] == '>')
                return i + 2;
            ++i;
        }
        if (i >= xml.size())
            return std::string::npos;
        if (xml[i] == '>')
            return i + 1;
        const std::size_t attrStart = i;
        while (i < xml.size() && xml[i] != '=' && xml[i] != ' ' && xml[i] != '\t'
               && xml[i] != '\r' && xml[i] != '\n' && xml[i] != '>' && xml[i] != '/') {
            ++i;
        }
        const std::string attrName = xml.substr(attrStart, i - attrStart);
        while (i < xml.size() && (xml[i] == ' ' || xml[i] == '\t' || xml[i] == '\r'
                                  || xml[i] == '\n')) {
            ++i;
        }
        if (i >= xml.size() || xml[i] != '=') {
            if (i < xml.size() && xml[i] == '>')
                return i + 1;
            continue;
        }
        ++i;
        while (i < xml.size() && (xml[i] == ' ' || xml[i] == '\t' || xml[i] == '\r'
                                  || xml[i] == '\n')) {
            ++i;
        }
        if (i >= xml.size() || (xml[i] != '"' && xml[i] != '\''))
            continue;
        const char quote = xml[i++];
        const std::size_t valueStart = i;
        while (i < xml.size() && xml[i] != quote)
            ++i;
        const std::string value = xml.substr(valueStart, i - valueStart);
        if (i < xml.size())
            ++i;
        if (!attrName.empty())
            tag->attributes[attrName] = decodeXmlEntities(value);
    }
    return std::string::npos;
}

bool startRequested(int probeRegister, const std::string &lowerName)
{
    if (lowerName.size() >= 2 && lowerName[0] == 'r') {
        int number = -1;
        if (parseInt(lowerName.substr(1), 10, &number) && number >= 0 && number <= 12)
            return probeRegister == number;
    }
    if (lowerName == "sp" || lowerName == "r13")
        return probeRegister == Probe::SP;
    if (lowerName == "lr" || lowerName == "r14")
        return probeRegister == Probe::LR;
    if (lowerName == "pc" || lowerName == "r15")
        return probeRegister == Probe::PC;
    if (lowerName == "xpsr" || lowerName == "cpsr" || lowerName == "psr")
        return probeRegister == Probe::XPSR;
    return false;
}

} // namespace

GdbRemoteProbe::GdbRemoteProbe() = default;

GdbRemoteProbe::~GdbRemoteProbe()
{
    close();
}

std::string GdbRemoteProbe::escapePayload(const std::string &payload)
{
    std::string out;
    out.reserve(payload.size());
    for (char c : payload) {
        if (c == '$' || c == '#' || c == '}' || c == '*') {
            out.push_back('}');
            out.push_back(char(c ^ 0x20));
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::string GdbRemoteProbe::encodePacket(const std::string &payload)
{
    const std::string escaped = escapePayload(payload);
    std::string packet;
    packet.push_back('$');
    packet.append(escaped);
    packet.push_back('#');
    packet.append(hexValue(checksum(escaped), 2));
    return packet;
}

std::string GdbRemoteProbe::decodePayload(const std::string &raw)
{
    std::string out;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c == '}' && i + 1 < raw.size()) {
            out.push_back(char(raw[++i] ^ 0x20));
        } else if (c == '*' && i + 1 < raw.size() && !out.empty()) {
            const int count = uint8_t(raw[++i]) - 29; // 游程编码：重复前一个字符
            out.append(std::size_t(count > 0 ? count : 0), out.back());
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool GdbRemoteProbe::open(uint16_t port, int timeoutMs, const std::function<bool()> &alive)
{
    close();
    m_buffer.clear();
    m_running = false;
    m_registerMap.clear();
    m_registerMap[Probe::XPSR] = kLegacyXpsr;

    const auto start = std::chrono::steady_clock::now();
    while (true) {
        Socket s = createTcpSocket();
        if (s == kInvalidSocket)
            return setError("Cannot create a socket");
        setNonBlocking(s);

        sockaddr_in address;
        std::memset(&address, 0, sizeof(address));
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

        bool connected = false;
        const int rc = ::connect(
#ifdef _WIN32
                SOCKET(s),
#else
                int(s),
#endif
                reinterpret_cast<sockaddr *>(&address), sizeof(address));
        if (rc == 0) {
            connected = true;
        } else if (isWouldBlock(lastSocketError())) {
            // 非阻塞 connect 正在建立，按 100ms 切片等待，期间响应取消/进程退出/总超时
            while (true) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start).count();
                if (elapsed >= timeoutMs)
                    break;
                if (cancelled()) {
                    closeSocketHandle(s);
                    return setError("Cancelled");
                }
                if (alive && !alive()) {
                    closeSocketHandle(s);
                    return setError("The GDB server exited before accepting a connection");
                }
                const int slice = int((std::min<int64_t>)(kPollSliceMs, timeoutMs - elapsed));
                const int wait = waitSocket(s, true, (std::max)(1, slice));
                if (wait < 0) {
#ifdef _WIN32
                    const int error = WSAGetLastError();
#else
                    const int error = errno;
#endif
                    if (error != EINTR)
                        break;
                }
                if (wait > 0) {
                    int socketError = 0;
#ifdef _WIN32
                    int length = sizeof(socketError);
#else
                    socklen_t length = sizeof(socketError);
#endif
                    if (getsockopt(
#ifdef _WIN32
                                SOCKET(s), SOL_SOCKET, SO_ERROR,
#else
                                int(s), SOL_SOCKET, SO_ERROR,
#endif
                                reinterpret_cast<char *>(&socketError), &length) == 0
                        && socketError == 0) {
                        connected = true;
                    }
                    break;
                }
            }
        }

        if (connected) {
            m_socket = s;
            break;
        }
        closeSocketHandle(s);

        if (cancelled())
            return setError("Cancelled");
        if (alive && !alive())
            return setError("The GDB server exited before accepting a connection");
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeoutMs) {
            return setError("Cannot connect to the GDB server on port "
                            + std::to_string(port));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::string reply;
    if (transact("qSupported:swbreak+;hwbreak+", &reply)) {
        std::size_t begin = 0;
        while (begin <= reply.size()) {
            std::size_t semi = reply.find(';', begin);
            if (semi == std::string::npos)
                semi = reply.size();
            const std::string item = reply.substr(begin, semi - begin);
            if (item.compare(0, 11, "PacketSize=") == 0) {
                int size = 0;
                if (parseInt(item.substr(11), 16, &size) && size >= 64)
                    m_packetSize = size;
            }
            if (semi == reply.size())
                break;
            begin = semi + 1;
        }
    }

    // 查询一次停止状态，确认服务器已经连上目标
    if (!transact("?", &reply))
        return false;
    resolveRegisters();
    return true;
}

void GdbRemoteProbe::close()
{
    if (m_socket != kInvalidSocket) {
        if (m_running && !m_leaveRunningOnClose)
            interrupt();
        std::string reply;
        transact("D", &reply, 1000);
        closeSocketHandle(m_socket);
        m_socket = kInvalidSocket;
    }
    m_buffer.clear();
    m_running = false;
}

bool GdbRemoteProbe::isOpen() const
{
    return m_socket != kInvalidSocket;
}

bool GdbRemoteProbe::fillBuffer(int timeoutMs)
{
    if (timeoutMs < 0)
        timeoutMs = 0;
    const auto start = std::chrono::steady_clock::now();
    while (true) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
        const int remaining = timeoutMs - int(elapsed);
        const int wait = waitSocket(m_socket, false, (std::max)(0, remaining));
        if (wait < 0) {
#ifndef _WIN32
            if (errno == EINTR)
                continue;
#endif
            return false;
        }
        if (wait == 0)
            return false;

        bool received = false;
        while (true) {
            char chunk[4096];
            const auto n = ::recv(
#ifdef _WIN32
                    SOCKET(m_socket),
#else
                    int(m_socket),
#endif
                    chunk, sizeof(chunk), 0);
            if (n > 0) {
                m_buffer.append(chunk, std::size_t(n));
                received = true;
                continue;
            }
            if (n == 0)
                return received; // 对端关闭
            const int error = lastSocketError();
            if (isWouldBlock(error))
                break;
#ifdef _WIN32
            if (error == WSAEINTR)
#else
            if (error == EINTR)
#endif
                continue;
            return false;
        }
        if (received)
            return true;
    }
}

bool GdbRemoteProbe::sendPacket(const std::string &payload)
{
    const std::string packet = encodePacket(payload);
    for (int attempt = 0; attempt < kMaxResend; ++attempt) {
        if (!sendAll(m_socket, packet)) {
            return setError("Failed to send to the GDB server");
        }

        // 等对方的 '+'（收到）或 '-'（要求重发）
        const auto start = std::chrono::steady_clock::now();
        while (true) {
            const std::size_t ack = m_buffer.find('+');
            const std::size_t nak = m_buffer.find('-');
            if (ack != std::string::npos
                && (nak == std::string::npos || ack < nak)) {
                m_buffer.erase(0, ack + 1);
                return true;
            }
            if (nak != std::string::npos) {
                m_buffer.erase(0, nak + 1);
                break;
            }
            // 没有 ack 但已经有包头：服务器可能工作在不回 ack 的模式，直接当作成功
            if (m_buffer.find('$') != std::string::npos)
                return true;
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - start).count();
            const int remaining = 2000 - int(elapsed);
            if (remaining <= 0 || !fillBuffer(remaining))
                return setError("The GDB server did not respond");
        }
    }
    return setError("The GDB server rejected the packet");
}

bool GdbRemoteProbe::receivePacket(std::string *payload, int timeoutMs)
{
    const auto start = std::chrono::steady_clock::now();
    while (true) {
        const std::size_t begin = m_buffer.find('$');
        if (begin != std::string::npos) {
            const std::size_t hash = m_buffer.find('#', begin);
            if (hash != std::string::npos && m_buffer.size() >= hash + 3) {
                const std::string raw = m_buffer.substr(begin + 1, hash - begin - 1);
                const std::string sumText = m_buffer.substr(hash + 1, 2);
                m_buffer.erase(0, hash + 3);
                int expected = -1;
                if (!parseInt(sumText, 16, &expected) || expected != checksum(raw)) {
                    sendAll(m_socket, "-");
                    continue;
                }
                sendAll(m_socket, "+");
                *payload = decodePayload(raw);
                return true;
            }
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
        const int remaining = timeoutMs - int(elapsed);
        if (remaining <= 0 || !fillBuffer(remaining))
            return setError("The GDB server did not respond");
    }
}

bool GdbRemoteProbe::transact(const std::string &payload, std::string *reply, int timeoutMs)
{
    if (!isOpen())
        return setError("Not connected to the GDB server");
    if (!sendPacket(payload))
        return false;
    while (true) {
        if (!receivePacket(reply, timeoutMs))
            return false;
        // 服务器经 O 包转发的控制台输出（"OK" 只有两个字节，不算）
        if (reply->size() > 2 && (*reply)[0] == 'O')
            continue;
        return true;
    }
}

bool GdbRemoteProbe::expectOk(const std::string &payload)
{
    std::string reply;
    if (!transact(payload, &reply))
        return false;
    if (reply != "OK") {
        return setError("The GDB server replied \"" + reply + "\"");
    }
    return true;
}

bool GdbRemoteProbe::monitor(const std::string &command)
{
    // 回复是 OK，或者（J-Link 等）直接是命令输出文本的十六进制；E 开头是错误
    std::string reply;
    if (!transact("qRcmd," + toHex(command), &reply))
        return false;
    if (reply == "OK")
        return true;
    const bool isErrorCode = reply.size() == 3 && reply[0] == 'E';
    if (isErrorCode || reply.empty())
        return setError("The GDB server replied \"" + reply + "\"");
    return true;
}

bool GdbRemoteProbe::interrupt()
{
    sendAll(m_socket, std::string(1, '\x03'), 1000);
    std::string reply;
    while (receivePacket(&reply, kInterruptReplyMs)) {
        if (isStopReply(reply)) {
            m_running = false;
            return true;
        }
    }
    m_running = false;
    return false;
}

bool GdbRemoteProbe::halt()
{
    if (m_running)
        return interrupt();
    return monitor("halt");
}

bool GdbRemoteProbe::runFreely(const std::string &monitorCommand)
{
    return monitor(monitorCommand);
}

bool GdbRemoteProbe::reset()
{
    if (m_running && !interrupt())
        return false;
    if (!monitor(m_resetCommand))
        return false;
    return monitor("halt");
}

bool GdbRemoteProbe::resume()
{
    if (!isOpen())
        return setError("Not connected to the GDB server");
    if (!sendPacket("c"))
        return false;
    m_running = true;
    return true;
}

bool GdbRemoteProbe::readXml(const std::string &annex, std::string *xml)
{
    xml->clear();
    std::string text;
    while (true) {
        std::string reply;
        const std::string request = "qXfer:features:read:" + annex + ":"
                + hexValue(uint32_t(text.size())) + "," + hexValue(0x400);
        if (!transact(request, &reply) || reply.empty()
            || (reply[0] != 'm' && reply[0] != 'l')) {
            return false;
        }
        text.append(reply, 1, std::string::npos);
        if (reply[0] == 'l')
            break;
        if (text.size() > 256 * 1024)
            return false;
    }
    *xml = std::move(text);
    return true;
}

std::map<int, int> GdbRemoteProbe::parseRegisterMap(
        const std::string &targetXml,
        const std::function<std::string(const std::string &)> &include)
{
    std::map<int, int> map;
    int next = 0;

    // 按文档顺序给 <reg> 编号（regnum 属性能改写编号）；<xi:include> 就地展开
    std::function<void(const std::string &, int)> walk =
            [&](const std::string &xml, int depth) {
                std::size_t pos = 0;
                while (true) {
                    const std::size_t open = xml.find('<', pos);
                    if (open == std::string::npos)
                        break;
                    XmlTag tag;
                    const std::size_t nextPos = parseXmlTag(xml, open, &tag);
                    if (nextPos == std::string::npos)
                        break;
                    pos = nextPos;
                    if (tag.closing)
                        continue;
                    if (tag.name == "include" && include && depth < kMaxXmlIncludeDepth) {
                        const auto hrefIt = tag.attributes.find("href");
                        if (hrefIt != tag.attributes.end() && !hrefIt->second.empty()) {
                            const std::string included = include(hrefIt->second);
                            if (!included.empty())
                                walk(included, depth + 1);
                        }
                    } else if (tag.name == "reg") {
                        const auto regnumIt = tag.attributes.find("regnum");
                        int regnum = 0;
                        if (regnumIt != tag.attributes.end()
                            && parseInt(regnumIt->second, 10, &regnum)) {
                            next = regnum;
                        }
                        int matched = -1;
                        const auto nameIt = tag.attributes.find("name");
                        if (nameIt != tag.attributes.end()) {
                            const std::string lower = toLowerAscii(nameIt->second);
                            for (int candidate : {int(Probe::R0), int(Probe::R1),
                                                  int(Probe::R2), int(Probe::R3),
                                                  int(Probe::R9), int(Probe::SP),
                                                  int(Probe::LR), int(Probe::PC),
                                                  int(Probe::XPSR)}) {
                                if (startRequested(candidate, lower)) {
                                    matched = candidate;
                                    break;
                                }
                            }
                        }
                        if (matched >= 0 && map.find(matched) == map.end())
                            map[matched] = next;
                        ++next;
                    }
                }
            };
    walk(targetXml, 0);
    return map;
}

void GdbRemoteProbe::resolveRegisters()
{
    // 寄存器编号以服务器给的 target.xml 为准（J-Link 的 xpsr 是 25，OpenOCD 不是）；
    // 取不到就沿用默认编号
    std::string xml;
    if (!readXml("target.xml", &xml))
        return;
    const std::map<int, int> parsed = parseRegisterMap(
            xml, [this](const std::string &href) {
                std::string included;
                return readXml(href, &included) ? included : std::string();
            });
    for (const auto &entry : parsed)
        m_registerMap[entry.first] = entry.second;
}

bool GdbRemoteProbe::waitHalted(int timeoutMs)
{
    if (!m_running)
        return true;

    std::string reply;
    const auto start = std::chrono::steady_clock::now();
    while (true) {
        if (cancelled()) {
            interrupt();
            return setError("Cancelled");
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start).count();
        const int remaining = timeoutMs - int(elapsed);
        if (remaining <= 0) {
            interrupt(); // 超时：把内核强制停住，免得它在后台继续跑
            return setError("Timed out waiting for the target to stop");
        }
        if (!receivePacket(&reply, (std::min)(remaining, kPollSliceMs)))
            continue; // 这一小段没有数据，回到循环检查取消和总超时

        if (isStopReply(reply)) {
            m_running = false;
            return true;
        }
        if (!reply.empty() && (reply[0] == 'W' || reply[0] == 'X')) {
            m_running = false;
            return setError("The target exited unexpectedly");
        }
    }
}

bool GdbRemoteProbe::readMemory(std::uint32_t address, int length,
                                std::vector<std::uint8_t> *out)
{
    out->clear();
    const int chunk = (std::max)(16, (m_packetSize - 16) / 2); // 回复是十六进制，一字节占两个字符
    for (int done = 0; done < length;) {
        const int count = (std::min)(chunk, length - done);
        std::string reply;
        if (!transact("m" + hexValue(address + uint32_t(done)) + ","
                              + hexValue(uint32_t(count)),
                      &reply))
            return false;
        if (reply.size() == 3 && reply[0] == 'E') {
            return setError("Cannot read target memory at 0x"
                            + hexValue(address + uint32_t(done), 8));
        }
        std::string bytes;
        if (!decodeHex(reply, &bytes) || int(bytes.size()) != count) {
            return setError("Short read from target memory at 0x"
                            + hexValue(address + uint32_t(done), 8));
        }
        out->insert(out->end(), bytes.begin(), bytes.end());
        done += count;
    }
    return true;
}

bool GdbRemoteProbe::writeMemory(std::uint32_t address,
                                 const std::vector<std::uint8_t> &data)
{
    const int chunk = (std::max)(16, (m_packetSize - 48) / 2);
    for (std::size_t done = 0; done < data.size();) {
        const int count = (std::min)(chunk, int(data.size()) - int(done));
        const std::string bytes(reinterpret_cast<const char *>(data.data() + done),
                                std::size_t(count));
        const std::string request = "M" + hexValue(address + uint32_t(done)) + ","
                + hexValue(uint32_t(count)) + ":" + toHex(bytes);
        if (!expectOk(request)) {
            return setError("Cannot write target memory at 0x"
                            + hexValue(address + uint32_t(done), 8) + ": "
                            + lastError());
        }
        done += std::size_t(count);
    }
    return true;
}

bool GdbRemoteProbe::readRegister(int index, std::uint32_t *value)
{
    std::string reply;
    if (!transact("p" + hexValue(uint32_t(registerNumber(index))), &reply))
        return false;
    std::string bytes;
    if (!decodeHex(reply, &bytes) || bytes.size() != 4) {
        return setError("Cannot read register " + std::to_string(index));
    }
    *value = 0;
    for (int i = 0; i < 4; ++i)
        *value |= uint32_t(uint8_t(bytes[std::size_t(i)])) << (8 * i);
    return true;
}

bool GdbRemoteProbe::writeRegister(int index, std::uint32_t value)
{
    if (!expectOk("P" + hexValue(uint32_t(registerNumber(index))) + "="
                  + littleEndianHex(value))) {
        return setError("Cannot write register " + std::to_string(index) + ": "
                        + lastError());
    }
    return true;
}

} // namespace FlasherCli
