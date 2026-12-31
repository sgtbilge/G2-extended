// Local and TCP stream sockets between g2bridge and its editors: AF_UNIX on
// macOS, Linux and Windows 10+ (afunix.h) for local editors, and optional TCP
// (AF_INET) for remote/tablet companions (iPadOS / Android) over LAN/Wi-Fi.
#pragma once

#include <cstdint>
#include <span>
#include <string>

namespace g2::bridge {

// Default TCP port for networked g2bridge (--listen).
inline constexpr std::uint16_t kDefaultTcpPort = 17620;

// Parses "[host:]port" (e.g. "17620", ":17620", "0.0.0.0:17620", "127.0.0.1:17620").
// Empty host defaults to "0.0.0.0". Returns false on invalid syntax/port.
bool parseTcpEndpoint(const std::string& spec, std::string& host, std::uint16_t& port);

// The platform's socket handle (SOCKET on Windows, int elsewhere).
using SocketHandle = std::intptr_t;
inline constexpr SocketHandle kNoSocket = -1;

// Starts Winsock (once; elsewhere nothing). Returns false if sockets are unavailable.
bool initSockets();

// Where the bridge listens unless told otherwise: "$TMPDIR/g2bridge-<uid>.sock"
// (XDG_RUNTIME_DIR first on Linux), "%TEMP%\g2bridge.sock" on Windows.
std::string defaultSocketPath();

class Socket {
public:
    Socket() = default;
    explicit Socket(SocketHandle handle) : handle_(handle) {}
    ~Socket() { close(); }
    Socket(Socket&& other) noexcept
        : handle_(other.handle_), path_(std::move(other.path_)), localPort_(other.localPort_), isTcp_(other.isTcp_)
    {
        other.handle_ = kNoSocket;
        other.path_.clear();
        other.localPort_ = 0;
        other.isTcp_ = false;
    }
    Socket& operator=(Socket&& other) noexcept;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    // A listening Unix socket at `path`. A stale socket file (no one listening) is
    // replaced; if another process listens there, fails with "in use".
    static Socket listen(const std::string& path, std::string* error = nullptr);
    // Connects to a listening Unix socket. Invalid if no one listens there.
    static Socket connect(const std::string& path);

    // A listening TCP socket on `host:port` (empty host = 0.0.0.0; port 0 = OS-assigned).
    static Socket listenTcp(const std::string& host, std::uint16_t port, std::string* error = nullptr);
    // Connects to a listening TCP socket at `host:port`. Invalid on failure.
    static Socket connectTcp(const std::string& host, std::uint16_t port);

    // A pending connection of a listening socket, or an invalid socket.
    Socket accept();

    // Bytes read (> 0), 0 when nothing is available now, -1 when the other
    // side closed or on error.
    long read(std::span<std::uint8_t> buffer);
    // Bytes written (0 when the socket's buffer is full now), -1 on error.
    long write(std::span<const std::uint8_t> data);

    bool valid() const { return handle_ != kNoSocket; }
    SocketHandle handle() const { return handle_; }
    std::uint16_t localPort() const { return localPort_; }
    // Closes it; a listening socket also removes its file.
    void close();

private:
    SocketHandle handle_ = kNoSocket;
    std::string path_; // listening Unix sockets: the file to remove
    std::uint16_t localPort_ = 0;
    bool isTcp_ = false;
};

// Waits until one of the sockets has something to read (data, a connection,
// or a hang-up), at most `timeoutMs` (0: just checks).
void waitReadable(std::span<const SocketHandle> sockets, int timeoutMs);

} // namespace g2::bridge
