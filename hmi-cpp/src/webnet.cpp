// The socket helpers of net.hpp in a web browser (Emscripten build, docs/hmi.rst "HMI in the browser").
//
// A browser has no TCP or UDP sockets: each TCP connection is a WebSocket to the Pi's web service
// (hmi-cpp/web/ksphmi_web.py, path /ws/tcp/<port>) which connects to the game PC on that port and passes the bytes
// through (filtering kRPC calls); UDP to a port is one WebSocket per port (/ws/udp/<port>), one message per
// datagram. The service picks the game PC itself: the address the HMI asks for is ignored.
//
// Threads: the HMI (main(), PROXY_TO_PTHREAD) and its telemetry threads block here on a condition variable; the
// WebSockets live on the browser's main thread (web/ksphmi_pre.js, Module.ksphmiNet), which reports every event
// through ksphmi_net_event(). Socket numbers are our own (from 1000); they are never file descriptors.
#if defined(__EMSCRIPTEN__)

#include <emscripten.h>
#include <emscripten/threading.h>

#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include "net.hpp"

namespace ksphmi::net {

namespace {

enum class State { Fresh, Connecting, Open, Closed };

/// One WebSocket to the service. A UDP channel outlives its sockets (the scene context opens a socket a second).
struct Channel {
    int id = 0;
    bool udp = false;
    int port = 0;
    State state = State::Connecting;
    bool opened = false;
    int owner = 0;  // the socket that receives its messages
};

struct Sock {
    int type = SOCK_STREAM;
    int channel = 0;
    sockaddr_in peer{};
    State state = State::Fresh;
    int error = 0;  // why the connection failed or ended (errno)
    bool nonblocking = false;
    double timeout = 0;  // SO_RCVTIMEO in seconds, 0 = none
    std::string stream;               // TCP bytes not read yet
    std::deque<std::string> datagrams;  // UDP datagrams not read yet
};

std::mutex mutex;
std::condition_variable changed;
std::map<int, Sock> socks;
std::map<int, Channel> channels;
std::map<int, int> udp_channel;  // port -> channel id
int next_id = 1000;
thread_local int error_ = 0;

int fail(int e) {
    error_ = e;
    return -1;
}

// Main-thread calls (web/ksphmi_pre.js); queued in order, never waited for.
void js_open(int id, bool udp, int port) {
    MAIN_THREAD_ASYNC_EM_ASM({ Module.ksphmiNet.open($0, $1, $2); }, id, udp ? 1 : 0, port);
}
void js_send(int id, const char* data, size_t size) {
    char* copy = static_cast<char*>(std::malloc(size ? size : 1));  // freed by ksphmiNet.send
    if (size) std::memcpy(copy, data, size);
    MAIN_THREAD_ASYNC_EM_ASM({ Module.ksphmiNet.send($0, $1, $2); }, id, copy, static_cast<int>(size));
}
void js_close(int id) {
    MAIN_THREAD_ASYNC_EM_ASM({ Module.ksphmiNet.close($0); }, id);
}

Sock* find(socket_t fd) {
    auto it = socks.find(fd);
    return it == socks.end() ? nullptr : &it->second;
}

/// Opens (or reuses, for UDP) the channel of a socket to `port`. Caller holds the mutex.
void attach(int fd, Sock& s, int port) {
    const bool udp = s.type == SOCK_DGRAM;
    if (udp) {
        auto it = udp_channel.find(port);
        if (it != udp_channel.end()) {
            Channel& c = channels[it->second];
            if (c.state != State::Closed) {
                c.owner = fd;
                s.channel = c.id;
                s.state = c.state == State::Open ? State::Open : State::Connecting;
                return;
            }
            channels.erase(it->second);
            udp_channel.erase(it);
        }
    }
    Channel c;
    c.id = next_id++;
    c.udp = udp, c.port = port, c.owner = fd;
    channels[c.id] = c;
    if (udp) udp_channel[port] = c.id;
    s.channel = c.id;
    s.state = State::Connecting;
    js_open(c.id, udp, port);
}

/// Waits until `ready` holds or the time runs out (timeout_ms < 0: no limit). Caller holds `lock`.
template <class Ready>
bool wait_until(std::unique_lock<std::mutex>& lock, int timeout_ms, Ready ready) {
    if (timeout_ms < 0) {
        changed.wait(lock, ready);
        return true;
    }
    return changed.wait_for(lock, std::chrono::milliseconds(timeout_ms), ready);
}

bool readable(const Sock& s) {
    return !s.stream.empty() || !s.datagrams.empty() || s.state == State::Closed;
}

/// Blocking reads wait for data up to SO_RCVTIMEO; non-blocking ones fail with EAGAIN.
bool wait_readable(std::unique_lock<std::mutex>& lock, socket_t fd) {
    Sock* s = find(fd);
    if (!s) return false;
    if (readable(*s) || s->nonblocking) return readable(*s);
    const int ms = s->timeout > 0 ? static_cast<int>(s->timeout * 1000) : -1;
    return wait_until(lock, ms, [&] {
        Sock* t = find(fd);
        return !t || readable(*t);
    });
}

}  // namespace

socket_t open_socket(int type) {
    if (type != SOCK_STREAM && type != SOCK_DGRAM) return fail(EPROTONOSUPPORT), NO_SOCKET;
    std::lock_guard<std::mutex> lock(mutex);
    const int id = next_id++;
    socks[id].type = type;
    return id;
}

void close_socket(socket_t fd) {
    std::lock_guard<std::mutex> lock(mutex);
    Sock* s = find(fd);
    if (!s) return;
    if (s->type == SOCK_STREAM && s->channel) {
        channels.erase(s->channel);
        js_close(s->channel);
    } else if (s->channel) {
        auto it = channels.find(s->channel);
        if (it != channels.end() && it->second.owner == fd) it->second.owner = 0;
    }
    socks.erase(fd);
    changed.notify_all();
}

int last_error() { return error_; }
std::string error_text(int e) { return e == ECONNREFUSED ? "connection refused (web service or game)" : std::strerror(e); }
bool interrupted(int e) { return e == EINTR; }
bool would_block(int e) { return e == EAGAIN || e == EWOULDBLOCK; }
bool connect_pending(int e) { return e == EINPROGRESS; }

int wait(socket_t fd, bool for_write, int timeout_ms) {
    std::unique_lock<std::mutex> lock(mutex);
    if (!find(fd)) return fail(EBADF);
    auto ready = [&] {
        Sock* s = find(fd);
        if (!s) return true;
        return for_write ? s->state != State::Connecting || s->type == SOCK_DGRAM : readable(*s);
    };
    if (!wait_until(lock, timeout_ms, ready)) return 0;
    return find(fd) ? 1 : fail(EBADF);
}

void set_nonblocking(socket_t fd, bool on) {
    std::lock_guard<std::mutex> lock(mutex);
    if (Sock* s = find(fd)) s->nonblocking = on;
}

void set_timeout(socket_t fd, double seconds) {
    std::lock_guard<std::mutex> lock(mutex);
    if (Sock* s = find(fd)) s->timeout = seconds > 0 ? seconds : 0.001;
}

long send_some(socket_t fd, const char* data, size_t size) {
    std::lock_guard<std::mutex> lock(mutex);
    Sock* s = find(fd);
    if (!s) return fail(EBADF);
    if (s->state == State::Closed) return fail(s->error ? s->error : EPIPE);
    if (!s->channel) return fail(s->type == SOCK_DGRAM ? EDESTADDRREQ : ENOTCONN);
    if (s->type == SOCK_STREAM && s->state == State::Connecting) return fail(EAGAIN);
    js_send(s->channel, data, size);  // the page queues UDP datagrams until the WebSocket opens
    return static_cast<long>(size);
}

long recv_some(socket_t fd, char* data, size_t size) { return recv_from(fd, data, size, nullptr); }

long recv_from(socket_t fd, char* data, size_t size, sockaddr_in* from) {
    std::unique_lock<std::mutex> lock(mutex);
    if (!wait_readable(lock, fd)) return find(fd) ? fail(EAGAIN) : fail(EBADF);
    Sock& s = *find(fd);
    if (from) *from = s.peer;
    if (s.type == SOCK_DGRAM) {
        if (s.datagrams.empty()) return s.error ? fail(s.error) : fail(EAGAIN);
        std::string d = std::move(s.datagrams.front());
        s.datagrams.pop_front();
        const size_t n = std::min(size, d.size());
        std::memcpy(data, d.data(), n);
        return static_cast<long>(n);
    }
    if (s.stream.empty()) return s.error ? fail(s.error) : 0;  // closed: end of stream
    const size_t n = std::min(size, s.stream.size());
    std::memcpy(data, s.stream.data(), n);
    s.stream.erase(0, n);
    return static_cast<long>(n);
}

long send_to(socket_t fd, const char* data, size_t size, const sockaddr_in& to) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        Sock* s = find(fd);
        if (!s) return fail(EBADF);
        if (s->type != SOCK_DGRAM) return fail(EOPNOTSUPP);
        if (!s->channel) {
            s->peer = to;
            attach(fd, *s, ntohs(to.sin_port));
        }
    }
    return send_some(fd, data, size);
}

int connect_to(socket_t fd, const sockaddr_in& to) {
    std::unique_lock<std::mutex> lock(mutex);
    Sock* s = find(fd);
    if (!s) return fail(EBADF);
    if (s->channel) return fail(EISCONN);
    s->peer = to;
    attach(fd, *s, ntohs(to.sin_port));
    if (s->type == SOCK_DGRAM) return 0;
    if (s->nonblocking) return fail(EINPROGRESS);
    wait_until(lock, 20000, [&] {
        Sock* t = find(fd);
        return !t || t->state != State::Connecting;
    });
    s = find(fd);
    if (!s) return fail(EBADF);
    if (s->state == State::Connecting) return fail(ETIMEDOUT);
    return s->state == State::Open ? 0 : fail(s->error ? s->error : ECONNREFUSED);
}

int pending_error(socket_t fd) {
    std::lock_guard<std::mutex> lock(mutex);
    Sock* s = find(fd);
    if (!s) return EBADF;
    if (s->state == State::Closed) return s->error ? s->error : ECONNREFUSED;
    return 0;
}

void shutdown_both(socket_t fd) {
    std::lock_guard<std::mutex> lock(mutex);
    Sock* s = find(fd);
    if (!s) return;
    s->state = State::Closed;
    if (s->type == SOCK_STREAM && s->channel) {
        channels.erase(s->channel);
        js_close(s->channel);
        s->channel = 0;
    }
    changed.notify_all();
}

void set_no_delay(socket_t) {}

void set_keepalive(socket_t) {}  // the browser owns the connection
void set_broadcast(socket_t) {}
bool local_address(socket_t, sockaddr_in&) { return false; }

}  // namespace ksphmi::net

using ksphmi::net::State;

/// Called by web/ksphmi_pre.js on the browser's main thread: kind 1 = open, 2 = message (`data` malloc'd, freed
/// here), 3 = closed (`size` 1 when it had opened, 0 when it never did: refused).
extern "C" EMSCRIPTEN_KEEPALIVE void ksphmi_net_event(int id, int kind, char* data, int size) {
    using namespace ksphmi::net;
    std::lock_guard<std::mutex> lock(mutex);
    auto it = channels.find(id);
    if (it == channels.end()) {
        std::free(data);
        return;
    }
    Channel& c = it->second;
    Sock* owner = c.owner ? find(c.owner) : nullptr;
    if (owner && owner->channel != id) owner = nullptr;
    if (kind == 1) {
        c.state = State::Open, c.opened = true;
        if (owner && owner->state == State::Connecting) owner->state = State::Open;
    } else if (kind == 2) {
        if (owner && data) {
            if (owner->type == SOCK_DGRAM) owner->datagrams.emplace_back(data, static_cast<size_t>(size));
            else owner->stream.append(data, static_cast<size_t>(size));
        }
    } else if (kind == 3) {
        c.state = State::Closed;
        if (owner) {
            owner->state = State::Closed;
            if (!c.opened) owner->error = ECONNREFUSED;
            else if (owner->type == SOCK_DGRAM) owner->error = ECONNRESET;
        }
        if (c.udp) {
            ksphmi::net::udp_channel.erase(c.port);
            channels.erase(it);
        }
    }
    std::free(data);
    changed.notify_all();
}

#endif
