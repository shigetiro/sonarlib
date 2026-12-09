// SPDX-License-Identifier: GPL-3.0-or-later
// The network (net.h): its sockets and lookups, under one lock, and its two threads.
//
// net's thread polls every watched socket and a waker, which a call that changes what it watches signals, and makes
// every call back, the lookups' among them, outside the lock and one at a time. The resolver thread answers lookups
// one at a time, from sonar.net.hosts or the host's resolver, and hands each done lookup to net's thread for its call
// back. Every host call made under the lock is non-blocking but the resolver's, which holds no lock.
#include "net/host_socket.hpp"
#include "net/hosts.hpp"
#include "net/net.hpp"
#include "os/host_thread.hpp"

#include <sonar/alloc.h>
#include <sonar/base/handle_pool.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>
#include <sonar/log.h>
#include <sonar/net.h>
#include <sonar/os.h>
#include <sonar/settings.h>

#include <atomic>
#include <condition_variable>
#include <cstring>
#include <mutex>

namespace sonar::net {
namespace {

constexpr const char* hosts_key = "sonar.net.hosts";
constexpr uint32_t default_sockets = 256, most_sockets = 4096;
constexpr uint32_t default_lookups = 32, most_lookups = 1024;
constexpr uint32_t default_backlog = 16;
constexpr size_t max_name = 253;
#if defined(SL_PLATFORM_CONSOLE)
constexpr size_t datagram_max = 4096; // compact peek scratch on low-RAM consoles
#else
constexpr size_t datagram_max = 65536; // the scratch a datagram's size is peeked into
#endif

enum class Role : uint8_t { connection, listener, datagram };

struct Socket {
    HostSocket fd = no_socket;
    Role role = Role::connection;
    sl_net_family family = SL_NET_ANY;
    sl_net_state state = SL_NET_STATE_NONE;
    sl_net_error error = SL_NET_ERROR_NONE;
    uint32_t flags = 0;
    bool finishing = false; // sl_net_tcp_finish called: the host's finish is made once connected
    sl_net_addr remote{};
    uint32_t watch_events = 0;
    sl_net_ready_fn watch_fn = nullptr;
    void* watch_user = nullptr;
    uint32_t watch_serial = 0;
};

struct Lookup {
    char name[max_name + 1] = {};
    sl_net_family family = SL_NET_ANY;
    sl_net_lookup_fn fn = nullptr;
    void* user = nullptr;
    bool done = false;
    sl_result result = SL_ERROR_BUSY;
    uint32_t count = 0;
    sl_net_addr addrs[SL_NET_LOOKUP_MAX] = {};
};

// What net's thread watches: a socket's id and its watch's serial, at the same index as its HostPollFd.
struct Watched {
    uint32_t id;
    uint32_t serial;
};

struct Call {
    sl_net_ready_fn ready;
    sl_net_lookup_fn lookup;
    void* user;
    uint32_t id;
    uint32_t events;
};

struct State {
    std::mutex lifetime; // serializes init and shutdown
    std::mutex lock;     // everything below
    bool running = false;
    bool stopping = false;
    std::atomic<bool> live{false}; // SL_NET_INIT_LIVE: sockets and lookups in deterministic mode too
    HandlePool<Socket>* sockets = nullptr;
    HandlePool<Lookup>* lookups = nullptr;
    Vector<uint32_t> queued;   // lookups for the resolver, oldest first
    Vector<uint32_t> finished; // lookups done whose call back net's thread makes
    uint32_t watch_serial = 0;
    uint8_t* scratch = nullptr;
    Waker waker;
    std::condition_variable poller_wake;
    std::condition_variable resolver_wake;
    os::HostThread poller;
    os::HostThread resolver;
    // net's thread's own, kept here to be allocated once.
    Vector<HostPollFd> fds;
    Vector<Watched> watched;
    Vector<Call> calls;
};

State& state() {
    static State s;
    return s;
}

thread_local bool in_call_back = false;

void wake_poller(State& st) {
    waker_signal(st.waker);
    st.poller_wake.notify_one();
}

bool deterministic() { return sl_os_is_deterministic() != 0 && !state().live.load(std::memory_order_relaxed); }

bool is_any(const sl_net_addr& addr) {
    for (uint8_t byte : addr.bytes)
        if (byte)
            return false;
    return true;
}

bool family_ok(sl_net_family family) { return family == SL_NET_IPV4 || family == SL_NET_IPV6; }

void erase_id(Vector<uint32_t>& ids, uint32_t id) {
    for (size_t i = 0; i < ids.size(); ++i)
        if (ids[i] == id) {
            ids.erase(i);
            return;
        }
}

// Brings a socket's state up to date with the host's, without taking any of its data.
void refresh(Socket& s) {
    if (s.role != Role::connection)
        return;
    if (s.state == SL_NET_STATE_CONNECTING) {
        if (!host_ready_now(s.fd, SL_NET_WRITABLE))
            return;
        const sl_net_error error = host_take_error(s.fd);
        if (error != SL_NET_ERROR_NONE) {
            s.state = SL_NET_STATE_FAILED;
            s.error = error;
            return;
        }
        s.state = SL_NET_STATE_CONNECTED;
        if (s.finishing)
            host_finish(s.fd);
    }
    if (s.state != SL_NET_STATE_CONNECTED && s.state != SL_NET_STATE_FINISHED)
        return;
    if (!host_ready_now(s.fd, SL_NET_READABLE) || host_readable(s.fd) > 0)
        return;
    sl_net_error error;
    switch (host_peek(s.fd, error)) {
    case Io::ended: s.state = SL_NET_STATE_FINISHED; break;
    case Io::failed:
        s.state = SL_NET_STATE_FAILED;
        s.error = error;
        break;
    default: break;
    }
}

void fail(Socket& s, sl_net_error error) {
    s.state = SL_NET_STATE_FAILED;
    s.error = error == SL_NET_ERROR_NONE ? SL_NET_ERROR_OTHER : error;
}

// Adds an open host socket to the table, closing it when the table cannot take it. Under the lock.
sl_result add_socket(State& st, const Socket& socket, sl_net_socket* out) {
    const uint32_t id = st.sockets->create(socket);
    if (!id) {
        host_close(socket.fd, true);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    *out = to_handle<sl_net_socket>(id);
    return SL_OK;
}

bool full(const State& st) { return st.sockets->size() >= st.sockets->max_slots(); }

// The resolver's answer for one name, made without the lock.
void resolve(const char* name, sl_net_family family, Lookup& answer) {
    answer.count = 0;
    // sonar.net.hosts first: a name it lists is answered from it alone.
    if (const sl_setting hosts = sl_settings_find(hosts_key); hosts.id) {
        size_t length = 0;
        (void)sl_settings_get_string(hosts, nullptr, 0, &length);
        Vector<char> text;
        if (length && text.resize(length + 1) &&
            sl_settings_get_string(hosts, text.data(), text.size(), &length) == SL_OK &&
            hosts_find(text.data(), name, family, answer.addrs, SL_NET_LOOKUP_MAX, answer.count)) {
            answer.result = answer.count ? SL_OK : SL_ERROR_NOT_FOUND;
            return;
        }
    }
    sl_net_addr numeric;
    if (sl_net_addr_parse(name, 0, &numeric) == SL_OK) {
        if (family != SL_NET_ANY && numeric.family != family) {
            answer.result = SL_ERROR_NOT_FOUND;
            return;
        }
        answer.addrs[0] = numeric;
        answer.count = 1;
        answer.result = SL_OK;
        return;
    }
    answer.result = host_resolve(name, family, answer.addrs, SL_NET_LOOKUP_MAX, answer.count);
}

void resolver_main(void*) {
    os::host_thread_set_name("sl-net-resolve");
    State& st = state();
    for (;;) {
        uint32_t id;
        Lookup answer;
        {
            std::unique_lock guard(st.lock);
            st.resolver_wake.wait(guard, [&] { return st.stopping || !st.queued.empty(); });
            if (st.stopping)
                return;
            id = st.queued[0];
            st.queued.erase(0);
            const Lookup* lookup = st.lookups->get(id);
            if (!lookup)
                continue;
            std::memcpy(answer.name, lookup->name, sizeof answer.name);
            answer.family = lookup->family;
        }
        resolve(answer.name, answer.family, answer);
        std::lock_guard guard(st.lock);
        if (st.stopping)
            return;
        Lookup* lookup = st.lookups->get(id);
        if (!lookup)
            continue;
        lookup->result = answer.result;
        lookup->count = answer.count;
        std::memcpy(lookup->addrs, answer.addrs, sizeof answer.addrs);
        lookup->done = true;
        if (lookup->fn && st.finished.push_back(id))
            wake_poller(st);
    }
}

void poller_main(void*) {
    os::host_thread_set_name("sl-net");
    State& st = state();
    for (;;) {
        bool has_watches = false;
        {
            std::unique_lock guard(st.lock);
            for (;;) {
                if (st.stopping)
                    return;
                st.fds.clear();
                st.watched.clear();
                HostPollFd waker{};
                waker.fd = st.waker.read_end;
                waker.events = poll_want(SL_NET_READABLE);
                (void)st.fds.push_back(waker);
                (void)st.watched.push_back(Watched{0, 0});
                st.sockets->for_each([&](uint32_t id, Socket& s) {
                    if (!s.watch_events)
                        return;
                    HostPollFd fd{};
                    fd.fd = s.fd;
                    fd.events = poll_want(s.watch_events);
                    (void)st.fds.push_back(fd);
                    (void)st.watched.push_back(Watched{id, s.watch_serial});
                });
                has_watches = st.fds.size() > 1;
                if (has_watches || !st.finished.empty())
                    break;
                // Sleep at 0% CPU when no sockets are watched and no lookup callbacks are pending (also avoids
                // busy-spinning on embedded kernels like KallistiOS where poll() returns POLLNVAL on pipe fds).
                st.poller_wake.wait(guard);
            }
        }
        if (has_watches) {
#if defined(SL_PLATFORM_DREAMCAST)
            if (!host_poll(st.fds.data() + 1, st.fds.size() - 1, 16)) {
                SL_ERROR("net", "the host's poll failed; net's thread stops watching");
                return;
            }
#else
            if (!host_poll(st.fds.data(), st.fds.size(), -1)) {
                SL_ERROR("net", "the host's poll failed; net's thread stops watching");
                return;
            }
            if (st.fds[0].revents)
                waker_drain(st.waker);
#endif
        }
        {
            std::lock_guard guard(st.lock);
            if (st.stopping)
                return;
            st.calls.clear();
            for (size_t i = 1; i < st.fds.size(); ++i) {
                const uint32_t got = poll_got(st.fds[i].revents);
                if (!got)
                    continue;
                Socket* s = st.sockets->get(st.watched[i].id);
                if (!s || s->watch_serial != st.watched[i].serial || !(got & s->watch_events))
                    continue;
                (void)st.calls.push_back(
                    Call{s->watch_fn, nullptr, s->watch_user, st.watched[i].id, got & s->watch_events});
                s->watch_events = 0;
                s->watch_fn = nullptr;
                s->watch_user = nullptr;
            }
            for (uint32_t id : st.finished)
                if (const Lookup* lookup = st.lookups->get(id); lookup && lookup->fn)
                    (void)st.calls.push_back(Call{nullptr, lookup->fn, lookup->user, id, 0});
            st.finished.clear();
        }
        in_call_back = true;
        for (const Call& call : st.calls) {
            if (call.ready)
                call.ready(call.user, to_handle<sl_net_socket>(call.id), call.events);
            else
                call.lookup(call.user, to_handle<sl_net_lookup>(call.id));
        }
        in_call_back = false;
    }
}

// Frees what init made. Under the lifetime lock, with both threads stopped.
void release(State& st) {
    if (st.sockets) {
        st.sockets->for_each([](uint32_t, Socket& s) { host_close(s.fd, true); });
        mem_delete(st.sockets);
        st.sockets = nullptr;
    }
    if (st.lookups) {
        mem_delete(st.lookups);
        st.lookups = nullptr;
    }
    st.queued.reset();
    st.finished.reset();
    st.fds.reset();
    st.watched.reset();
    st.calls.reset();
    st.live.store(false, std::memory_order_relaxed);
    if (st.scratch) {
        sl_mem_free(st.scratch, datagram_max, 16);
        st.scratch = nullptr;
    }
    waker_close(st.waker);
}

void hosts_bad_pair(void*, const char* pair, size_t length) {
    SL_WARN("net", "sonar.net.hosts: '%.*s' is not name=address, a numeric address, and is skipped",
            static_cast<int>(length), pair);
}

void hosts_watch(void*, sl_setting setting) {
    const sl_setting hosts = sl_settings_find(hosts_key);
    if (!hosts.id || hosts.id != setting.id)
        return;
    size_t length = 0;
    (void)sl_settings_get_string(hosts, nullptr, 0, &length);
    Vector<char> text;
    if (length && text.resize(length + 1) && sl_settings_get_string(hosts, text.data(), text.size(), &length) == SL_OK)
        hosts_check(text.data(), hosts_bad_pair, nullptr);
}

// The socket for a call that needs a running network: under the lock.
#define SL_NET_SOCKET(st, handle, name)                                                                                \
    if (!(st).running)                                                                                                 \
        return SL_ERROR_NOT_INITIALIZED;                                                                               \
    Socket* name = (st).sockets->get(handle);                                                                          \
    if (!name)                                                                                                         \
    return SL_ERROR_INVALID_ARGUMENT

} // namespace

void net_shutdown() {
    State& st = state();
    if (in_call_back) {
        SL_ERROR("net", "sl_net_shutdown was called from a call back on net's thread, which it would wait for");
        return;
    }
    std::lock_guard life(st.lifetime);
    {
        std::lock_guard guard(st.lock);
        if (!st.running)
            return;
        st.running = false;
        st.stopping = true;
        wake_poller(st);
    }
    st.poller_wake.notify_all();
    st.resolver_wake.notify_all();
    os::host_thread_join(st.poller);
    os::host_thread_join(st.resolver);
    std::lock_guard guard(st.lock);
    release(st);
    st.stopping = false;
    host_stop();
    SL_INFO("net", "the network stopped");
}

} // namespace sonar::net

using namespace sonar;
using namespace sonar::net;

extern "C" {

sl_result sl_net_init(const sl_net_desc* desc) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    sl_net_desc defaults{};
    sl_net_desc scratch;
    const sl_net_desc* d = desc ? SL_SIZED_READ(sl_net_desc, desc, &scratch) : &defaults;
    if (!d)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t max_sockets = d->max_sockets ? d->max_sockets : default_sockets;
    const uint32_t max_lookups = d->max_lookups ? d->max_lookups : default_lookups;
    if (max_sockets > most_sockets || max_lookups > most_lookups || (d->flags & ~SL_NET_INIT_LIVE) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    State& st = state();
    std::lock_guard life(st.lifetime);
    {
        std::lock_guard guard(st.lock);
        if (st.running)
            return SL_ERROR_ALREADY_INITIALIZED;
    }
    if (sl_os_is_deterministic() != 0 && (d->flags & SL_NET_INIT_LIVE) == 0)
        return SL_ERROR_UNSUPPORTED;
    st.live.store((d->flags & SL_NET_INIT_LIVE) != 0, std::memory_order_relaxed);
    if (!host_start())
        return SL_ERROR_UNSUPPORTED;
    if (!waker_open(st.waker)) {
        host_stop();
        return SL_ERROR_UNSUPPORTED;
    }
    st.sockets = mem_new<HandlePool<Socket>>(max_sockets);
    st.lookups = mem_new<HandlePool<Lookup>>(max_lookups);
    st.scratch = static_cast<uint8_t*>(sl_mem_alloc(datagram_max, 16));
    if (!st.sockets || !st.lookups || !st.scratch || !st.queued.reserve(max_lookups) ||
        !st.finished.reserve(max_lookups) || !st.fds.reserve(size_t{max_sockets} + 1) ||
        !st.watched.reserve(size_t{max_sockets} + 1) || !st.calls.reserve(size_t{max_sockets} + max_lookups)) {
        release(st);
        host_stop();
        return SL_ERROR_OUT_OF_MEMORY;
    }
    st.stopping = false;
    st.running = true;
#if defined(SL_PLATFORM_DREAMCAST)
    constexpr size_t net_stack = 16 * 1024;
#else
    constexpr size_t net_stack = 0;
#endif
    const bool poller = os::host_thread_start(st.poller, poller_main, nullptr, net_stack);
    const bool resolver = poller && os::host_thread_start(st.resolver, resolver_main, nullptr, net_stack);
    if (!resolver) {
        {
            std::lock_guard guard(st.lock);
            st.running = false;
            st.stopping = true;
            wake_poller(st);
        }
        if (poller)
            os::host_thread_join(st.poller);
        release(st);
        st.stopping = false;
        host_stop();
        return SL_ERROR_OUT_OF_MEMORY;
    }
    SL_INFO("net", "the network started: %u sockets, %u lookups", max_sockets, max_lookups);
    return SL_OK;
}

void sl_net_shutdown(void) { net_shutdown(); }

int sl_net_is_initialized(void) {
    State& st = state();
    std::lock_guard guard(st.lock);
    return st.running ? 1 : 0;
}

sl_result sl_net_settings_bind(void) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (!sl_settings_find(hosts_key).id) {
        sl_setting_desc desc{};
        desc.key = hosts_key;
        desc.type = SL_SETTING_STRING;
        desc.apply = SL_SETTING_APPLY_NOW;
        desc.label = "Server names";
        desc.help = "Addresses for names the game looks up, ahead of the host's: name=address pairs, blank-separated.";
        desc.default_string = "";
        sl_setting setting;
        if (const sl_result result = sl_settings_register(&desc, &setting); result != SL_OK)
            return result;
    }
    (void)sl_settings_remove_watch(hosts_watch, nullptr);
    if (const sl_result result = sl_settings_add_watch(hosts_watch, nullptr); result != SL_OK)
        return result;
    hosts_watch(nullptr, sl_settings_find(hosts_key));
    return SL_OK;
}

sl_result sl_net_tcp_connect(const sl_net_tcp_desc* desc, sl_net_socket* out) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !desc)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_net_socket{};
    sl_net_tcp_desc scratch;
    const sl_net_tcp_desc* d = SL_SIZED_READ(sl_net_tcp_desc, desc, &scratch);
    if (!d || !family_ok(d->remote.family) || d->remote.port == 0 || is_any(d->remote) ||
        (d->local && d->local->family != d->remote.family) || (d->flags & ~SL_NET_TCP_NO_DELAY))
        return SL_ERROR_INVALID_ARGUMENT;
    if (deterministic())
        return SL_ERROR_UNSUPPORTED;
    if (full(st))
        return SL_ERROR_BUSY;
    Socket socket;
    socket.role = Role::connection;
    socket.family = d->remote.family;
    socket.flags = d->flags;
    socket.remote = d->remote;
    if (const sl_result result = host_open(socket.family, Kind::stream, socket.fd); result != SL_OK)
        return result;
    if ((d->flags & SL_NET_TCP_NO_DELAY) && !host_set_no_delay(socket.fd)) {
        host_close(socket.fd, true);
        return SL_ERROR_IO;
    }
    if (d->local) {
        if (const sl_result result = host_bind(socket.fd, *d->local); result != SL_OK) {
            host_close(socket.fd, true);
            return result == SL_ERROR_BUSY ? SL_ERROR_BUSY : SL_ERROR_IO;
        }
    }
    sl_net_error error;
    switch (host_connect(socket.fd, d->remote, error)) {
    case Io::ok: socket.state = SL_NET_STATE_CONNECTED; break;
    case Io::would_block: socket.state = SL_NET_STATE_CONNECTING; break;
    default: fail(socket, error); break;
    }
    return add_socket(st, socket, out);
}

sl_result sl_net_tcp_listen(const sl_net_listen_desc* desc, sl_net_socket* out) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !desc)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_net_socket{};
    sl_net_listen_desc scratch;
    const sl_net_listen_desc* d = SL_SIZED_READ(sl_net_listen_desc, desc, &scratch);
    if (!d || !family_ok(d->local.family) || (d->flags & ~SL_NET_TCP_NO_DELAY))
        return SL_ERROR_INVALID_ARGUMENT;
    if (deterministic())
        return SL_ERROR_UNSUPPORTED;
    if (full(st))
        return SL_ERROR_BUSY;
    Socket socket;
    socket.role = Role::listener;
    socket.family = d->local.family;
    socket.flags = d->flags;
    socket.state = SL_NET_STATE_LISTENING;
    if (const sl_result result = host_open(socket.family, Kind::stream, socket.fd); result != SL_OK)
        return result;
    sl_result result = host_set_reuse(socket.fd) ? host_bind(socket.fd, d->local) : SL_ERROR_IO;
    if (result == SL_OK)
        result = host_listen(socket.fd, d->backlog ? d->backlog : default_backlog);
    if (result != SL_OK) {
        host_close(socket.fd, true);
        return result;
    }
    return add_socket(st, socket, out);
}

sl_result sl_net_tcp_accept(sl_net_socket listener, sl_net_socket* out, sl_net_addr* remote) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, listener, l);
    if (!out || l->role != Role::listener)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_net_socket{};
    if (full(st))
        return SL_ERROR_BUSY;
    Socket socket;
    socket.role = Role::connection;
    socket.family = l->family;
    socket.flags = l->flags;
    socket.state = SL_NET_STATE_CONNECTED;
    switch (host_accept(l->fd, socket.fd, socket.remote)) {
    case Io::ok: break;
    case Io::would_block: return SL_OK;
    default: return SL_ERROR_IO;
    }
    if ((socket.flags & SL_NET_TCP_NO_DELAY) && !host_set_no_delay(socket.fd)) {
        host_close(socket.fd, true);
        return SL_ERROR_IO;
    }
    if (const sl_result result = add_socket(st, socket, out); result != SL_OK)
        return result;
    if (remote)
        *remote = socket.remote;
    return SL_OK;
}

sl_result sl_net_udp_open(const sl_net_udp_desc* desc, sl_net_socket* out) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !desc)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_net_socket{};
    sl_net_udp_desc scratch;
    const sl_net_udp_desc* d = SL_SIZED_READ(sl_net_udp_desc, desc, &scratch);
    if (!d || !family_ok(d->local.family) || (d->flags & ~SL_NET_UDP_BROADCAST))
        return SL_ERROR_INVALID_ARGUMENT;
    if (deterministic())
        return SL_ERROR_UNSUPPORTED;
    if (full(st))
        return SL_ERROR_BUSY;
    Socket socket;
    socket.role = Role::datagram;
    socket.family = d->local.family;
    socket.flags = d->flags;
    socket.state = SL_NET_STATE_OPEN;
    if (const sl_result result = host_open(socket.family, Kind::datagram, socket.fd); result != SL_OK)
        return result;
    sl_result result = (d->flags & SL_NET_UDP_BROADCAST) && !host_set_broadcast(socket.fd) ? SL_ERROR_IO : SL_OK;
    if (result == SL_OK)
        result = host_bind(socket.fd, d->local);
    if (result != SL_OK) {
        host_close(socket.fd, true);
        return result;
    }
    return add_socket(st, socket, out);
}

void sl_net_close(sl_net_socket socket, uint32_t flags) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running)
        return;
    Socket* s = st.sockets->get(socket);
    if (!s)
        return;
    const bool watched = s->watch_events != 0;
    host_close(s->fd, (flags & SL_NET_CLOSE_ABORT) && s->role == Role::connection);
    (void)st.sockets->destroy(socket);
    if (watched)
        wake_poller(st); // so net's thread stops watching it
}

sl_result sl_net_tcp_finish(sl_net_socket socket) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, socket, s);
    if (s->role != Role::connection)
        return SL_ERROR_INVALID_ARGUMENT;
    refresh(*s);
    if (s->finishing || s->state == SL_NET_STATE_FAILED)
        return SL_OK;
    s->finishing = true;
    if (s->state != SL_NET_STATE_CONNECTING)
        host_finish(s->fd);
    return SL_OK;
}

sl_result sl_net_send(sl_net_socket socket, const void* data, size_t size, size_t* sent) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, socket, s);
    if (!sent || (!data && size) || s->role != Role::connection)
        return SL_ERROR_INVALID_ARGUMENT;
    *sent = 0;
    refresh(*s);
    if (s->state == SL_NET_STATE_FAILED || s->finishing)
        return SL_ERROR_IO;
    if (s->state == SL_NET_STATE_CONNECTING || size == 0)
        return SL_OK;
    sl_net_error error;
    switch (host_send(s->fd, data, size, *sent, error)) {
    case Io::ok:
    case Io::would_block: return SL_OK;
    default: fail(*s, error); return SL_ERROR_IO;
    }
}

sl_result sl_net_receive(sl_net_socket socket, void* buffer, size_t capacity, size_t* received) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, socket, s);
    if (!received || (!buffer && capacity) || s->role != Role::connection)
        return SL_ERROR_INVALID_ARGUMENT;
    *received = 0;
    if (s->state == SL_NET_STATE_CONNECTING)
        refresh(*s);
    if (s->state == SL_NET_STATE_FAILED)
        return SL_ERROR_IO;
    if (s->state == SL_NET_STATE_CONNECTING || capacity == 0)
        return SL_OK;
    sl_net_error error;
    switch (host_receive(s->fd, buffer, capacity, *received, error)) {
    case Io::ok:
    case Io::would_block: return SL_OK;
    case Io::ended: s->state = SL_NET_STATE_FINISHED; return SL_OK;
    default: fail(*s, error); return SL_ERROR_IO;
    }
}

sl_result sl_net_send_to(sl_net_socket socket, const sl_net_addr* to, const void* data, size_t size) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, socket, s);
    if (!to || (!data && size) || s->role != Role::datagram || to->family != s->family)
        return SL_ERROR_INVALID_ARGUMENT;
    switch (host_send_to(s->fd, *to, data, size)) {
    case Io::ok: return SL_OK;
    case Io::would_block: return SL_ERROR_BUSY;
    case Io::too_big:
    case Io::denied: return SL_ERROR_INVALID_ARGUMENT;
    default: return SL_ERROR_IO;
    }
}

sl_result sl_net_receive_from(sl_net_socket socket, void* buffer, size_t capacity, size_t* received,
                              sl_net_addr* from) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, socket, s);
    if (!received || (!buffer && capacity) || s->role != Role::datagram)
        return SL_ERROR_INVALID_ARGUMENT;
    *received = 0;
    for (;;) {
        sl_net_addr sender;
        // A zero capacity still takes the datagram, as the doc says: into the scratch, nothing copied.
        void* into = capacity ? buffer : st.scratch;
        switch (host_receive_from(s->fd, into, capacity ? capacity : 1, *received, sender)) {
        case Io::ok:
            if (!capacity)
                *received = 0;
            if (from)
                *from = sender;
            return SL_OK;
        case Io::would_block: return SL_OK;
        case Io::refused: continue; // an earlier datagram's ICMP refusal: the next datagram may wait behind it
        default: return SL_ERROR_IO;
        }
    }
}

sl_result sl_net_get_status(sl_net_socket socket, sl_net_status* status) {
    if (!status || !SL_SIZED_CHECK(sl_net_status, status))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_net_status value{};
    State& st = state();
    std::lock_guard guard(st.lock);
    sl_result result = SL_OK;
    if (!st.running) {
        result = SL_ERROR_NOT_INITIALIZED;
    } else if (Socket* s = st.sockets->get(socket); !s) {
        result = SL_ERROR_INVALID_ARGUMENT;
    } else {
        refresh(*s);
        value.state = s->state;
        value.error = s->state == SL_NET_STATE_FAILED ? s->error : SL_NET_ERROR_NONE;
        if (s->role == Role::connection) {
            if (s->state == SL_NET_STATE_CONNECTED || s->state == SL_NET_STATE_FINISHED)
                value.readable = host_readable(s->fd);
            value.remote = s->remote;
        } else if (s->role == Role::datagram) {
            // The next datagram's size, peeked whole: FIONREAD counts every datagram waiting on some hosts.
            value.readable = host_datagram_size(s->fd, st.scratch, datagram_max);
        }
        if (!host_local_addr(s->fd, value.local) || (value.local.family && is_any(value.local) && !value.local.port))
            value.local = sl_net_addr{};
    }
    (void)SL_SIZED_WRITE(sl_net_status, status, value);
    return result;
}

sl_result sl_net_watch(sl_net_socket socket, uint32_t events, sl_net_ready_fn fn, void* user) {
    State& st = state();
    std::lock_guard guard(st.lock);
    SL_NET_SOCKET(st, socket, s);
    if (events & ~(SL_NET_READABLE | SL_NET_WRITABLE))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!events || !fn) {
        s->watch_events = 0;
        s->watch_fn = nullptr;
        s->watch_user = nullptr;
        return SL_OK;
    }
    s->watch_events = events;
    s->watch_fn = fn;
    s->watch_user = user;
    s->watch_serial = ++st.watch_serial;
    wake_poller(st);
    return SL_OK;
}

sl_result sl_net_lookup_begin(const char* name, sl_net_family family, sl_net_lookup_fn fn, void* user,
                              sl_net_lookup* out) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !name)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_net_lookup{};
    const void* nul = std::memchr(name, '\0', max_name + 1);
    const size_t length = nul ? static_cast<size_t>(static_cast<const char*>(nul) - name) : max_name + 1;
    if (length == 0 || length > max_name || (family != SL_NET_ANY && !family_ok(family)))
        return SL_ERROR_INVALID_ARGUMENT;
    if (deterministic())
        return SL_ERROR_UNSUPPORTED;
    if (st.lookups->size() >= st.lookups->max_slots())
        return SL_ERROR_BUSY;
    Lookup lookup;
    std::memcpy(lookup.name, name, length);
    lookup.family = family;
    lookup.fn = fn;
    lookup.user = user;
    const uint32_t id = st.lookups->create(lookup);
    if (!id)
        return SL_ERROR_OUT_OF_MEMORY;
    (void)st.queued.push_back(id); // reserved for max_lookups, which no more than live lookups are queued
    st.resolver_wake.notify_one();
    *out = to_handle<sl_net_lookup>(id);
    return SL_OK;
}

sl_result sl_net_lookup_get(sl_net_lookup lookup, sl_net_addr* addrs, uint32_t capacity, uint32_t* count) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running)
        return SL_ERROR_NOT_INITIALIZED;
    if (!count || (!addrs && capacity))
        return SL_ERROR_INVALID_ARGUMENT;
    *count = 0;
    const Lookup* l = st.lookups->get(lookup);
    if (!l)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!l->done)
        return SL_ERROR_BUSY;
    if (l->result != SL_OK)
        return l->result;
    for (uint32_t i = 0; i < l->count && i < capacity; ++i)
        addrs[i] = l->addrs[i];
    *count = l->count;
    return SL_OK;
}

void sl_net_lookup_free(sl_net_lookup lookup) {
    State& st = state();
    std::lock_guard guard(st.lock);
    if (!st.running || !st.lookups->destroy(lookup))
        return;
    erase_id(st.queued, lookup.id);
    erase_id(st.finished, lookup.id);
}

sl_result sl_net_local_address(sl_net_family family, sl_net_addr* out) {
    {
        State& st = state();
        std::lock_guard guard(st.lock);
        if (!st.running)
            return SL_ERROR_NOT_INITIALIZED;
    }
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_net_addr{};
    if (family == SL_NET_ANY || deterministic())
        return SL_ERROR_UNSUPPORTED;
    if (!family_ok(family))
        return SL_ERROR_INVALID_ARGUMENT;
    return host_route_address(family, *out);
}

} // extern "C"
