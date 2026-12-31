#include "g2/bridge/socket.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace g2::bridge {
namespace {

#ifdef _WIN32
using Native = SOCKET;
using AddressLength = int;
constexpr Native kInvalidNative = INVALID_SOCKET;
bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
void closeNative(Native s) { closesocket(s); }
void removeFile(const std::string& path) { DeleteFileA(path.c_str()); }
#else
using Native = int;
using AddressLength = socklen_t;
constexpr Native kInvalidNative = -1;
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
void closeNative(Native s) { ::close(s); }
void removeFile(const std::string& path) { ::unlink(path.c_str()); }
#endif

Native native(SocketHandle h) { return static_cast<Native>(h); }
SocketHandle handleOf(Native s) { return s == kInvalidNative ? kNoSocket : static_cast<SocketHandle>(s); }

bool setNonBlocking(Native s)
{
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) != 0)
        return false;
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one); // macOS: no SIGPIPE on a closed peer
#endif
    return true;
#endif
}

void setTcpNoDelay(Native s)
{
    int one = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);
}

bool makeAddress(const std::string& path, sockaddr_un& address)
{
    std::memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof address.sun_path)
        return false;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    return true;
}

Native openStream()
{
    if (!initSockets())
        return kInvalidNative;
    return ::socket(AF_UNIX, SOCK_STREAM, 0);
}

} // namespace

bool parseTcpEndpoint(const std::string& spec, std::string& host, std::uint16_t& port)
{
    if (spec.empty())
        return false;
    std::string h;
    std::string p;
    const auto colon = spec.rfind(':');
    if (colon == std::string::npos) {
        h = "0.0.0.0";
        p = spec;
    } else {
        h = spec.substr(0, colon);
        p = spec.substr(colon + 1);
        if (h.empty())
            h = "0.0.0.0";
    }
    if (p.empty())
        return false;
    char* end = nullptr;
    const unsigned long val = std::strtoul(p.c_str(), &end, 10);
    if (!end || *end != '\0' || val > 65535ul)
        return false;
    host = h;
    port = static_cast<std::uint16_t>(val);
    return true;
}

bool initSockets()
{
#ifdef _WIN32
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

std::string defaultSocketPath()
{
#ifdef _WIN32
    char temp[MAX_PATH + 1] = {};
    const DWORD n = GetTempPathA(MAX_PATH, temp);
    std::string dir = n > 0 && n <= MAX_PATH ? std::string(temp, n) : std::string("C:\\Windows\\Temp\\");
    if (!dir.empty() && dir.back() != '\\')
        dir += '\\';
    return dir + "g2bridge.sock";
#else
    std::string dir;
#ifdef __linux__
    if (const char* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime)
        dir = runtime;
#endif
    if (dir.empty())
        if (const char* tmp = std::getenv("TMPDIR"); tmp && *tmp)
            dir = tmp;
    if (dir.empty())
        dir = "/tmp";
    if (dir.back() != '/')
        dir += '/';
    return dir + "g2bridge-" + std::to_string(static_cast<unsigned long>(getuid())) + ".sock";
#endif
}

Socket& Socket::operator=(Socket&& other) noexcept
{
    if (this != &other) {
        close();
        handle_ = other.handle_;
        path_ = std::move(other.path_);
        localPort_ = other.localPort_;
        isTcp_ = other.isTcp_;
        other.handle_ = kNoSocket;
        other.path_.clear();
        other.localPort_ = 0;
        other.isTcp_ = false;
    }
    return *this;
}

void Socket::close()
{
    if (handle_ != kNoSocket)
        closeNative(native(handle_));
    handle_ = kNoSocket;
    if (!path_.empty())
        removeFile(path_);
    path_.clear();
    localPort_ = 0;
    isTcp_ = false;
}

Socket Socket::listen(const std::string& path, std::string* error)
{
    auto fail = [&](const char* why) {
        if (error)
            *error = why;
        return Socket();
    };
    sockaddr_un address;
    if (!makeAddress(path, address))
        return fail("socket path too long");
    for (int attempt = 0; attempt < 2; ++attempt) {
        const Native s = openStream();
        if (s == kInvalidNative)
            return fail("cannot create a socket");
        if (::bind(s, reinterpret_cast<const sockaddr*>(&address), static_cast<AddressLength>(sizeof address)) == 0) {
            if (::listen(s, 16) != 0 || !setNonBlocking(s)) {
                closeNative(s);
                return fail("cannot listen");
            }
            Socket out(handleOf(s));
            out.path_ = path;
            return out;
        }
        closeNative(s);
        // The file exists (EADDRINUSE; Windows may report other errors for a
        // leftover file): someone listening, or a stale file from a crash.
        if (connect(path).valid())
            return fail("in use");
        removeFile(path);
    }
    return fail("cannot bind the socket");
}

Socket Socket::connect(const std::string& path)
{
    sockaddr_un address;
    if (!makeAddress(path, address))
        return {};
    const Native s = openStream();
    if (s == kInvalidNative)
        return {};
    if (::connect(s, reinterpret_cast<const sockaddr*>(&address), static_cast<AddressLength>(sizeof address)) != 0 || !setNonBlocking(s)) {
        closeNative(s);
        return {};
    }
    return Socket(handleOf(s));
}

Socket Socket::listenTcp(const std::string& host, std::uint16_t port, std::string* error)
{
    auto fail = [&](const char* why) {
        if (error)
            *error = why;
        return Socket();
    };
    if (!initSockets())
        return fail("sockets unavailable");

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    const std::string portStr = std::to_string(port);
    const char* node = (host.empty() || host == "0.0.0.0") ? nullptr : host.c_str();
    addrinfo* res = nullptr;
    if (::getaddrinfo(node, portStr.c_str(), &hints, &res) != 0 || !res)
        return fail("invalid TCP bind address");

    Native s = kInvalidNative;
    for (addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
        s = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s == kInvalidNative)
            continue;
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
        if (::bind(s, rp->ai_addr, static_cast<AddressLength>(rp->ai_addrlen)) == 0)
            break;
        closeNative(s);
        s = kInvalidNative;
    }
    ::freeaddrinfo(res);
    if (s == kInvalidNative)
        return fail("cannot bind TCP port");

    if (::listen(s, 16) != 0 || !setNonBlocking(s)) {
        closeNative(s);
        return fail("cannot listen on TCP port");
    }

    sockaddr_in bound{};
    AddressLength len = static_cast<AddressLength>(sizeof bound);
    std::uint16_t actualPort = port;
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&bound), &len) == 0)
        actualPort = ntohs(bound.sin_port);

    Socket out(handleOf(s));
    out.localPort_ = actualPort;
    out.isTcp_ = true;
    return out;
}

Socket Socket::connectTcp(const std::string& host, std::uint16_t port)
{
    if (host.empty() || port == 0 || !initSockets())
        return {};
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    const std::string portStr = std::to_string(port);
    addrinfo* res = nullptr;
    if (::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res) != 0 || !res)
        return {};

    Native s = kInvalidNative;
    for (addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
        s = ::socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s == kInvalidNative)
            continue;
        if (::connect(s, rp->ai_addr, static_cast<AddressLength>(rp->ai_addrlen)) == 0)
            break;
        closeNative(s);
        s = kInvalidNative;
    }
    ::freeaddrinfo(res);
    if (s == kInvalidNative)
        return {};

    setTcpNoDelay(s);
    if (!setNonBlocking(s)) {
        closeNative(s);
        return {};
    }
    Socket out(handleOf(s));
    out.isTcp_ = true;
    return out;
}

Socket Socket::accept()
{
    if (!valid())
        return {};
    const Native s = ::accept(native(handle_), nullptr, nullptr);
    if (s == kInvalidNative)
        return {};
    if (isTcp_)
        setTcpNoDelay(s);
    if (!setNonBlocking(s)) {
        closeNative(s);
        return {};
    }
    Socket out(handleOf(s));
    out.isTcp_ = isTcp_;
    return out;
}

long Socket::read(std::span<std::uint8_t> buffer)
{
    if (!valid())
        return -1;
#ifdef _WIN32
    const int n = ::recv(native(handle_), reinterpret_cast<char*>(buffer.data()),
                         static_cast<int>(std::min<std::size_t>(buffer.size(), 1 << 30)), 0);
#else
    const auto n = ::recv(native(handle_), buffer.data(), buffer.size(), 0);
#endif
    if (n > 0)
        return static_cast<long>(n);
    if (n < 0 && wouldBlock())
        return 0;
    return -1; // 0: the peer closed
}

long Socket::write(std::span<const std::uint8_t> data)
{
    if (!valid())
        return -1;
    if (data.empty())
        return 0;
#ifdef _WIN32
    const int n = ::send(native(handle_), reinterpret_cast<const char*>(data.data()),
                         static_cast<int>(std::min<std::size_t>(data.size(), 1 << 30)), 0);
#elif defined(MSG_NOSIGNAL)
    const auto n = ::send(native(handle_), data.data(), data.size(), MSG_NOSIGNAL);
#else
    const auto n = ::send(native(handle_), data.data(), data.size(), 0);
#endif
    if (n >= 0)
        return static_cast<long>(n);
    return wouldBlock() ? 0 : -1;
}

void waitReadable(std::span<const SocketHandle> sockets, int timeoutMs)
{
#ifdef _WIN32
    std::vector<WSAPOLLFD> fds;
    for (const auto s : sockets)
        if (s != kNoSocket)
            fds.push_back({native(s), POLLRDNORM, 0});
    if (fds.empty()) {
        if (timeoutMs > 0)
            Sleep(static_cast<DWORD>(timeoutMs));
        return;
    }
    WSAPoll(fds.data(), static_cast<ULONG>(fds.size()), timeoutMs);
#else
    std::vector<pollfd> fds;
    for (const auto s : sockets)
        if (s != kNoSocket)
            fds.push_back({native(s), POLLIN, 0});
    ::poll(fds.data(), static_cast<nfds_t>(fds.size()), timeoutMs);
#endif
}

} // namespace g2::bridge
