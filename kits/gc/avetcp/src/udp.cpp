// SPDX-License-Identifier: GPL-3.0-or-later
// UDP: the socket table, its calls in the console's order with the console's codes, and the stack thread's half,
// which gives each datagram the host has to the game's receive function in the console's two phases.
#include "internal.hpp"
#include "names.h"

#include <algorithm>
#include <cstring>

using namespace sonar;
using namespace sonar::avetcp;

namespace {

constexpr uint32_t datagrams_per_wake = 64; // then the watch, which fires at once, brings the stack's thread back

Udp* find(int32_t nh) {
    Kit& kit = g_kit;
    const int32_t index = nh & ~tag_mask;
    if (!kit.udps || index < 0 || static_cast<uint32_t>(index) >= kit.udp_count || !kit.udps[index].open)
        return nullptr;
    return &kit.udps[index];
}

int16_t handle_of(const Udp& udp) { return static_cast<int16_t>((&udp - g_kit.udps) | udp_tag); }

size_t address_size(uint32_t family) {
    return family == SL_AVETCP_FAMILY_IPV6 ? 16 : family == SL_AVETCP_FAMILY_IPV4 ? 4 : 0;
}

// udp_input's filter: whether a datagram from `from` is the socket's, from its remote address and port when it has
// them, and of the remote's family when only that is given.
bool takes(const Udp& udp, const sl_avetcp_address& source, uint16_t port) {
    if (is_unspecified(udp.remote)) {
        if (udp.remote.family != SL_AVETCP_FAMILY_ANY && udp.remote.family != source.family)
            return false;
    } else if (udp.remote.family != source.family ||
               std::memcmp(udp.remote.address, source.address, address_size(source.family)) != 0) {
        return false;
    }
    return udp.remote_port == 0 || udp.remote_port == port;
}

void arm(Udp& udp) {
    (void)sl_net_watch(udp.socket, SL_NET_READABLE, on_ready, &g_udp_boxes[handle_of(udp) & ~tag_mask]);
}

} // namespace

namespace sonar::avetcp {

void udp_service(uint32_t index) {
    Kit& kit = g_kit;
    Udp& udp = kit.udps[index];
    const uint32_t generation = udp.generation;
    const uint32_t epoch = kit.epoch.load(std::memory_order_relaxed);
    const auto same = [&] {
        return kit.epoch.load(std::memory_order_relaxed) == epoch && udp.open && udp.generation == generation;
    };
    for (uint32_t i = 0; i < datagrams_per_wake; ++i) {
        sl_net_addr from{};
        size_t received = 0;
        if (sl_net_receive_from(udp.socket, kit.udp_receive, udp_receive_size, &received, &from) != SL_OK ||
            from.family == SL_NET_ANY)
            break;
        const sl_avetcp_address source = to_console(from);
        if (!takes(udp, source, from.port)) {
            count(kit.datagrams_filtered);
            continue;
        }
        // udp_deliver and deliver_to_receive_callback.
        sl_avetcp_udp_datagram datagram{};
        datagram.receive.socket = handle_of(udp);
        datagram.receive.len = static_cast<int16_t>(std::min(received, static_cast<size_t>(max_len)));
        datagram.receive.buf = nullptr;
        datagram.src = source;
        datagram.dst = udp.local;
        datagram.port = from.port;
        const int16_t length = datagram.receive.len;
        if (udp.receive(0, &datagram.receive) != 0) {
            count(kit.datagrams_declined);
        } else if (same()) {
            if (datagram.receive.len >= length)
                datagram.receive.len = length;
            if (datagram.receive.len < length || received > static_cast<size_t>(max_len))
                count(kit.datagrams_cut);
            const int16_t taken = datagram.receive.len;
            if (taken != 0 && datagram.receive.buf) {
                if (taken > 0)
                    std::memcpy(datagram.receive.buf, kit.udp_receive, static_cast<size_t>(taken));
                (void)udp.receive(1, &datagram.receive);
            }
        }
        if (!same())
            return;
    }
    arm(udp);
}

void udp_end_all() {
    Kit& kit = g_kit;
    for (uint32_t i = 0; i < kit.udp_count; ++i) {
        Udp& udp = kit.udps[i];
        g_udp_boxes[i].id.store(0, std::memory_order_release);
        if (udp.open)
            sl_net_close(udp.socket, 0);
        udp.socket = {};
        udp.open = false;
        ++udp.generation;
    }
}

} // namespace sonar::avetcp

// NetUdpCreate, NetUdpBind and NetUdpConnect: a host socket bound to `sport` on the family's any address, which takes
// datagrams from `dst` and `dport` alone when they are given. Its handle, the entry's index with 0x400; -2 for no
// receive function; -4 for a source of no family the stack has; -3 for a port another socket has, or one the host
// will not bind; -0x104 when every entry is in use, or the stack is not running.
extern "C" int16_t udp_open(void* src, int32_t sport, void* dst, int32_t dport, sl_avetcp_event_fn event_callback,
                            sl_avetcp_receive_fn callback) {
    if (!callback)
        return -2;
    const sl_avetcp_address any{};
    const sl_avetcp_address& source = src ? *static_cast<const sl_avetcp_address*>(src) : any;
    const sl_avetcp_address& remote = dst ? *static_cast<const sl_avetcp_address*>(dst) : any;
    Lock lock;
    if (!lock)
        return -0x104;
    Kit& kit = g_kit;
    Udp* udp = nullptr;
    for (uint32_t i = 0; i < kit.udp_count && !udp; ++i)
        if (!kit.udps[i].open)
            udp = &kit.udps[i];
    if (!udp)
        return -0x104;
    if (source.family != SL_AVETCP_FAMILY_ANY && source.family != SL_AVETCP_FAMILY_IPV4 &&
        source.family != SL_AVETCP_FAMILY_IPV6)
        return -4;
    const uint16_t local_port = static_cast<uint16_t>(sport);
    if (local_port != 0)
        for (uint32_t i = 0; i < kit.udp_count; ++i)
            if (kit.udps[i].open && kit.udps[i].local_port == local_port)
                return -3;
    const uint32_t family = source.family != SL_AVETCP_FAMILY_ANY   ? source.family
                            : remote.family != SL_AVETCP_FAMILY_ANY ? remote.family
                                                                    : uint32_t{SL_AVETCP_FAMILY_IPV4};
    sl_net_udp_desc desc{};
    desc.local.family = family == SL_AVETCP_FAMILY_IPV6 ? SL_NET_IPV6 : SL_NET_IPV4;
    desc.local.port = local_port;
    desc.flags = SL_NET_UDP_BROADCAST;
    sl_net_socket socket{};
    if (sl_net_udp_open(&desc, &socket) != SL_OK) {
        count(kit.host_errors);
        return -3;
    }
    sl_net_status status{};
    (void)sl_net_get_status(socket, &status);
    const uint32_t generation = udp->generation;
    *udp = Udp{};
    udp->generation = generation;
    udp->open = true;
    udp->socket = socket;
    udp->local = source.family != SL_AVETCP_FAMILY_ANY ? source : sl_avetcp_address{};
    udp->local_port = status.local.port;
    udp->remote = remote.family != SL_AVETCP_FAMILY_ANY ? remote : sl_avetcp_address{};
    udp->remote_port = static_cast<uint16_t>(dport);
    udp->event = event_callback;
    udp->receive = callback;
    g_udp_boxes[handle_of(*udp) & ~tag_mask].id.store(socket.id, std::memory_order_release);
    arm(*udp);
    return handle_of(*udp);
}

// AT_UDP_Send: sends `buffer_count` buffers, the last given first, as one datagram, to the socket's remote when it has
// one and to `dst` and `port` otherwise. 0, also for no bytes; -4 for another socket's handle or a socket not open; -2
// for a destination of no family, options or a source of another family, more than 3 buffers, a negative length,
// more than 0x7FE3 bytes, or a destination the host's socket cannot send to; -0x101 when the host has no room; -6
// when the host cannot reach it, after the event function is given 0x80.
extern "C" int16_t udp_send(int32_t handle, sl_avetcp_address* src, sl_avetcp_address* dst, uint16_t port,
                            sl_avetcp_udp_send_options* options, int8_t buffer_count, sl_avetcp_send_buffer* buffers) {
    if ((handle & tag_mask) != udp_tag)
        return -4;
    const sl_avetcp_address any{};
    const sl_avetcp_address* to = dst;
    if (to) {
        if (to->family == SL_AVETCP_FAMILY_ANY)
            return -2;
    } else {
        to = &any;
    }
    const sl_avetcp_address* from = src ? src : &any;
    if (options && options->family != SL_AVETCP_FAMILY_ANY && options->family != to->family)
        return -2;
    Lock lock;
    if (buffer_count > 3 || buffer_count < 0)
        return -2;
    int32_t total = 0;
    for (int32_t i = buffer_count; i > 0; --i) {
        if (buffers[i - 1].len < 0)
            return -2;
        total += buffers[i - 1].len;
    }
    if (total > udp_max_send)
        return -2;
    if (total == 0)
        return 0;
    Udp* udp = lock ? find(handle) : nullptr;
    if (!udp)
        return -4;
    if (!is_unspecified(udp->remote))
        to = &udp->remote;
    if (udp->local.family != SL_AVETCP_FAMILY_ANY)
        from = &udp->local;
    if (from->family != SL_AVETCP_FAMILY_ANY && from->family != to->family)
        return -2;
    if (to->family != SL_AVETCP_FAMILY_IPV4 && to->family != SL_AVETCP_FAMILY_IPV6)
        return -2;
    const sl_net_addr address = to_host(*to, udp->remote_port ? udp->remote_port : port);
    uint8_t* gathered = g_kit.udp_send;
    size_t offset = 0;
    for (int32_t i = buffer_count; i > 0; --i) {
        const size_t size = static_cast<size_t>(buffers[i - 1].len);
        if (size)
            std::memcpy(gathered + offset, buffers[i - 1].buff, size);
        offset += size;
    }
    switch (sl_net_send_to(udp->socket, &address, gathered, offset)) {
    case SL_OK: return 0;
    case SL_ERROR_BUSY: return -0x101;
    case SL_ERROR_INVALID_ARGUMENT: return -2;
    default:
        count(g_kit.host_errors);
        if (udp->event)
            udp->event(handle_of(*udp), 0x80);
        return -6;
    }
}

// NetUdpClose: the event function is given 0xFF, and the socket closes. 0; -4 for another socket's handle or a socket
// not open.
extern "C" int32_t udp_close(int32_t nh) {
    if ((nh & tag_mask) != udp_tag)
        return -4;
    Lock lock;
    Udp* udp = lock ? find(nh) : nullptr;
    if (!udp)
        return -4;
    const uint32_t generation = udp->generation;
    if (udp->event)
        udp->event(handle_of(*udp), 0xFF);
    if (!udp->open || udp->generation != generation || !g_kit.running.load(std::memory_order_relaxed))
        return 0;
    g_udp_boxes[handle_of(*udp) & ~tag_mask].id.store(0, std::memory_order_release);
    sl_net_close(udp->socket, 0);
    udp->socket = {};
    udp->open = false;
    ++udp->generation;
    return 0;
}
