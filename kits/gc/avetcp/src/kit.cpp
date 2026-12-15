// SPDX-License-Identifier: GPL-3.0-or-later
// The kit's set-up, the stack's thread and the lock: sl_avetcp_init and its shutdown, avetcp_init and avetcp_term,
// and what net's call backs do.
#include "internal.hpp"
#include "names.h"

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/log.h>

#include <cstring>
#include <new>

namespace sonar::avetcp {

Kit g_kit;
Mailbox g_tcp_boxes[max_tcp];
Mailbox g_udp_boxes[max_udp];
Mailbox g_dns_boxes[dns_queries];

namespace {

constexpr uint32_t queue_capacity = 4; // wake-ups waiting; one is enough, since a wake-up serves every socket

// Whether the caller may take the kit's os lock: os runs and the caller is a game thread.
bool on_game_thread() { return sl_os_is_started() && sl_os_thread_current().id != 0; }

// The stack's thread: each wake-up serves every socket and lookup, then wakes the calls that wait.
void* stack_main(void*) {
    Kit& kit = g_kit;
    const sl_os_queue queue = kit.queue;
    for (;;) {
        void* message = nullptr;
        if (sl_os_queue_receive(queue, &message, SL_OS_BLOCK) != SL_OK)
            break;
        if (sl_os_mutex_lock(kit.mutex) != SL_OK)
            break;
        if (kit.running.load(std::memory_order_acquire)) {
            for (uint32_t i = 0; i < kit.tcb_count; ++i)
                if (kit.tcbs[i].allocated && kit.tcbs[i].socket.id)
                    tcp_service(i);
            for (uint32_t i = 0; i < kit.udp_count; ++i)
                if (kit.udps[i].open)
                    udp_service(i);
            for (uint32_t i = 0; i < dns_queries; ++i)
                if (kit.queries[i].active && kit.queries[i].status == 1)
                    dns_service(i);
            sl_os_cond_broadcast(kit.cond);
        }
        sl_os_mutex_unlock(kit.mutex);
    }
    return nullptr;
}

void free_tables() {
    Kit& kit = g_kit;
    for (uint32_t i = 0; i < kit.tcb_count; ++i)
        kit.tcbs[i].~Tcb();
    mem_free_array(kit.tcbs, kit.tcb_count);
    for (uint32_t i = 0; i < kit.udp_count; ++i)
        kit.udps[i].~Udp();
    mem_free_array(kit.udps, kit.udp_count);
    mem_free_array(kit.udp_receive, udp_receive_size);
    mem_free_array(kit.udp_send, static_cast<size_t>(udp_max_send));
    kit.tcbs = nullptr;
    kit.udps = nullptr;
    kit.udp_receive = nullptr;
    kit.udp_send = nullptr;
    kit.tcb_count = 0;
    kit.udp_count = 0;
}

// Stops the stack's thread: its queue destroyed, it returns, and it is joined.
void stop_thread() {
    Kit& kit = g_kit;
    kit.queue_id.store(0, std::memory_order_release);
    if (sl_os_is_started()) {
        sl_os_queue_destroy(kit.queue);
        if (kit.thread.id) {
            sl_os_thread_join(kit.thread, nullptr);
            sl_os_thread_destroy(kit.thread);
        }
    }
    kit.queue = {};
    kit.thread = {};
}

// avetcp_term's work, from a game thread or, at sl_avetcp_shutdown, from any.
void term() {
    Kit& kit = g_kit;
    if (!kit.running.load(std::memory_order_acquire) && !kit.tcbs && !kit.udps)
        return;
    const bool locked = on_game_thread() && kit.mutex.id && sl_os_mutex_lock(kit.mutex) == SL_OK;
    kit.running.store(false, std::memory_order_release);
    kit.epoch.fetch_add(1, std::memory_order_relaxed);
    if (locked) {
        sl_os_cond_broadcast(kit.cond);
        sl_os_mutex_unlock(kit.mutex);
    }
    stop_thread();
    const bool relocked = on_game_thread() && kit.mutex.id && sl_os_mutex_lock(kit.mutex) == SL_OK;
    tcp_end_all();
    udp_end_all();
    dns_end_all();
    free_tables();
    if (relocked) {
        sl_os_cond_broadcast(kit.cond);
        sl_os_mutex_unlock(kit.mutex);
    }
}

void reset() {
    Kit& kit = g_kit;
    kit.params = default_params();
    kit.priority = 0x10;
    kit.freed = 0;
    kit.dns_name_max = 0;
    for (DnsQuery& query : kit.queries)
        query = DnsQuery{};
    for (sl_avetcp_address& server : kit.servers)
        server = sl_avetcp_address{};
    kit.dhcp_state = -2;
    kit.datagrams_declined.store(0, std::memory_order_relaxed);
    kit.datagrams_cut.store(0, std::memory_order_relaxed);
    kit.datagrams_filtered.store(0, std::memory_order_relaxed);
    kit.left_out_calls.store(0, std::memory_order_relaxed);
    kit.host_errors.store(0, std::memory_order_relaxed);
    for (Mailbox& box : g_tcp_boxes)
        box.id.store(0, std::memory_order_relaxed);
    for (Mailbox& box : g_udp_boxes)
        box.id.store(0, std::memory_order_relaxed);
    for (Mailbox& box : g_dns_boxes)
        box.id.store(0, std::memory_order_relaxed);
}

template <class T>
T* make_table(uint32_t count) {
    if (count == 0)
        return nullptr;
    T* table = mem_alloc_array<T>(count);
    if (table)
        for (uint32_t i = 0; i < count; ++i)
            ::new (&table[i]) T();
    return table;
}

} // namespace

Lock::Lock() {
    Kit& kit = g_kit;
    if (!kit.running.load(std::memory_order_acquire) || !on_game_thread() || sl_os_mutex_lock(kit.mutex) != SL_OK)
        return;
    if (!kit.running.load(std::memory_order_acquire)) {
        sl_os_mutex_unlock(kit.mutex);
        return;
    }
    held_ = true;
}

Lock::~Lock() {
    if (held_)
        sl_os_mutex_unlock(g_kit.mutex);
}

void wake() {
    const sl_os_queue queue{g_kit.queue_id.load(std::memory_order_acquire)};
    if (queue.id)
        (void)sl_os_queue_send(queue, nullptr, SL_OS_NOBLOCK); // SL_ERROR_BUSY: a wake-up waits already
}

void on_ready(void* user, sl_net_socket socket, uint32_t) {
    if (static_cast<Mailbox*>(user)->id.load(std::memory_order_acquire) == socket.id)
        wake();
}

void on_lookup(void* user, sl_net_lookup lookup) {
    if (static_cast<Mailbox*>(user)->id.load(std::memory_order_acquire) == lookup.id)
        wake();
}

sl_net_addr to_host(const sl_avetcp_address& address, uint16_t port) {
    sl_net_addr out{};
    out.port = port;
    if (address.family == SL_AVETCP_FAMILY_IPV4) {
        out.family = SL_NET_IPV4;
        std::memcpy(out.bytes, address.address, 4);
    } else if (address.family == SL_AVETCP_FAMILY_IPV6) {
        out.family = SL_NET_IPV6;
        std::memcpy(out.bytes, address.address, 16);
    }
    return out;
}

sl_avetcp_address to_console(const sl_net_addr& address) {
    sl_avetcp_address out{};
    if (address.family == SL_NET_IPV4) {
        out.family = SL_AVETCP_FAMILY_IPV4;
        std::memcpy(out.address, address.bytes, 4);
    } else if (address.family == SL_NET_IPV6) {
        out.family = SL_AVETCP_FAMILY_IPV6;
        std::memcpy(out.address, address.bytes, 16);
    }
    return out;
}

bool is_unspecified(const sl_avetcp_address& address) {
    const size_t size = address.family == SL_AVETCP_FAMILY_IPV6 ? 16 : address.family == SL_AVETCP_FAMILY_IPV4 ? 4 : 0;
    for (size_t i = 0; i < size; ++i)
        if (address.address[i])
            return false;
    return true;
}

} // namespace sonar::avetcp

using namespace sonar;
using namespace sonar::avetcp;

extern "C" sl_result sl_avetcp_init(const sl_avetcp_desc* desc) {
    Kit& kit = g_kit;
    if (kit.set_up)
        return SL_ERROR_ALREADY_INITIALIZED;
    sl_avetcp_desc scratch;
    sl_avetcp_desc config{};
    if (desc) {
        const sl_avetcp_desc* in = SL_SIZED_READ(sl_avetcp_desc, desc, &scratch);
        if (!in)
            return SL_ERROR_INVALID_ARGUMENT;
        config = *in;
    }
    if (!sl_net_is_initialized()) {
        const sl_result result = sl_net_init(config.net);
        if (result != SL_OK)
            return result;
        kit.started_net = true;
    }
    reset();
    kit.set_up = true;
    return SL_OK;
}

extern "C" void sl_avetcp_shutdown(void) {
    Kit& kit = g_kit;
    if (!kit.set_up)
        return;
    term();
    if (sl_os_is_started()) {
        sl_os_cond_destroy(kit.cond);
        sl_os_mutex_destroy(kit.mutex);
    }
    kit.cond = {};
    kit.mutex = {};
    if (kit.started_net)
        sl_net_shutdown();
    kit.started_net = false;
    reset();
    kit.set_up = false;
}

extern "C" sl_result sl_avetcp_get_stats(sl_avetcp_stats* stats) {
    if (!stats || !SL_SIZED_CHECK(sl_avetcp_stats, stats))
        return SL_ERROR_INVALID_ARGUMENT;
    const Kit& kit = g_kit;
    sl_avetcp_stats out{};
    out.datagrams_declined = kit.datagrams_declined.load(std::memory_order_relaxed);
    out.datagrams_cut = kit.datagrams_cut.load(std::memory_order_relaxed);
    out.datagrams_filtered = kit.datagrams_filtered.load(std::memory_order_relaxed);
    out.left_out_calls = kit.left_out_calls.load(std::memory_order_relaxed);
    out.host_errors = kit.host_errors.load(std::memory_order_relaxed);
    return SL_SIZED_WRITE(sl_avetcp_stats, stats, out) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

// Starts the stack: its tables at AT_SetInitParam's counts, its lock and condition, its queue and its thread at
// NetSetDefaultThreadPriority's priority. A running stack is ended first. 0; -1 before sl_avetcp_init or os's start,
// or when the host has no memory or os no handle for it.
extern "C" int16_t avetcp_init(void) {
    Kit& kit = g_kit;
    if (!kit.set_up || !on_game_thread())
        return -1;
    if (kit.running.load(std::memory_order_acquire))
        term();
    if (!kit.mutex.id) {
        sl_os_mutex_desc desc{};
        desc.name = "avetcp";
        kit.mutex = sl_os_mutex_create(&desc);
    }
    if (!kit.cond.id) {
        sl_os_cond_desc desc{};
        desc.name = "avetcp";
        kit.cond = sl_os_cond_create(&desc);
    }
    if (!kit.mutex.id || !kit.cond.id)
        return -1;
    kit.tcb_count = kit.params.tcp_socket_count;
    kit.udp_count = kit.params.udp_socket_count;
    kit.tcbs = make_table<Tcb>(kit.tcb_count);
    kit.udps = make_table<Udp>(kit.udp_count);
    kit.udp_receive = mem_alloc_array<uint8_t>(udp_receive_size);
    kit.udp_send = mem_alloc_array<uint8_t>(static_cast<size_t>(udp_max_send));
    kit.freed = kit.tcb_count;
    sl_os_queue_desc queue{};
    queue.capacity = queue_capacity;
    queue.name = "avetcp";
    kit.queue = sl_os_queue_create(&queue);
    sl_os_thread_desc thread{};
    thread.entry = stack_main;
    thread.priority = -kit.priority;
    thread.name = "avetcp";
    if (kit.queue.id)
        kit.thread = sl_os_thread_create(&thread);
    if ((kit.tcb_count && !kit.tcbs) || (kit.udp_count && !kit.udps) || !kit.udp_receive || !kit.udp_send ||
        !kit.thread.id) {
        SL_ERROR("avetcp", "avetcp_init: no memory or os handle for the stack");
        stop_thread();
        free_tables();
        return -1;
    }
    kit.queue_id.store(kit.queue.id, std::memory_order_release);
    kit.running.store(true, std::memory_order_release);
    sl_os_thread_start(kit.thread);
    return 0;
}

// Ends the stack: every socket aborted, a waiting call's caller given -5, every lookup freed, the thread joined and
// the tables freed. 0, also when the stack is not running; -1, nothing ended, from a call back on the stack's thread,
// which cannot join itself.
extern "C" int32_t avetcp_term(void) {
    if (g_kit.thread.id && sl_os_is_started() && sl_os_thread_current().id == g_kit.thread.id)
        return -1;
    term();
    return 0;
}
