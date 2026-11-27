// SPDX-License-Identifier: GPL-3.0-or-later
// TCP: the TCB table, its calls in the console's order with the console's codes, and the stack thread's half, which
// moves bytes between the host's connections and the game's buffers and makes the completions.
#include "internal.hpp"
#include "names.h"

#include <sonar/base/memory.hpp>

#include <algorithm>
#include <cstring>

using namespace sonar;
using namespace sonar::avetcp;

namespace {

// The TCB a handle names, its tag already checked: NULL for one out of the table or not allocated.
Tcb* find(int32_t nh) {
    Kit& kit = g_kit;
    const int32_t index = nh & ~tag_mask;
    if (!kit.tcbs || index < 0 || static_cast<uint32_t>(index) >= kit.tcb_count || !kit.tcbs[index].allocated)
        return nullptr;
    return &kit.tcbs[index];
}

int16_t handle_of(const Tcb& tcb) { return static_cast<int16_t>(&tcb - g_kit.tcbs); }

sl_net_status host_status(const Tcb& tcb) {
    sl_net_status status{};
    if (tcb.socket.id)
        (void)sl_net_get_status(tcb.socket, &status);
    return status;
}

// tcp_stat's state for the host's.
int16_t state_of(const sl_net_status& status) {
    switch (status.state) {
    case SL_NET_STATE_CONNECTING: return tcp_syn_sent;
    case SL_NET_STATE_CONNECTED: return tcp_established;
    case SL_NET_STATE_FINISHED: return tcp_close_wait;
    case SL_NET_STATE_FAILED: return tcp_failed;
    default: return tcp_closed;
    }
}

int16_t t_state(const Tcb& tcb) { return tcb.socket.id ? state_of(host_status(tcb)) : tcp_closed; }

bool pending(const Wait& wait) { return (wait.flags & wait_active) && !(wait.flags & wait_done); }

// The console's set_slot_state_and_resume and set_thread_state_and_resume: a call back is made, unless the call is
// being started under option 0x2020, and the call is marked done; a call with none is marked done, which wakes its
// caller at the stack thread's broadcast.
void complete(Wait& wait, int16_t status, int16_t handle) {
    if (wait.fn && !(wait.flags & wait_in_call)) {
        const uint32_t epoch = g_kit.epoch.load(std::memory_order_relaxed);
        wait.fn(status, handle);
        if (g_kit.epoch.load(std::memory_order_relaxed) != epoch)
            return;
    } else if (!pending(wait)) {
        return;
    }
    wait.status = status;
    wait.flags = static_cast<uint8_t>((wait.flags & ~wait_active) | wait_done);
}

uint32_t ring_room(const Tcb& tcb) { return tcb.ring_capacity - tcb.ring_count; }

void ring_put(Tcb& tcb, const uint8_t* data, uint32_t size) {
    if (!size)
        return;
    const uint32_t tail = (tcb.ring_head + tcb.ring_count) % tcb.ring_capacity;
    const uint32_t first = std::min(size, tcb.ring_capacity - tail);
    std::memcpy(tcb.ring + tail, data, first);
    std::memcpy(tcb.ring, data + first, size - first);
    tcb.ring_count += size;
}

// Gives the host what it takes of the ring.
void ring_flush(Tcb& tcb) {
    while (tcb.ring_count) {
        const uint32_t chunk = std::min(tcb.ring_count, tcb.ring_capacity - tcb.ring_head);
        size_t sent = 0;
        if (sl_net_send(tcb.socket, tcb.ring + tcb.ring_head, chunk, &sent) != SL_OK)
            break;
        tcb.ring_head = static_cast<uint32_t>((tcb.ring_head + sent) % tcb.ring_capacity);
        tcb.ring_count -= static_cast<uint32_t>(sent);
        if (sent < chunk)
            break;
    }
    if (!tcb.ring_count)
        tcb.ring_head = 0;
}

void ring_clear(Tcb& tcb) {
    tcb.ring_head = 0;
    tcb.ring_count = 0;
    tcb.piece = 0;
    tcb.piece_count = 0;
}

void ring_free(Tcb& tcb) {
    mem_free_array(tcb.ring, tcb.ring_capacity);
    tcb.ring = nullptr;
    tcb.ring_capacity = 0;
    ring_clear(tcb);
}

// Moves a send's pieces on: to the host while nothing waits in the ring ahead of them, and the rest into the ring
// when it fits. True when the send has gone into the host or the ring, which completes it.
bool pump(Tcb& tcb) {
    ring_flush(tcb);
    if (!tcb.ring_count) {
        while (tcb.piece < tcb.piece_count) {
            Piece& piece = tcb.pieces[tcb.piece];
            size_t sent = 0;
            if (piece.size && sl_net_send(tcb.socket, piece.data, piece.size, &sent) != SL_OK)
                break;
            piece.data += sent;
            piece.size -= static_cast<uint32_t>(sent);
            if (piece.size)
                break;
            ++tcb.piece;
        }
    }
    uint32_t rest = 0;
    for (uint32_t i = tcb.piece; i < tcb.piece_count; ++i)
        rest += tcb.pieces[i].size;
    if (rest > ring_room(tcb))
        return false;
    for (; tcb.piece < tcb.piece_count; ++tcb.piece)
        ring_put(tcb, tcb.pieces[tcb.piece].data, tcb.pieces[tcb.piece].size);
    tcb.piece = 0;
    tcb.piece_count = 0;
    return true;
}

// Watches the host's connection for what the TCB waits for: bytes for a receive, room for a send or the ring.
void rearm(Tcb& tcb) {
    if (!tcb.socket.id)
        return;
    uint32_t events = 0;
    if (pending(tcb.recv))
        events |= SL_NET_READABLE;
    if (pending(tcb.send) || tcb.ring_count)
        events |= SL_NET_WRITABLE;
    (void)sl_net_watch(tcb.socket, events, events ? on_ready : nullptr, &g_tcp_boxes[handle_of(tcb)]);
}

// Reads what the host has for a pending receive and completes it: the bytes read, or -7 at the end of the data.
// False when nothing has come yet.
bool try_receive(Tcb& tcb, const sl_net_status& status) {
    const int16_t handle = handle_of(tcb);
    if (status.readable > 0) {
        const int32_t cap = std::min({tcb.recv_want, static_cast<int32_t>(tcb.rcv_bufsize), int32_t{max_len}});
        if (cap <= 0 || !tcb.recv_buf) {
            complete(tcb.recv, 0, handle);
            return true;
        }
        size_t received = 0;
        if (sl_net_receive(tcb.socket, tcb.recv_buf, static_cast<size_t>(cap), &received) != SL_OK || !received)
            return false;
        complete(tcb.recv, static_cast<int16_t>(received), handle);
        return true;
    }
    if (status.state == SL_NET_STATE_NONE || status.state == SL_NET_STATE_FINISHED) {
        complete(tcb.recv, -7, handle);
        return true;
    }
    return false;
}

// tcp_start_send: the pieces kept, the last given first, and moved on as far as they go. 0, the send completed in
// the call or left to the stack's thread; -4 on a connection not made.
int16_t start_send(Tcb& tcb, uint32_t pieces, const sl_avetcp_send_buffer* buffers) {
    if (t_state(tcb) < tcp_established)
        return -4;
    tcb.piece = 0;
    tcb.piece_count = 0;
    for (uint32_t i = pieces; i-- > 0;)
        tcb.pieces[tcb.piece_count++] = Piece{buffers[i].buff, static_cast<uint32_t>(buffers[i].len)};
    if (pump(tcb))
        complete(tcb.send, 0, handle_of(tcb));
    return 0;
}

// tcp_start_receive, after tcp_user_receive: completed in the call with what the host has, -7 at the end of the
// data or -11 after a failure, or left to the stack's thread. 0.
int16_t start_receive(Tcb& tcb, int32_t length, void* buffer) {
    tcb.recv_buf = static_cast<uint8_t*>(buffer);
    tcb.recv_want = length;
    const sl_net_status status = host_status(tcb);
    if (tcb.socket.id && status.state == SL_NET_STATE_FAILED) {
        complete(tcb.recv, -11, handle_of(tcb));
        return 0;
    }
    (void)try_receive(tcb, status);
    return 0;
}

// What tcp_receive and tcp_send do after starting their call: return -1 for a call back's call, unless option 0x2020
// has it completed in the call; return the status of a call completed in the call; or wait for the stack's thread.
template <class Start>
int16_t run_call(Tcb& tcb, Wait& wait, sl_avetcp_tcp_completion fn, Start start) {
    wait = Wait{};
    wait.flags = wait_active;
    wait.fn = fn;
    int16_t result;
    if (tcb.flags & tcb_flag_in_call) {
        wait.flags |= wait_in_call;
        result = start();
        wait.flags = static_cast<uint8_t>(wait.flags & ~wait_in_call);
    } else {
        result = start();
    }
    if (result < 0) {
        wait.flags = static_cast<uint8_t>(wait.flags & ~wait_active);
        return result;
    }
    if (fn && (!(tcb.flags & tcb_flag_in_call) || !(wait.flags & wait_done))) {
        rearm(tcb);
        return -1;
    }
    if (wait.flags & wait_done) {
        rearm(tcb);
        return wait.status;
    }
    wait.flags |= wait_suspended;
    rearm(tcb);
    const uint32_t generation = tcb.generation;
    const int16_t waited =
        wait_until([&] { return (wait.flags & wait_done) != 0; }, [&] { return tcb.generation != generation; });
    if (waited < 0)
        return waited; // the TCB was let go, or the stack ended: nothing of it is touched
    wait.flags = static_cast<uint8_t>(wait.flags & ~(wait_suspended | wait_active));
    return wait.status;
}

// Ends a TCB's waiting calls when its connection has failed: -8 for a timeout and -5 otherwise, the send first.
void drop(Tcb& tcb, const sl_net_status& status, uint32_t generation) {
    tcb.dropped = true;
    const int16_t code = status.error == SL_NET_ERROR_TIMED_OUT ? -8 : -5;
    const int16_t handle = handle_of(tcb);
    ring_clear(tcb);
    if (pending(tcb.send))
        complete(tcb.send, code, handle);
    if (g_kit.running.load(std::memory_order_relaxed) && tcb.allocated && tcb.generation == generation &&
        pending(tcb.recv))
        complete(tcb.recv, code, handle);
}

} // namespace

namespace sonar::avetcp {

void tcp_service(uint32_t index) {
    Tcb& tcb = g_kit.tcbs[index];
    const uint32_t generation = tcb.generation;
    const int16_t handle = static_cast<int16_t>(index);
    const uint32_t epoch = g_kit.epoch.load(std::memory_order_relaxed);
    // Whether the TCB is still the one served: a call back may have deleted or aborted it, or ended the stack.
    const auto same = [&] {
        return g_kit.epoch.load(std::memory_order_relaxed) == epoch && tcb.allocated && tcb.generation == generation &&
               tcb.socket.id;
    };
    const sl_net_status status = host_status(tcb);
    if (status.state == SL_NET_STATE_FAILED) {
        if (!tcb.dropped)
            drop(tcb, status, generation);
    } else {
        if (pending(tcb.send) && pump(tcb))
            complete(tcb.send, 0, handle);
        else
            ring_flush(tcb);
        if (!same())
            return;
        if (pending(tcb.recv))
            (void)try_receive(tcb, host_status(tcb));
    }
    if (same())
        rearm(tcb);
}

void tcp_end_all() {
    Kit& kit = g_kit;
    for (uint32_t i = 0; i < kit.tcb_count; ++i) {
        Tcb& tcb = kit.tcbs[i];
        g_tcp_boxes[i].id.store(0, std::memory_order_release);
        if (tcb.socket.id)
            sl_net_close(tcb.socket, SL_NET_CLOSE_ABORT);
        tcb.socket = {};
        ring_free(tcb);
        tcb.allocated = false;
        ++tcb.generation;
    }
}

} // namespace sonar::avetcp

// tcp_alloc_tcb: the next free TCB after the last freed, round-robin, with the options at the stack's sizes. Its
// handle; -0x103 when every TCB is in use, or the stack is not running.
extern "C" int16_t tcp_create(void) {
    Lock lock;
    if (!lock)
        return -0x103;
    Kit& kit = g_kit;
    uint32_t index = kit.freed;
    for (uint32_t i = 0; i < kit.tcb_count; ++i) {
        if (++index >= kit.tcb_count)
            index = 0;
        Tcb& tcb = kit.tcbs[index];
        if (tcb.allocated)
            continue;
        const uint32_t generation = tcb.generation;
        tcb = Tcb{};
        tcb.generation = generation;
        tcb.allocated = true;
        tcb.snd_bufsize = static_cast<uint32_t>(kit.params.tcp_buffer_size);
        tcb.rcv_bufsize = static_cast<uint32_t>(kit.params.tcp_buffer_size);
        tcb.maxseg = static_cast<uint16_t>(max_len);
        return static_cast<int16_t>(index);
    }
    return -0x103;
}

// tcp_pcbbind: keeps the local address and port tcp_connect binds. 0; -4 for another socket's handle or a TCB not
// allocated; -9 once connected; -3 when bound already, or for a port another TCB has bound on the same address or
// an unspecified one; -6 for an address of no family the stack has.
extern "C" int32_t tcp_bind(int32_t nh, void* addr, uint16_t port) {
    if (nh & tag_mask)
        return -4;
    sl_avetcp_address any{};
    const sl_avetcp_address& address = addr ? *static_cast<const sl_avetcp_address*>(addr) : any;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    if (t_state(*tcb) != tcp_closed)
        return -9;
    if (tcb->bound)
        return -3;
    if (address.family != SL_AVETCP_FAMILY_ANY && address.family != SL_AVETCP_FAMILY_IPV4 &&
        address.family != SL_AVETCP_FAMILY_IPV6)
        return -6;
    const sl_net_addr local = to_host(address, port);
    if (port != 0) {
        for (uint32_t i = 0; i < g_kit.tcb_count; ++i) {
            const Tcb& other = g_kit.tcbs[i];
            if (&other == tcb || !other.allocated || !other.bound || other.local.port != port)
                continue;
            const sl_avetcp_address other_address = to_console(other.local);
            if (is_unspecified(address) || is_unspecified(other_address) ||
                (other.local.family == local.family && std::memcmp(other.local.bytes, local.bytes, 16) == 0))
                return -3;
        }
    }
    tcb->local = local;
    tcb->bound = true;
    return 0;
}

// AT_TCP_Connect: begins the host's connection, from the address tcp_bind kept, with SL_NET_TCP_NO_DELAY; tcp_stat
// gives SYN_SENT until it is made. 0; -4 for another socket's handle or a TCB not allocated; -2 for NULL, an address
// of no family, options of another family, or a family the stack has not; -9 once connected; -6 when the host
// refuses to begin it; -0x101 with no memory for the ring.
extern "C" int16_t tcp_connect(int16_t nh, sl_avetcp_address* addr, uint16_t port, sl_avetcp_ip_option* option) {
    if (nh & tag_mask)
        return -4;
    if (!addr || addr->family == SL_AVETCP_FAMILY_ANY)
        return -2;
    if (option && option->family != SL_AVETCP_FAMILY_ANY && option->family != addr->family)
        return -2;
    if (addr->family != SL_AVETCP_FAMILY_IPV4 && addr->family != SL_AVETCP_FAMILY_IPV6)
        return -2;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    if (t_state(*tcb) != tcp_closed)
        return -9;
    if (!tcb->ring || tcb->ring_capacity != tcb->snd_bufsize) {
        ring_free(*tcb);
        tcb->ring = mem_alloc_array<uint8_t>(tcb->snd_bufsize);
        if (tcb->snd_bufsize && !tcb->ring)
            return -0x101;
        tcb->ring_capacity = tcb->snd_bufsize;
    }
    ring_clear(*tcb);
    sl_net_addr local = tcb->local;
    if (tcb->bound && local.family == SL_NET_ANY)
        local.family = addr->family == SL_AVETCP_FAMILY_IPV6 ? SL_NET_IPV6 : SL_NET_IPV4;
    sl_net_tcp_desc desc{};
    desc.remote = to_host(*addr, port);
    desc.local = tcb->bound ? &local : nullptr;
    desc.flags = SL_NET_TCP_NO_DELAY;
    sl_net_socket socket{};
    if (sl_net_tcp_connect(&desc, &socket) != SL_OK) {
        count(g_kit.host_errors);
        return -6;
    }
    tcb->socket = socket;
    tcb->dropped = false;
    g_tcp_boxes[handle_of(*tcb)].id.store(socket.id, std::memory_order_release);
    return 0;
}

// Sends `bufnum` pieces, the last given first: 0 when the host and the ring have them, in the call or, waiting for
// room, from the stack's thread, or a failure's code; -1 with a completion function, which is given the status. -2
// for more than 3 pieces, a negative length or none at all; -4 for another socket's handle, a TCB not allocated, or
// a connection not made; -9 on a failed or listening TCB, or with a send under way. The buffers stay the game's
// until the send completes, as on the console.
extern "C" int16_t tcp_send(int32_t nh, sl_avetcp_tcp_completion notify, char bufnum, sl_avetcp_send_buffer* sb) {
    const uint32_t pieces = static_cast<unsigned char>(bufnum);
    if (pieces > 3)
        return -2;
    if (nh & tag_mask)
        return -4;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    const int16_t state = t_state(*tcb);
    if (state == tcp_failed || state == tcp_listen)
        return -9;
    if (tcb->send.flags & (wait_active | wait_suspended))
        return -9;
    uint32_t total = 0;
    for (uint32_t i = pieces; i-- > 0;) {
        if (sb[i].len < 0)
            return -2;
        total += static_cast<uint32_t>(sb[i].len);
    }
    if (total == 0)
        return -2;
    return run_call(*tcb, tcb->send, notify, [&] { return start_send(*tcb, pieces, sb); });
}

// Receives up to `length` bytes, at most the TCB's receive buffer and 0x7FFF: their count, in the call when the host
// has them or from the stack's thread when they come; -7 at the end of the data; -11 after a failure, and -5 or -8
// for one that ends the wait; -1 with a completion function, which is given the status. -4 for another socket's
// handle or a TCB not allocated; -9 on a listening TCB or with a receive under way.
extern "C" int16_t tcp_receive(int32_t handle, sl_avetcp_tcp_completion callback, int32_t length, void* buffer) {
    if (handle & tag_mask)
        return -4;
    Lock lock;
    Tcb* tcb = lock ? find(handle) : nullptr;
    if (!tcb)
        return -4;
    if (t_state(*tcb) == tcp_listen)
        return -9;
    if (tcb->recv.flags & (wait_active | wait_suspended))
        return -9;
    return run_call(*tcb, tcb->recv, callback, [&] { return start_receive(*tcb, length, buffer); });
}

// get_tcp_stat: the state, from the host's; the backlog, 0, since no TCB listens; the room in the ring; the bytes
// the host has, at most the receive buffer. Each pointer may be NULL. 0; -4 for another socket's handle or a TCB not
// allocated.
extern "C" int32_t tcp_stat(int32_t nh, int16_t* stat, int16_t* backlog, uint32_t* sendwin, uint32_t* recvwin) {
    if (nh & tag_mask)
        return -4;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    const sl_net_status status = host_status(*tcb);
    if (stat)
        *stat = tcb->socket.id ? state_of(status) : tcp_closed;
    if (backlog)
        *backlog = 0;
    if (sendwin)
        *sendwin = (tcb->ring ? tcb->ring_capacity : tcb->snd_bufsize) - tcb->ring_count;
    if (recvwin)
        *recvwin = static_cast<uint32_t>(std::min(status.readable, static_cast<size_t>(tcb->rcv_bufsize)));
    return 0;
}

// tcp_set_option, which pso-decomp names tcp_get_opt: checks and keeps an option, as the console's did. 0x1001, the
// send buffer and so the ring of the next connection, and 0x2020, a call completed in itself returning its status,
// change what the kit does; the host decides the rest. 0; -2 for another socket's handle, NULL, an unknown option or
// a value out of range; -4 for a TCB not allocated.
extern "C" int16_t tcp_get_opt(int16_t nh, int16_t type, uint32_t* opt) {
    if (nh & tag_mask)
        return -2;
    if (!opt)
        return -2;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    const uint32_t value = *opt;
    const uint32_t buffer_size = static_cast<uint32_t>(g_kit.params.tcp_buffer_size);
    switch (static_cast<uint16_t>(type)) {
    case 0x8: tcb->keepidle = value * 2; break;
    case 0x1001:
        if (value > buffer_size)
            return -2;
        tcb->snd_bufsize = value;
        break;
    case 0x1002:
        if (value > buffer_size)
            return -2;
        tcb->rcv_bufsize = value;
        break;
    case 0x2001: tcb->ack_now = value != 0; break;
    case 0x2002: tcb->sack = value != 0; break;
    case 0x2004:
        if (value > 3)
            return -2;
        tcb->initial_window = value;
        break;
    case 0x2008: tcb->flags = value ? tcb->flags | tcb_flag_4 : tcb->flags & ~tcb_flag_4; break;
    case 0x2010: {
        const uint16_t segment = static_cast<uint16_t>(value);
        if (segment < 40 || segment > tcb->maxseg)
            return -2;
        tcb->maxseg = segment;
        break;
    }
    case 0x2020: tcb->flags = value ? tcb->flags | tcb_flag_in_call : tcb->flags & ~tcb_flag_in_call; break;
    default: return -2;
    }
    return 0;
}

// abort_tcp_connection: resets the host's connection and leaves the TCB closed, for tcp_connect again; a call under
// way stays so, as on the console. 0; -4 for another socket's handle or a TCB not allocated; -9 on a failed or
// listening TCB.
extern "C" int32_t tcp_abort(int32_t nh) {
    if (nh & tag_mask)
        return -4;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    const int16_t state = t_state(*tcb);
    if (state == tcp_failed || state == tcp_listen)
        return -9;
    g_tcp_boxes[handle_of(*tcb)].id.store(0, std::memory_order_release);
    if (tcb->socket.id)
        sl_net_close(tcb->socket, SL_NET_CLOSE_ABORT);
    tcb->socket = {};
    ring_clear(*tcb);
    return 0;
}

// mark_connection_closed: frees the TCB. A connection not aborted is closed in order, after what the host takes of
// the ring; a caller waiting in a call is given -5, and a call back's call is dropped. 0; -4 for another socket's
// handle or a TCB not allocated.
extern "C" int32_t tcp_delete(int32_t nh) {
    if (nh & tag_mask)
        return -4;
    Lock lock;
    Tcb* tcb = lock ? find(nh) : nullptr;
    if (!tcb)
        return -4;
    const int16_t handle = handle_of(*tcb);
    g_tcp_boxes[handle].id.store(0, std::memory_order_release);
    if (tcb->socket.id) {
        ring_flush(*tcb);
        sl_net_close(tcb->socket, 0);
    }
    tcb->socket = {};
    for (Wait* wait : {&tcb->recv, &tcb->send})
        if ((wait->flags & wait_suspended) && !(wait->flags & wait_done)) {
            wait->status = -5;
            wait->flags = static_cast<uint8_t>((wait->flags & ~wait_active) | wait_done);
        }
    ring_free(*tcb);
    tcb->allocated = false;
    ++tcb->generation;
    g_kit.freed = static_cast<uint32_t>(handle);
    sl_os_cond_broadcast(g_kit.cond);
    return 0;
}
