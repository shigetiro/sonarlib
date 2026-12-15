// SPDX-License-Identifier: GPL-3.0-or-later
// The kit's state: the stack's tables, its thread, the lock every call takes, and the helpers the calls share. One
// os mutex guards everything but the parameters, which the game sets before avetcp_init, and the counts, which are
// atomics. Net's call backs touch only the mailboxes and the queue.
#pragma once

#include <sonar/kit/avetcp/avetcp.h>
#include <sonar/kit/avetcp/layouts.h>
#include <sonar/net.h>
#include <sonar/os.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sonar::avetcp {

constexpr int32_t tcp_tag = 0;               // the console's handle tags: a TCP handle is its TCB's index,
constexpr int32_t udp_tag = 0x400;           // a UDP handle its entry's index with 0x400,
constexpr int32_t tag_mask = 0xC00;          // and the rest of the tag bits are other sockets'
constexpr uint32_t max_udp = 0x200;          // AT_SetInitParam's limits
constexpr uint32_t max_tcp = 0x400;          //
constexpr uint32_t dns_queries = 8;          // dns_init's nqueries
constexpr uint32_t dns_servers = 2;          // dns_init's nservers
constexpr int16_t dns_max_name = 0xFF;       // dns_init's max_name
constexpr int32_t udp_max_send = 0x7FE3;     // udp_send's largest datagram
constexpr size_t udp_receive_size = 0x10000; // the largest datagram the host gives
constexpr int16_t max_len = 0x7FFF;          // a record's s16 length

// A call's wait flags, the console's.
constexpr uint8_t wait_active = 1;    // the call is under way
constexpr uint8_t wait_suspended = 2; // its caller waits for it
constexpr uint8_t wait_done = 4;      // it has completed, with status
constexpr uint8_t wait_in_call = 8;   // it is being started under option 0x2020: completing does not call back

// TCB flags, the console's.
constexpr uint32_t tcb_flag_4 = 0x4;        // option 0x2008, kept
constexpr uint32_t tcb_flag_in_call = 0x40; // option 0x2020: a call completed inside itself returns its status

// tcp_stat's states, the console's.
constexpr int16_t tcp_closed = 0;
constexpr int16_t tcp_listen = 1;
constexpr int16_t tcp_syn_sent = 2;
constexpr int16_t tcp_established = 4;
constexpr int16_t tcp_close_wait = 5;
constexpr int16_t tcp_failed = -1;

// AT_SetInitParam's defaults, the console's.
constexpr sl_avetcp_transport_params default_params() {
    sl_avetcp_transport_params params{};
    params.with_ethernet = 1;
    params.with_ppp = 1;
    params.udp_socket_count = 8;
    params.tcp_socket_count = 8;
    params.tcp_buffer_size = 0x2000;
    params.thread_stack_size = 0x2000;
    params.ring_buffer_size = 0x2000;
    params.buffer_pool_size = 0;
    params.modem_ring_size = 0;
    return params;
}

// A socket's mailbox: what net's call backs check before they wake the stack's thread. Static, so a call back made
// after the kit has let the socket go reads a zero and does nothing.
struct Mailbox {
    std::atomic<uint32_t> id{0}; // the socket's or the lookup's id while the kit keeps it
};

// One of a TCB's calls, the console's wait slot.
struct Wait {
    uint8_t flags = 0;
    int16_t status = 0;
    sl_avetcp_tcp_completion fn = nullptr;
};

// A piece of a send the host has not yet taken, the last of the game's given first.
struct Piece {
    const uint8_t* data = nullptr;
    uint32_t size = 0;
};

struct Tcb {
    bool allocated = false;
    uint32_t generation = 0; // changes when the TCB is deleted, so a call waiting on it knows
    sl_net_socket socket{};  // the host's connection; zero before tcp_connect and after tcp_abort
    bool dropped = false;    // the connection's failure has completed its calls
    bool bound = false;      // tcp_bind kept local
    sl_net_addr local{};
    // Options, kept as the console's.
    uint32_t snd_bufsize = 0;
    uint32_t rcv_bufsize = 0;
    uint32_t keepidle = 0;
    uint32_t initial_window = 0;
    uint16_t maxseg = 0;
    bool ack_now = false;
    bool sack = false;
    uint32_t flags = 0;
    // The send ring: bytes the game's sends gave that the host has not taken.
    uint8_t* ring = nullptr;
    uint32_t ring_capacity = 0;
    uint32_t ring_head = 0;
    uint32_t ring_count = 0;
    Wait recv;
    Wait send;
    uint8_t* recv_buf = nullptr;
    int32_t recv_want = 0;
    Piece pieces[3];
    uint32_t piece_count = 0;
    uint32_t piece = 0; // the next piece the host takes
};

struct Udp {
    bool open = false;
    uint32_t generation = 0;
    sl_net_socket socket{};
    sl_avetcp_address remote{}; // the address it takes datagrams from and sends to; family 0 for any
    uint16_t remote_port = 0;
    sl_avetcp_address local{}; // udp_open's source address, the destination of what it receives
    uint16_t local_port = 0;
    sl_avetcp_event_fn event = nullptr;
    sl_avetcp_receive_fn receive = nullptr;
};

struct DnsQuery {
    bool active = false;
    uint32_t generation = 0;
    sl_net_lookup lookup{};
    uint32_t family = 0;
    int16_t status = 0; // 1 while looking up, 0 done, below 0 the console's error
    bool waiter = false;
    uint32_t count = 0;
    sl_net_addr results[SL_NET_LOOKUP_MAX];
};

struct Kit {
    // The kit's own set-up.
    bool set_up = false;
    bool started_net = false;
    // The stack's os objects; the mutex and the condition last from the first avetcp_init to sl_avetcp_shutdown.
    sl_os_mutex mutex{};
    sl_os_cond cond{};
    sl_os_queue queue{};
    std::atomic<uint32_t> queue_id{0}; // the queue, for net's call backs
    sl_os_thread thread{};
    std::atomic<bool> running{false};
    std::atomic<uint32_t> epoch{0}; // changes at avetcp_term, so a call waiting through it knows
    // The parameters, set before avetcp_init.
    sl_avetcp_transport_params params = default_params();
    int32_t priority = 0x10;
    // The tables, from avetcp_init to avetcp_term.
    Tcb* tcbs = nullptr;
    uint32_t tcb_count = 0;
    uint32_t freed = 0; // the console's round-robin start: the last TCB freed
    Udp* udps = nullptr;
    uint32_t udp_count = 0;
    uint8_t* udp_receive = nullptr; // a datagram the stack's thread takes, before the game's function has it
    uint8_t* udp_send = nullptr;    // a datagram udp_send gathers
    // DNS.
    int16_t dns_name_max = 0; // 0 until dns_init
    DnsQuery queries[dns_queries];
    sl_avetcp_address servers[dns_servers]{};
    // DHCP: -2 before DHCP_init, 0 after it, -1 with no answer, 3 bound.
    int16_t dhcp_state = -2;
    // The counts.
    std::atomic<uint64_t> datagrams_declined{0};
    std::atomic<uint64_t> datagrams_cut{0};
    std::atomic<uint64_t> datagrams_filtered{0};
    std::atomic<uint64_t> left_out_calls{0};
    std::atomic<uint64_t> host_errors{0};
};

extern Kit g_kit;
extern Mailbox g_tcp_boxes[max_tcp];
extern Mailbox g_udp_boxes[max_udp];
extern Mailbox g_dns_boxes[dns_queries];

// Takes the kit's lock for a call of the game's. False, with nothing held, when the stack is not running or the
// caller is not a game thread.
class Lock {
  public:
    Lock();
    ~Lock();
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    explicit operator bool() const { return held_; }

  private:
    bool held_ = false;
};

// Counts one of what a counter counts.
inline void count(std::atomic<uint64_t>& counter) { counter.fetch_add(1, std::memory_order_relaxed); }

// Wakes the stack's thread. Any thread; never blocks.
void wake();
// Net's call backs: wake the stack's thread when the mailbox still holds the socket or the lookup.
void on_ready(void* user, sl_net_socket socket, uint32_t events);
void on_lookup(void* user, sl_net_lookup lookup);
// Waits on the kit's condition, the lock held, until done() holds. -5 when avetcp_term ran meanwhile, when
// changed() says the record was let go, or when the wait fails; 0 otherwise.
template <class Done, class Changed>
int16_t wait_until(Done done, Changed changed);

// Converts between the console's addresses and the host's.
sl_net_addr to_host(const sl_avetcp_address& address, uint16_t port);
sl_avetcp_address to_console(const sl_net_addr& address);
bool is_unspecified(const sl_avetcp_address& address);

// The calls' halves the stack's thread runs, with the lock held: they read and write the host's sockets and make the
// completions.
void tcp_service(uint32_t index);
void udp_service(uint32_t index);
void dns_service(uint32_t index);
// Ends every socket and lookup at avetcp_term: TCBs aborted, a waiting call's caller given -5, lookups freed.
void tcp_end_all();
void udp_end_all();
void dns_end_all();

template <class Done, class Changed>
int16_t wait_until(Done done, Changed changed) {
    const uint32_t epoch = g_kit.epoch.load(std::memory_order_relaxed);
    while (!done()) {
        if (sl_os_cond_wait(g_kit.cond, g_kit.mutex) != SL_OK || g_kit.epoch.load(std::memory_order_relaxed) != epoch ||
            changed())
            return -5;
    }
    return 0;
}

} // namespace sonar::avetcp
