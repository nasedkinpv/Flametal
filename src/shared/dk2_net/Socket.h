#pragma once
// One TCP connection between two players, as much as lockstep needs: listen for one peer or connect
// to one, then whole messages each way ([u32 size][u8 kind][bytes]) without ever blocking the frame
// once connected. BSD sockets (macOS, Linux, iOS), Winsock on Windows; no browser (connect fails there).
// NATIVE POLICY: the original's multiplayer is DirectPlay; nothing of its wire is kept.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <memory>
#include <string>
#include <vector>

#if defined(__EMSCRIPTEN__)
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
// windows.h's 16-bit leftovers: `near` and `far` are macros, and the game's code names variables so.
#undef near
#undef far
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace dk2::net {

class Socket {
public:
    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { close(); }

    struct Message { std::uint8_t kind = 0; std::vector<std::uint8_t> bytes; };
    static constexpr std::size_t kMaxMessage = 64u << 20;  // a saved game goes over whole

#if defined(__EMSCRIPTEN__)
    bool listen(std::uint16_t, std::string& error) { error = "no network play in the browser yet"; return false; }
    bool accept() { return false; }
    std::shared_ptr<Socket> acceptPeer() { return nullptr; }
    bool connect(const std::string&, std::uint16_t, std::string& error, int = 5000) { error = "no network play in the browser yet"; return false; }
    bool connected() const { return false; }
    static std::string ownAddress() { return {}; }
    bool send(std::uint8_t, const void*, std::size_t) { return false; }
    bool receive(std::vector<Message>&, std::size_t = ~std::size_t(0)) { return false; }
    void close() {}
    void finish(int = 300) {}
#else
#if defined(_WIN32)
    using Handle = SOCKET;
    static constexpr Handle kNone = INVALID_SOCKET;
    static void shut(Handle h) { closesocket(h); }
    static bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
    static void start() { static const int once = [] { WSADATA d; return WSAStartup(MAKEWORD(2, 2), &d); }(); (void)once; }
    static void unblock(Handle h) { u_long on = 1; ioctlsocket(h, FIONBIO, &on); }
    static bool wait(Handle h, bool write, int ms) { WSAPOLLFD p{h, short(write ? POLLOUT : POLLIN), 0}; return WSAPoll(&p, 1, ms) > 0; }
#else
    using Handle = int;
    static constexpr Handle kNone = -1;
    static void shut(Handle h) { ::close(h); }
    static bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
    static void start() {}
    static void unblock(Handle h) { fcntl(h, F_SETFL, fcntl(h, F_GETFL, 0) | O_NONBLOCK); }
    static bool wait(Handle h, bool write, int ms) { pollfd p{h, short(write ? POLLOUT : POLLIN), 0}; return poll(&p, 1, ms) > 0; }
#endif

    // Waits for one peer on `port` (every address). accept() takes it when it has come.
    bool listen(std::uint16_t port, std::string& error) {
        start();
        close();
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listener_ == kNone) { error = "no socket"; return false; }
        const int on = 1;
        setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_ANY);
        a.sin_port = htons(port);
        if (::bind(listener_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listener_, 1) != 0) {
            error = "port " + std::to_string(port) + " cannot be listened on (in use?)";
            close();
            return false;
        }
        unblock(listener_);
        return true;
    }
    bool accept() {
        if (listener_ == kNone) return false;
        const Handle h = ::accept(listener_, nullptr, nullptr);
        if (h == kNone) return false;
        shut(listener_);
        listener_ = kNone;
        take(h);
        return true;
    }
    // One who has come, as a connection of its own; this one goes on listening (a game under way takes
    // back a player whose link dropped). Null: no one.
    std::shared_ptr<Socket> acceptPeer() {
        if (listener_ == kNone) return nullptr;
        const Handle h = ::accept(listener_, nullptr, nullptr);
        if (h == kNone) return nullptr;
        auto peer = std::make_shared<Socket>();
        peer->take(h);
        return peer;
    }
    // Waits up to `waitMs` (five seconds) for the host.
    bool connect(const std::string& host, std::uint16_t port, std::string& error, int waitMs = 5000) {
        start();
        close();
        addrinfo hints{};
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* found = nullptr;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || found == nullptr) { error = "no such host: " + host; return false; }
        const Handle h = ::socket(found->ai_family, found->ai_socktype, found->ai_protocol);
        bool ok = h != kNone;
        if (ok) {
            unblock(h);
            ok = ::connect(h, found->ai_addr, socklen_t(found->ai_addrlen)) == 0;
            if (!ok && wait(h, true, waitMs)) {  // in progress: writable when it is through, with no error left on it
                int failed = 0;
                socklen_t size = sizeof failed;
                ok = getsockopt(h, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&failed), &size) == 0 && failed == 0;
            }
        }
        freeaddrinfo(found);
        if (!ok) {
            if (h != kNone) shut(h);
            error = "no game answers at " + host + ":" + std::to_string(port);
            return false;
        }
        take(h);
        return true;
    }
    bool connected() const { return peer_ != kNone; }
    // This machine's address on its network, for the other player to type ("" when it has none): the
    // one its packets to the outside would leave from (nothing is sent to find it).
    static std::string ownAddress() {
        start();
        const Handle h = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (h == kNone) return {};
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(9);
        inet_pton(AF_INET, "10.255.255.255", &to.sin_addr);
        std::string out;
        sockaddr_in mine{};
        socklen_t size = sizeof mine;
        char text[64] = {};
        if (::connect(h, reinterpret_cast<sockaddr*>(&to), sizeof to) == 0 && getsockname(h, reinterpret_cast<sockaddr*>(&mine), &size) == 0 &&
            inet_ntop(AF_INET, &mine.sin_addr, text, sizeof text) != nullptr)
            out = text;
        shut(h);
        return out == "0.0.0.0" ? std::string() : out;
    }

    // A whole message; what the system will not take now waits here and goes out with later calls
    // (send or receive). False: the peer is gone.
    bool send(std::uint8_t kind, const void* bytes, std::size_t size) {
        if (peer_ == kNone || size > kMaxMessage) return false;
        const std::uint32_t n = std::uint32_t(size);
        const auto* p = reinterpret_cast<const std::uint8_t*>(&n);
        std::vector<std::uint8_t>& to = lagMs() > 0 ? late_.emplace_back(std::chrono::steady_clock::now(), std::vector<std::uint8_t>()).second : out_;
        to.insert(to.end(), p, p + 4);
        to.push_back(kind);
        to.insert(to.end(), static_cast<const std::uint8_t*>(bytes), static_cast<const std::uint8_t*>(bytes) + size);
        return flush();
    }
    // Every whole message that has arrived, appended - at most `limit` of them, the rest kept for the
    // next call (the first message of a game is read alone: the turns behind it are the lockstep's).
    // False: the peer is gone (or sent nonsense).
    bool receive(std::vector<Message>& messages, std::size_t limit = ~std::size_t(0)) {
        if (peer_ == kNone) return false;
        if (!flush()) return false;
        bool gone = false;
        for (;;) {
            char buffer[16384];
            const auto got = ::recv(peer_, buffer, sizeof buffer, 0);
            if (got > 0) { in_.insert(in_.end(), buffer, buffer + got); continue; }
            if (got == 0 || !wouldBlock()) gone = true;  // what it sent before it went is still read out below
            break;
        }
        std::size_t at = 0;
        for (std::size_t taken = 0; in_.size() - at >= 5 && taken < limit; ++taken) {
            std::uint32_t n;
            std::memcpy(&n, in_.data() + at, 4);
            if (n > kMaxMessage) { close(); return false; }
            if (in_.size() - at - 5 < n) break;
            Message m;
            m.kind = in_[at + 4];
            m.bytes.assign(in_.begin() + std::ptrdiff_t(at + 5), in_.begin() + std::ptrdiff_t(at + 5 + n));
            messages.push_back(std::move(m));
            at += 5 + n;
        }
        in_.erase(in_.begin(), in_.begin() + std::ptrdiff_t(at));
        if (gone && (in_.size() < 5 || limit == 0)) { close(); return false; }  // (whole messages left: the next call's)
        return true;
    }
    // The last words out before closing: what was sent is pushed through, this end says it sends no more,
    // and what the other end still had on its way is read off until it closes too (or `waitMs`). A socket
    // closed with unread data in it is reset, and a reset can take the last message sent with it.
    void finish(int waitMs = 300) {
        if (peer_ == kNone) return;
        for (auto& held : late_) out_.insert(out_.end(), held.second.begin(), held.second.end());  // (nothing is held back at the end)
        late_.clear();
        for (int tries = 0; tries < 50 && !out_.empty() && flush(); ++tries) wait(peer_, true, 10);
        if (peer_ == kNone) return;
#if defined(_WIN32)
        ::shutdown(peer_, SD_SEND);
#else
        ::shutdown(peer_, SHUT_WR);
#endif
        for (int waited = 0; waited < waitMs; waited += 10) {
            char buffer[16384];
            const auto got = ::recv(peer_, buffer, sizeof buffer, 0);
            if (got == 0 || (got < 0 && !wouldBlock())) break;
            if (got < 0) wait(peer_, false, 10);
        }
        close();
    }
    void close() {
        if (peer_ != kNone) shut(peer_);
        if (listener_ != kNone) shut(listener_);
        peer_ = listener_ = kNone;
        in_.clear();
        out_.clear();
    }

private:
    void take(Handle h) {
        peer_ = h;
        unblock(h);
        const int on = 1;  // a turn is a few bytes and must not wait for more
        setsockopt(h, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
#if defined(SO_NOSIGPIPE)
        setsockopt(h, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
    }
    // DK2_NET_LAG_MS=N holds every message N milliseconds before it goes out: a slow line on one machine,
    // to see how the game keeps its pace over one (checks).
    static int lagMs() {
        static const int ms = [] { const char* v = std::getenv("DK2_NET_LAG_MS"); return v != nullptr ? std::atoi(v) : 0; }();
        return ms;
    }
    bool flush() {
        while (!late_.empty() && std::chrono::steady_clock::now() - late_.front().first >= std::chrono::milliseconds(lagMs())) {
            out_.insert(out_.end(), late_.front().second.begin(), late_.front().second.end());
            late_.erase(late_.begin());
        }
        while (!out_.empty()) {
#if defined(MSG_NOSIGNAL)
            const int flags = MSG_NOSIGNAL;
#else
            const int flags = 0;
#endif
            const auto sent = ::send(peer_, reinterpret_cast<const char*>(out_.data()), int(std::min<std::size_t>(out_.size(), 1u << 20)), flags);
            if (sent > 0) { out_.erase(out_.begin(), out_.begin() + sent); continue; }
            if (wouldBlock()) return true;
            close();
            return false;
        }
        return true;
    }
    Handle peer_ = kNone, listener_ = kNone;
    std::vector<std::uint8_t> in_, out_;
    std::vector<std::pair<std::chrono::steady_clock::time_point, std::vector<std::uint8_t>>> late_;  // DK2_NET_LAG_MS: held back
#endif
};

}  // namespace dk2::net
