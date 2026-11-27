// SPDX-License-Identifier: GPL-3.0-or-later
// The AVE-TCP kit through the game's names, on the loopback, with core os started and the test's thread a game
// thread, as the game's main thread: the set-up calls and their codes, the stack's lifetime, TCP against a listener
// of the test's own on core's network, UDP in the receive function's two phases, DNS on numeric names and
// sonar.net.hosts, and deterministic mode, which has no network.
#include "names.h"

#include <sonar/kit/avetcp/avetcp.h>
#include <sonar/net.h>
#include <sonar/os.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

extern "C" int sl_test_avetcp_c(void);

namespace {

using namespace std::chrono_literals;

// sl_init, core os with the test's thread attached as a game thread, the kit and, unless told not to, the stack, for
// one case; all of it ended at the case's end. Each step's result is kept, so a case REQUIREs what it needs.
struct Stack {
    explicit Stack(bool start_stack = true, bool deterministic = false) {
        sl_init_desc init{};
        init.app_name = "avetcp-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        initialized = sl_init(&init) == SL_OK;
        sl_os_desc os{};
        os.deterministic = deterministic ? 1 : 0;
        started = initialized && sl_os_start(&os) == SL_OK;
        sl_os_thread_desc thread{};
        thread.name = "test-main";
        attached = started && sl_os_thread_attach(&thread, &self) == SL_OK;
        kit = attached ? sl_avetcp_init(nullptr) : SL_ERROR_NOT_INITIALIZED;
        running = start_stack && kit == SL_OK && avetcp_init() == 0;
        ok = attached && kit == SL_OK && (running || !start_stack);
    }
    ~Stack() {
        if (attached)
            (void)avetcp_term();
        sl_avetcp_shutdown();
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
        if (initialized)
            sl_shutdown();
    }
    Stack(const Stack&) = delete;
    Stack& operator=(const Stack&) = delete;

    sl_os_thread self{};
    bool initialized = false;
    bool started = false;
    bool attached = false;
    sl_result kit = SL_ERROR_NOT_INITIALIZED;
    bool running = false;
    bool ok = false;
};

// Gives up the test thread's turn for a millisecond, so the stack's thread runs.
void pause() { sl_os_thread_sleep(sl_os_ns_to_ticks(1'000'000)); }

// Waits up to `limit` for `done`, checked every millisecond, the stack's thread running meanwhile.
template <class F>
bool wait_for(F done, std::chrono::milliseconds limit = 5s) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() > end)
            return false;
        pause();
    }
    return true;
}

void pause_for(int milliseconds) {
    for (int i = 0; i < milliseconds; ++i)
        pause();
}

sl_avetcp_address v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    sl_avetcp_address out{};
    out.family = SL_AVETCP_FAMILY_IPV4;
    out.address[0] = a;
    out.address[1] = b;
    out.address[2] = c;
    out.address[3] = d;
    return out;
}

sl_avetcp_address loopback() { return v4(127, 0, 0, 1); }

sl_net_addr host_addr(const char* text, uint16_t port = 0) {
    sl_net_addr a{};
    REQUIRE_EQ(sl_net_addr_parse(text, port, &a), SL_OK);
    return a;
}

sl_net_status status(sl_net_socket socket) {
    sl_net_status s{};
    (void)sl_net_get_status(socket, &s);
    return s;
}

uint16_t port_of(sl_net_socket socket) { return status(socket).local.port; }

sl_avetcp_send_buffer piece(uint8_t* data, size_t size) {
    sl_avetcp_send_buffer out{};
    out.len = static_cast<int16_t>(size);
    out.buff = data;
    return out;
}

sl_avetcp_send_buffer piece(std::string& text) { return piece(reinterpret_cast<uint8_t*>(text.data()), text.size()); }

uint8_t pattern(size_t i) { return static_cast<uint8_t>(i * 7 + 3); }

// A listener of the test's own on 127.0.0.1, at a port the host chooses.
struct Listener {
    Listener() {
        sl_net_listen_desc desc{};
        desc.local = host_addr("127.0.0.1");
        REQUIRE_EQ(sl_net_tcp_listen(&desc, &socket), SL_OK);
        port = port_of(socket);
    }
    ~Listener() { sl_net_close(socket, 0); }
    Listener(const Listener&) = delete;
    Listener& operator=(const Listener&) = delete;

    sl_net_socket socket{};
    uint16_t port = 0;
};

// The connection the listener takes, waited for.
sl_net_socket accept_one(const Listener& listener) {
    sl_net_socket s{};
    CHECK(wait_for([&] { return sl_net_tcp_accept(listener.socket, &s, nullptr) == SL_OK && s.id != 0; }));
    return s;
}

int16_t state_of(int16_t handle) {
    int16_t state = -99;
    (void)tcp_stat(handle, &state, nullptr, nullptr, nullptr);
    return state;
}

uint32_t recvwin_of(int16_t handle) {
    uint32_t window = 0;
    (void)tcp_stat(handle, nullptr, nullptr, nullptr, &window);
    return window;
}

// A TCB connected to the listener, ESTABLISHED, and the test's end of the connection.
struct Connection {
    int16_t handle = -1;
    sl_net_socket server{};
};

Connection connect_tcb(const Listener& listener) {
    Connection c;
    c.handle = tcp_create();
    REQUIRE(c.handle >= 0);
    sl_avetcp_address to = loopback();
    REQUIRE_EQ(tcp_connect(c.handle, &to, listener.port, nullptr), int16_t{0});
    c.server = accept_one(listener);
    REQUIRE(c.server.id != 0);
    REQUIRE(wait_for([&] { return state_of(c.handle) == 4; }));
    return c;
}

// Reads `size` bytes from the test's end of a connection, waiting for them.
std::string read_exactly(sl_net_socket socket, size_t size) {
    std::string out;
    char chunk[0x10000];
    (void)wait_for([&] {
        size_t got = 0;
        while (out.size() < size &&
               sl_net_receive(socket, chunk, std::min(sizeof chunk, size - out.size()), &got) == SL_OK && got)
            out.append(chunk, got);
        return out.size() >= size;
    });
    return out;
}

void send_text(sl_net_socket socket, const std::string& text) {
    size_t sent = 0;
    CHECK_EQ(sl_net_send(socket, text.data(), text.size(), &sent), SL_OK);
    CHECK_EQ(sent, text.size());
}

// Whether the test's end of a connection has seen the peer's end, a finish or a reset.
bool peer_ended(sl_net_socket socket) {
    char byte;
    size_t got = 0;
    (void)sl_net_receive(socket, &byte, 1, &got);
    const sl_net_state state = status(socket).state;
    return state == SL_NET_STATE_FINISHED || state == SL_NET_STATE_FAILED;
}

// A completion function's calls, made on the stack's thread.
struct Completion {
    std::atomic<int> calls{0};
    std::atomic<int> status{0};
    std::atomic<int> handle{-1};
    void reset() {
        calls = 0;
        status = 0;
        handle = -1;
    }
};

Completion g_send;
Completion g_recv;

void on_send(int16_t status, int16_t handle) {
    g_send.status = status;
    g_send.handle = handle;
    ++g_send.calls;
}

void on_recv(int16_t status, int16_t handle) {
    g_recv.status = status;
    g_recv.handle = handle;
    ++g_recv.calls;
}

// A receive's call back that asks for another receive inside itself.
std::atomic<int> g_nested{0};
uint8_t g_nested_buf[16];

void on_recv_nested(int16_t status, int16_t handle) {
    g_nested = tcp_receive(handle, on_recv, int32_t{16}, g_nested_buf);
    on_recv(status, handle);
}

// A second game thread, above the test's, that blocks in a call until something ends it.
struct Blocked {
    int16_t handle = -1;
    std::atomic<bool> entered{false};
    std::atomic<int> result{1000};
    uint8_t buffer[16]{};
};

void* blocked_receive(void* arg) {
    auto* blocked = static_cast<Blocked*>(arg);
    blocked->entered = true;
    blocked->result = tcp_receive(blocked->handle, nullptr, int32_t{16}, blocked->buffer);
    return nullptr;
}

sl_os_thread start_blocked(Blocked& blocked) {
    sl_os_thread_desc desc{};
    desc.entry = blocked_receive;
    desc.arg = &blocked;
    desc.priority = 1;
    desc.name = "test-blocked";
    const sl_os_thread thread = sl_os_thread_create(&desc);
    REQUIRE(thread.id != 0);
    REQUIRE_EQ(sl_os_thread_start(thread), SL_OK);
    REQUIRE(wait_for([&] { return blocked.entered.load(); }));
    pause_for(20); // it runs ahead of the test's thread, so it waits in the call by now
    return thread;
}

// What a UDP socket's receive function was given, by the socket's index.
struct UdpLog {
    std::atomic<int> firsts{0};
    std::atomic<int> seconds{0};
    int16_t socket = 0;
    int16_t first_len = 0;
    bool first_buf_null = false;
    sl_avetcp_address src{};
    sl_avetcp_address dst{};
    uint16_t port = 0;
    int16_t second_len = 0;
    int16_t take = 0x7FFF; // the most the function takes
    bool decline = false;
    uint8_t bytes[0x8000]{};
    void reset() {
        firsts = 0;
        seconds = 0;
        take = 0x7FFF;
        decline = false;
    }
};

UdpLog g_udp[8];

int16_t on_datagram(int16_t mode, sl_avetcp_receive_prefix* record) {
    UdpLog& log = g_udp[record->socket & 7];
    if (mode == 0) {
        const auto* datagram = reinterpret_cast<const sl_avetcp_udp_datagram*>(record);
        log.socket = record->socket;
        log.first_len = record->len;
        log.first_buf_null = record->buf == nullptr;
        log.src = datagram->src;
        log.dst = datagram->dst;
        log.port = datagram->port;
        if (log.decline) {
            ++log.firsts;
            return 1;
        }
        record->buf = log.bytes;
        if (record->len > log.take)
            record->len = log.take;
        ++log.firsts;
        return 0;
    }
    log.second_len = record->len;
    ++log.seconds;
    return 0;
}

std::atomic<int> g_event_calls{0};
std::atomic<int> g_event_handle{0};
std::atomic<int> g_event_code{0};

void on_event(int16_t handle, int16_t event) {
    g_event_handle = handle;
    g_event_code = event;
    ++g_event_calls;
}

sl_net_socket udp_peer() {
    sl_net_udp_desc desc{};
    desc.local = host_addr("127.0.0.1");
    sl_net_socket s{};
    REQUIRE_EQ(sl_net_udp_open(&desc, &s), SL_OK);
    return s;
}

// A datagram a peer socket receives, waited for, and its sender.
std::string receive_datagram(sl_net_socket socket, sl_net_addr* from) {
    std::string out;
    std::vector<char> buffer(0x10000);
    CHECK(wait_for([&] {
        sl_net_addr sender{};
        size_t got = 0;
        if (sl_net_receive_from(socket, buffer.data(), buffer.size(), &got, &sender) != SL_OK ||
            sender.family == SL_NET_ANY)
            return false;
        out.assign(buffer.data(), got);
        if (from)
            *from = sender;
        return true;
    }));
    return out;
}

void send_datagram(sl_net_socket from, uint16_t port, const std::string& data) {
    const sl_net_addr to = host_addr("127.0.0.1", port);
    CHECK_EQ(sl_net_send_to(from, &to, data.data(), data.size()), SL_OK);
}

sl_avetcp_stats stats() {
    sl_avetcp_stats out{};
    CHECK_EQ(sl_avetcp_get_stats(&out), SL_OK);
    return out;
}

// Polls a query until its lookup is done.
int16_t poll_query(int16_t query, sl_avetcp_address* out, int16_t* len, uintptr_t mode = UINTPTR_MAX) {
    const int16_t capacity = *len;
    int16_t result = -1;
    (void)wait_for([&] {
        *len = capacity;
        result = dns_get_addr(query, out, len, nullptr, nullptr, mode);
        return result != -1;
    });
    return result;
}

bool same_bytes(const sl_avetcp_address& a, const sl_avetcp_address& b) {
    return a.family == b.family && std::memcmp(a.address, b.address, sizeof a.address) == 0;
}

} // namespace

TEST_CASE("kit avetcp: the header compiles as C") { CHECK_EQ(sl_test_avetcp_c(), 0); }

TEST_CASE("kit avetcp: sl_avetcp_init starts the network it needs, and its shutdown stops it") {
    CHECK_EQ(sl_avetcp_init(nullptr), SL_ERROR_NOT_INITIALIZED); // before sl_init: the network cannot start
    CHECK_EQ(sl_avetcp_get_stats(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_avetcp_shutdown(); // safe before sl_avetcp_init
    {
        Stack stack(false);
        REQUIRE(stack.ok);
        CHECK(sl_net_is_initialized() != 0);
        CHECK_EQ(sl_avetcp_init(nullptr), SL_ERROR_ALREADY_INITIALIZED);
        sl_avetcp_shutdown();
        CHECK(sl_net_is_initialized() == 0); // the kit started it
        CHECK_EQ(avetcp_init(), int16_t{-1});
        sl_avetcp_shutdown();

        // A desc of a size the kit does not know.
        sl_avetcp_desc bad{};
        bad.struct_size = 3;
        CHECK_EQ(sl_avetcp_init(&bad), SL_ERROR_INVALID_ARGUMENT);

        // A network the port started stays the port's.
        REQUIRE_EQ(sl_net_init(nullptr), SL_OK);
        sl_avetcp_desc desc{};
        REQUIRE_EQ(sl_avetcp_init(&desc), SL_OK);
        sl_avetcp_shutdown();
        CHECK(sl_net_is_initialized() != 0);
        sl_net_shutdown();
        CHECK_EQ(sl_avetcp_init(nullptr), SL_OK); // for the Stack's end
    }
}

TEST_CASE("kit avetcp: the set-up calls check and return as the console's") {
    Stack stack(false);
    REQUIRE(stack.ok);

    // The defaults and the console's sum.
    sl_avetcp_transport_params params{};
    CHECK_EQ(AT_GetInitParam(&params), int32_t{195784});
    CHECK_EQ(params.with_ethernet, int16_t{1});
    CHECK_EQ(params.with_ppp, int16_t{1});
    CHECK_EQ(params.udp_socket_count, uint16_t{8});
    CHECK_EQ(params.tcp_socket_count, uint16_t{8});
    CHECK_EQ(params.tcp_buffer_size, int32_t{0x2000});
    CHECK_EQ(params.thread_stack_size, int32_t{0x2000});
    CHECK_EQ(params.ring_buffer_size, int32_t{0x2000});
    CHECK_EQ(AT_GetInitParam(nullptr), int32_t{195784});

    // AT_SetInitParam's limits keep nothing.
    CHECK_EQ(AT_SetInitParam(nullptr), int32_t{-1});
    sl_avetcp_transport_params bad = params;
    bad.udp_socket_count = 0x201;
    CHECK_EQ(AT_SetInitParam(&bad), int32_t{-1});
    bad = params;
    bad.tcp_socket_count = 0x401;
    CHECK_EQ(AT_SetInitParam(&bad), int32_t{-1});
    bad = params;
    bad.tcp_buffer_size = 0x3FF;
    CHECK_EQ(AT_SetInitParam(&bad), int32_t{-1});
    bad.tcp_buffer_size = 0x10000;
    CHECK_EQ(AT_SetInitParam(&bad), int32_t{-1});
    CHECK_EQ(AT_GetInitParam(nullptr), int32_t{195784});

    // 2 UDP sockets, 2 TCBs of 0x400 and no PPP: 2 * 0x44 + 2 * 0x544 + 0x2000, and 3 threads' stacks and 4 buffers.
    sl_avetcp_transport_params small = params;
    small.with_ppp = 0;
    small.udp_socket_count = 2;
    small.tcp_socket_count = 2;
    small.tcp_buffer_size = 0x400;
    CHECK_EQ(AT_SetInitParam(&small), int32_t{42168});
    CHECK_EQ(AT_GetInitParam(nullptr), int32_t{42168});
    CHECK_EQ(AT_SetWorkArea(nullptr, 42167), int32_t{-1});
    CHECK_EQ(AT_SetWorkArea(nullptr, -1), int32_t{-1});
    CHECK_EQ(AT_SetWorkArea(nullptr, 42168), int32_t{0});

    CHECK_EQ(NetSetDefaultThreadPriority(0x20), int32_t{-1});
    CHECK_EQ(NetSetDefaultThreadPriority(-1), int32_t{-1});
    CHECK_EQ(NetSetDefaultThreadPriority(0x1F), int32_t{0});
    CHECK_EQ(NetSetDefaultThreadPriority(0x10), int32_t{0});
    CHECK_EQ(AT_SetEtherNegoMode(5), int32_t{-1});
    CHECK_EQ(AT_SetEtherNegoMode(-1), int32_t{-1});
    CHECK_EQ(AT_SetEtherNegoMode(0), int32_t{0});
    CHECK_EQ(AT_SetEtherNegoMode(4), int32_t{0});

    arp_start();
    CHECK_EQ(arp_term(), int32_t{0});
    CHECK_EQ(dix_init(), int16_t{0});
    dix_term();
    CHECK_EQ(init_loopback(), int16_t{0});
    CHECK_EQ(loopback_shutdown(), int32_t{0});
    CHECK_EQ(route4_add(0, 0, 0), int32_t{0});
    CHECK_EQ(route4_del(0, 0, 0), int32_t{0});
    CHECK_EQ(exi_read_status_byte(), uint32_t{0});
    CHECK_EQ(NetStringLength(""), uint32_t{0});

    // The interface: checked, and the host's already.
    sl_avetcp_if_config config{};
    CHECK_EQ(if_config(-1, &config), int16_t{-2});
    CHECK_EQ(if_config(0, nullptr), int16_t{-2});
    config.family = 4;
    CHECK_EQ(if_config(0, &config), int16_t{0});
    config.family = 6;
    config.ipv6.prefix_len = 0x80;
    CHECK_EQ(if_config(0, &config), int16_t{0});
    config.ipv6.prefix_len = 0x81;
    CHECK_EQ(if_config(0, &config), int16_t{-2});
    config.ipv6.prefix_len = -1;
    CHECK_EQ(if_config(0, &config), int16_t{-2});
    config.family = 5;
    CHECK_EQ(if_config(0, &config), int16_t{-2});
    CHECK_EQ(if_down(-1, 0), int16_t{-2});
    CHECK_EQ(if_down(0, 0), int16_t{0});
    CHECK_EQ(if_down(0, 4), int16_t{0});
    CHECK_EQ(if_down(0, 6), int16_t{0});
    CHECK_EQ(if_down(0, 5), int16_t{-2});

    // The link: up when the host has an address of its own.
    sl_net_addr own{};
    const bool has_v4 = sl_net_local_address(SL_NET_IPV4, &own) == SL_OK;
    const sl_net_addr own_v4 = own;
    const bool has_v6 = sl_net_local_address(SL_NET_IPV6, &own) == SL_OK;
    CHECK_EQ(query_link_status(), static_cast<int16_t>(has_v4 || has_v6 ? 1 : 0));

    // DHCP: the host's own address as the lease's.
    int32_t address = 0;
    int32_t netmask = 0;
    int32_t broadcast = 0;
    int32_t router = 7;
    CHECK_EQ(get_task_count(), int32_t{-2});
    CHECK_EQ(DHCP_get_gateway(nullptr, &router), int16_t{-1});
    CHECK_EQ(dhcp_discover_and_request(0, 0, 0, nullptr, &address, &netmask, &broadcast, 0), int16_t{-1});
    CHECK_EQ(DHCP_init(-1), int16_t{-1});
    CHECK_EQ(DHCP_init(0), int16_t{0});
    CHECK_EQ(get_task_count(), int32_t{0});
    char empty[] = "";
    char name[] = "pso-gc-0123456789012345678901";        // 29 bytes
    char longest[] = "0123456789012345678901234567890";   // 31
    char too_long[] = "01234567890123456789012345678901"; // 32
    CHECK_EQ(DHCP_hostname(nullptr), int16_t{-1});
    CHECK_EQ(DHCP_hostname(empty), int16_t{-1});
    CHECK_EQ(DHCP_hostname(name), int16_t{0});
    CHECK_EQ(DHCP_hostname(longest), int16_t{0});
    CHECK_EQ(DHCP_hostname(too_long), int16_t{-1});
    CHECK_EQ(dhcp_discover_and_request(0, 0, 0, nullptr, nullptr, &netmask, &broadcast, 0), int16_t{-1});
    const int16_t leased = dhcp_discover_and_request(0, 0, 0, nullptr, &address, &netmask, &broadcast, 0);
    if (has_v4) {
        CHECK_EQ(leased, int16_t{0});
        CHECK(std::memcmp(&address, own_v4.bytes, 4) == 0);
        CHECK_EQ(netmask, int32_t{-1});
        CHECK_EQ(broadcast, address);
        CHECK_EQ(get_task_count(), int32_t{3});
        CHECK_EQ(DHCP_get_gateway(nullptr, &router), int16_t{0});
        CHECK_EQ(router, int32_t{0});
        char domain[8] = "x";
        int32_t dns1 = 7;
        int32_t dns2 = 7;
        CHECK_EQ(DHCP_get_dns(nullptr, domain, &dns1, &dns2), int16_t{0});
        CHECK_EQ(domain[0], '\0');
        CHECK_EQ(dns1, int32_t{0});
        CHECK_EQ(dns2, int32_t{0});
        int32_t lease = 0;
        int32_t renew = 0;
        int32_t rebind = 0;
        CHECK_EQ(dhcp_get_lease_times(&lease, &renew, &rebind), int16_t{0});
        CHECK_EQ(lease, int32_t{-1});
        CHECK_EQ(renew, int32_t{-1});
        CHECK_EQ(rebind, int32_t{-1});
        CHECK_EQ(dhcp_discover_and_request(0, 0, 0, nullptr, &address, &netmask, &broadcast, 0), int16_t{-1});
    } else {
        CHECK_EQ(leased, int16_t{1});
        CHECK_EQ(get_task_count(), int32_t{-1});
        CHECK_EQ(DHCP_get_gateway(nullptr, &router), int16_t{-1});
    }
    CHECK_EQ(DHCP_release(0, 0, 0), int32_t{0});
    CHECK_EQ(get_task_count(), int32_t{0});
    CHECK_EQ(dhcp_get_lease_times(nullptr, nullptr, nullptr), int16_t{-1});
    dhcp_stop();

    // PPP, left out and counted.
    const uint64_t left_out = stats().left_out_calls;
    sl_avetcp_link_status link{};
    link.link_up = 1;
    link.addr_local = 7;
    CHECK_EQ(ppp_init(), int16_t{-1});
    CHECK_EQ(ppp_term(), int32_t{0});
    CHECK_EQ(ppp_start(nullptr), int32_t{-1});
    CHECK_EQ(ppp_stop(nullptr), int32_t{0});
    CHECK_EQ(ppp_stat(&link), int16_t{0});
    CHECK_EQ(link.link_up, int16_t{0});
    CHECK_EQ(link.addr_local, uint32_t{0});
    CHECK_EQ(ppp_get_opt(0, 0), int32_t{0});
    CHECK(ppp_set_modem_property(nullptr) != nullptr);
    CHECK_EQ(stats().left_out_calls, left_out + 7);
}

TEST_CASE("kit avetcp: avetcp_init starts the stack on a game thread alone, and avetcp_term ends it") {
    Stack stack(false);
    REQUIRE(stack.ok);
    // Not running: every call that needs the stack fails as the console's did.
    CHECK_EQ(tcp_create(), int16_t{-0x103});
    CHECK_EQ(udp_open(nullptr, 0, nullptr, 0, nullptr, on_datagram), int16_t{-0x104});
    CHECK_EQ(dns_init(), int16_t{-1});
    char name[] = "x";
    CHECK_EQ(dns_open_addr(name, 1, 0), int16_t{-2}); // no names before dns_init
    CHECK_EQ(avetcp_term(), int32_t{0});

    // Not from a thread outside the model.
    int16_t outside = 0;
    std::thread([&] { outside = avetcp_init(); }).join();
    CHECK_EQ(outside, int16_t{-1});

    REQUIRE_EQ(avetcp_init(), int16_t{0});
    CHECK_EQ(tcp_create(), int16_t{0});
    CHECK_EQ(tcp_create(), int16_t{1});
    // Round robin from the last freed.
    CHECK_EQ(tcp_delete(0), int32_t{0});
    CHECK_EQ(tcp_create(), int16_t{2});
    int16_t made = 0;
    int16_t last = 0;
    for (int16_t h; (h = tcp_create()) >= 0; ++made)
        last = h;
    CHECK_EQ(made, int16_t{6}); // 3 to 7, then 0
    CHECK_EQ(last, int16_t{0});
    CHECK_EQ(tcp_create(), int16_t{-0x103});
    // Not from a thread outside the model.
    int32_t outside_stat = 0;
    std::thread([&] { outside_stat = tcp_stat(0, nullptr, nullptr, nullptr, nullptr); }).join();
    CHECK_EQ(outside_stat, int32_t{-4});

    // avetcp_init again ends the stack and starts it with the parameters set since.
    sl_avetcp_transport_params params{};
    (void)AT_GetInitParam(&params);
    params.tcp_socket_count = 2;
    REQUIRE(AT_SetInitParam(&params) > 0);
    REQUIRE_EQ(avetcp_init(), int16_t{0});
    CHECK_EQ(tcp_create(), int16_t{0});
    CHECK_EQ(tcp_create(), int16_t{1});
    CHECK_EQ(tcp_create(), int16_t{-0x103});

    CHECK_EQ(avetcp_term(), int32_t{0});
    CHECK_EQ(tcp_create(), int16_t{-0x103});
    CHECK_EQ(tcp_stat(0, nullptr, nullptr, nullptr, nullptr), int32_t{-4});
    CHECK_EQ(avetcp_term(), int32_t{0});
    REQUIRE_EQ(avetcp_init(), int16_t{0});
    CHECK_EQ(tcp_create(), int16_t{0});
}

TEST_CASE("kit avetcp: TCP calls check their arguments in the console's order") {
    Stack stack;
    REQUIRE(stack.ok);
    const int16_t h = tcp_create();
    REQUIRE_EQ(h, int16_t{0});
    sl_avetcp_address other_family = loopback();
    other_family.family = 5;
    sl_avetcp_address to = loopback();

    // tcp_bind.
    CHECK_EQ(tcp_bind(0x400, nullptr, 0), int32_t{-4});
    CHECK_EQ(tcp_bind(7, nullptr, 0), int32_t{-4}); // not allocated
    CHECK_EQ(tcp_bind(h, &other_family, 0), int32_t{-6});
    CHECK_EQ(tcp_bind(h, nullptr, 0), int32_t{0});
    CHECK_EQ(tcp_bind(h, nullptr, 0), int32_t{-3}); // bound already
    const int16_t a = tcp_create();
    const int16_t b = tcp_create();
    const int16_t c = tcp_create();
    const int16_t d = tcp_create();
    sl_avetcp_address any{};
    sl_avetcp_address second = v4(127, 0, 0, 2);
    CHECK_EQ(tcp_bind(a, &to, 40000), int32_t{0});
    CHECK_EQ(tcp_bind(b, &any, 40000), int32_t{-3}); // the any address and a bound one
    CHECK_EQ(tcp_bind(c, &second, 40000), int32_t{0});
    CHECK_EQ(tcp_bind(d, &to, 40000), int32_t{-3});
    CHECK_EQ(tcp_bind(d, &to, 40001), int32_t{0});
    for (int16_t t : {a, b, c, d})
        CHECK_EQ(tcp_delete(t), int32_t{0});

    // tcp_connect: the address before the handle.
    sl_avetcp_ip_option option{};
    option.family = SL_AVETCP_FAMILY_IPV6;
    CHECK_EQ(tcp_connect(0x400, &to, 80, nullptr), int16_t{-4});
    CHECK_EQ(tcp_connect(7, nullptr, 80, nullptr), int16_t{-2});
    CHECK_EQ(tcp_connect(h, &any, 80, nullptr), int16_t{-2});
    CHECK_EQ(tcp_connect(h, &to, 80, &option), int16_t{-2});
    CHECK_EQ(tcp_connect(h, &other_family, 80, nullptr), int16_t{-2});
    CHECK_EQ(tcp_connect(7, &to, 80, nullptr), int16_t{-4});

    // tcp_send.
    std::string text = "x";
    sl_avetcp_send_buffer pieces[4] = {piece(text), piece(text), piece(text), piece(text)};
    CHECK_EQ(tcp_send(h, nullptr, 4, pieces), int16_t{-2});
    CHECK_EQ(tcp_send(0x400, nullptr, 1, pieces), int16_t{-4});
    CHECK_EQ(tcp_send(7, nullptr, 1, pieces), int16_t{-4});
    sl_avetcp_send_buffer none[1] = {piece(text)};
    none[0].len = 0;
    CHECK_EQ(tcp_send(h, nullptr, 1, none), int16_t{-2});
    none[0].len = -1;
    CHECK_EQ(tcp_send(h, nullptr, 1, none), int16_t{-2});
    CHECK_EQ(tcp_send(h, nullptr, 1, pieces), int16_t{-4}); // no connection

    // tcp_receive.
    uint8_t buffer[16];
    CHECK_EQ(tcp_receive(0x400, nullptr, 16, buffer), int16_t{-4});
    CHECK_EQ(tcp_receive(7, nullptr, 16, buffer), int16_t{-4});

    // tcp_stat.
    int16_t state = -99;
    int16_t backlog = -99;
    uint32_t sendwin = 0;
    uint32_t recvwin = 7;
    CHECK_EQ(tcp_stat(0x400, &state, &backlog, &sendwin, &recvwin), int32_t{-4});
    CHECK_EQ(tcp_stat(7, &state, &backlog, &sendwin, &recvwin), int32_t{-4});
    CHECK_EQ(tcp_stat(h, &state, &backlog, &sendwin, &recvwin), int32_t{0});
    CHECK_EQ(state, int16_t{0});
    CHECK_EQ(backlog, int16_t{0});
    CHECK_EQ(sendwin, uint32_t{0x2000});
    CHECK_EQ(recvwin, uint32_t{0});
    CHECK_EQ(tcp_stat(h, nullptr, nullptr, nullptr, nullptr), int32_t{0});

    // tcp_get_opt, which sets them.
    uint32_t value = 0x1000;
    CHECK_EQ(tcp_get_opt(0x400, 0x1001, &value), int16_t{-2});
    CHECK_EQ(tcp_get_opt(h, 0x1001, nullptr), int16_t{-2});
    CHECK_EQ(tcp_get_opt(7, 0x1001, &value), int16_t{-4});
    CHECK_EQ(tcp_get_opt(h, 0x1234, &value), int16_t{-2});
    CHECK_EQ(tcp_get_opt(h, 0x1001, &value), int16_t{0});
    CHECK_EQ(tcp_stat(h, nullptr, nullptr, &sendwin, nullptr), int32_t{0});
    CHECK_EQ(sendwin, uint32_t{0x1000});
    value = 0x2001;
    CHECK_EQ(tcp_get_opt(h, 0x1001, &value), int16_t{-2});
    CHECK_EQ(tcp_get_opt(h, 0x1002, &value), int16_t{-2});
    value = 4;
    CHECK_EQ(tcp_get_opt(h, 0x2004, &value), int16_t{-2});
    value = 3;
    CHECK_EQ(tcp_get_opt(h, 0x2004, &value), int16_t{0});
    value = 39;
    CHECK_EQ(tcp_get_opt(h, 0x2010, &value), int16_t{-2});
    value = 0x8000;
    CHECK_EQ(tcp_get_opt(h, 0x2010, &value), int16_t{-2});
    value = 1460;
    CHECK_EQ(tcp_get_opt(h, 0x2010, &value), int16_t{0});
    value = 1461;
    CHECK_EQ(tcp_get_opt(h, 0x2010, &value), int16_t{-2}); // above the segment kept
    value = 1;
    for (int16_t type : {int16_t{0x8}, int16_t{0x2001}, int16_t{0x2002}, int16_t{0x2008}, int16_t{0x2020}})
        CHECK_EQ(tcp_get_opt(h, type, &value), int16_t{0});

    // tcp_abort and tcp_delete.
    CHECK_EQ(tcp_abort(0x400), int32_t{-4});
    CHECK_EQ(tcp_abort(7), int32_t{-4});
    CHECK_EQ(tcp_abort(h), int32_t{0});
    CHECK_EQ(tcp_delete(0x400), int32_t{-4});
    CHECK_EQ(tcp_delete(7), int32_t{-4});
    CHECK_EQ(tcp_delete(h), int32_t{0});
    CHECK_EQ(tcp_delete(h), int32_t{-4});
    CHECK_EQ(tcp_stat(h, nullptr, nullptr, nullptr, nullptr), int32_t{-4});
}

TEST_CASE("kit avetcp: a TCB connects to a listener; one to a port nothing listens on fails") {
    Stack stack;
    REQUIRE(stack.ok);
    Listener listener;
    const Connection c = connect_tcb(listener);
    sl_avetcp_address to = loopback();
    CHECK_EQ(tcp_connect(c.handle, &to, listener.port, nullptr), int16_t{-9});
    CHECK_EQ(tcp_bind(c.handle, nullptr, 0), int32_t{-9});
    CHECK(std::memcmp(status(c.server).remote.bytes, to.address, 4) == 0);

    // From the address tcp_bind kept.
    const int16_t bound = tcp_create();
    REQUIRE(bound >= 0);
    CHECK_EQ(tcp_bind(bound, &to, 0), int32_t{0});
    CHECK_EQ(tcp_connect(bound, &to, listener.port, nullptr), int16_t{0});
    CHECK(accept_one(listener).id != 0);
    CHECK(wait_for([&] { return state_of(bound) == 4; }));

    // Refused: a port the host gave a listener, closed again.
    uint16_t closed_port = 0;
    {
        Listener gone;
        closed_port = gone.port;
    }
    const int16_t refused = tcp_create();
    REQUIRE(refused >= 0);
    CHECK_EQ(tcp_connect(refused, &to, closed_port, nullptr), int16_t{0});
    CHECK(wait_for([&] { return state_of(refused) == -1; }));
    uint8_t buffer[16];
    CHECK_EQ(tcp_receive(refused, nullptr, 16, buffer), int16_t{-11});
    std::string text = "x";
    sl_avetcp_send_buffer one = piece(text);
    CHECK_EQ(tcp_send(refused, nullptr, 1, &one), int16_t{-9});
    CHECK_EQ(tcp_abort(refused), int32_t{-9});
    CHECK_EQ(tcp_delete(refused), int32_t{0});
}

TEST_CASE("kit avetcp: sends complete in the call, or from the stack's thread when the host has room") {
    Stack stack;
    REQUIRE(stack.ok);
    Listener listener;
    const Connection c = connect_tcb(listener);

    // In the call, the call back made inside it.
    std::string hello = "hello";
    sl_avetcp_send_buffer one = piece(hello);
    g_send.reset();
    CHECK_EQ(tcp_send(c.handle, on_send, 1, &one), int16_t{-1});
    CHECK_EQ(g_send.calls.load(), 1);
    CHECK_EQ(g_send.status.load(), 0);
    CHECK_EQ(g_send.handle.load(), int{c.handle});
    CHECK_EQ(read_exactly(c.server, 5), std::string("hello"));

    // The last piece given goes first; with no function the call returns the status.
    std::string a = "a";
    std::string b = "b";
    std::string cc = "c";
    sl_avetcp_send_buffer three[3] = {piece(cc), piece(b), piece(a)};
    CHECK_EQ(tcp_send(c.handle, nullptr, 3, three), int16_t{0});
    CHECK_EQ(read_exactly(c.server, 3), std::string("abc"));

    // Under 0x2020 a send completed in the call returns its status and makes no call back.
    uint32_t on = 1;
    REQUIRE_EQ(tcp_get_opt(c.handle, 0x2020, &on), int16_t{0});
    g_send.reset();
    CHECK_EQ(tcp_send(c.handle, on_send, 1, &one), int16_t{0});
    CHECK_EQ(g_send.calls.load(), 0);
    CHECK_EQ(read_exactly(c.server, 5), std::string("hello"));
    uint32_t off = 0;
    REQUIRE_EQ(tcp_get_opt(c.handle, 0x2020, &off), int16_t{0});

    // Sends of three 0x7FFF pieces until one waits for room, then the test's end reads: the call back comes.
    std::vector<uint8_t> chunk(0x7FFF);
    for (size_t i = 0; i < chunk.size(); ++i)
        chunk[i] = pattern(i);
    sl_avetcp_send_buffer big[3] = {piece(chunk.data(), chunk.size()), piece(chunk.data(), chunk.size()),
                                    piece(chunk.data(), chunk.size())};
    g_send.reset();
    int sends = 0;
    bool waiting = false;
    for (; sends < 2000 && !waiting; ++sends) {
        const int before = g_send.calls.load();
        REQUIRE_EQ(tcp_send(c.handle, on_send, 3, big), int16_t{-1});
        waiting = g_send.calls.load() == before;
    }
    REQUIRE(waiting);
    CHECK_EQ(tcp_send(c.handle, on_send, 1, &one), int16_t{-9}); // a send under way
    uint32_t sendwin = 0x10000;
    CHECK_EQ(tcp_stat(c.handle, nullptr, nullptr, &sendwin, nullptr), int32_t{0});
    CHECK(sendwin <= 0x2000u);
    const size_t total = static_cast<size_t>(sends) * 3 * chunk.size();
    const std::string got = read_exactly(c.server, total);
    REQUIRE_EQ(got.size(), total);
    bool intact = true;
    for (size_t i = 0; i < total && intact; ++i)
        intact = static_cast<uint8_t>(got[i]) == pattern(i % chunk.size());
    CHECK(intact);
    CHECK(wait_for([&] { return g_send.calls.load() == sends; }));
    CHECK_EQ(g_send.status.load(), 0);
}

TEST_CASE("kit avetcp: a send with no function waits for room while the stack's thread runs") {
    Stack stack;
    REQUIRE(stack.ok);
    Listener listener;
    const Connection c = connect_tcb(listener);
    std::vector<uint8_t> chunk(0x7FFF);
    for (size_t i = 0; i < chunk.size(); ++i)
        chunk[i] = pattern(i);
    constexpr int sends = 342; // about 32 MiB, more than the loopback's buffers hold
    const size_t total = sends * 3 * chunk.size();
    std::atomic<bool> draining{false};
    std::atomic<bool> drained{false};
    std::atomic<size_t> read{0};
    std::atomic<bool> intact{true};
    std::thread drain([&] {
        std::this_thread::sleep_for(300ms);
        draining = true;
        std::vector<uint8_t> buffer(0x10000);
        size_t offset = 0;
        const auto end = std::chrono::steady_clock::now() + 20s;
        while (offset < total && std::chrono::steady_clock::now() < end) {
            size_t got = 0;
            if (sl_net_receive(c.server, buffer.data(), buffer.size(), &got) != SL_OK)
                break;
            for (size_t i = 0; i < got; ++i)
                if (buffer[i] != pattern((offset + i) % 0x7FFF))
                    intact = false;
            offset += got;
            if (!got)
                std::this_thread::sleep_for(1ms);
        }
        read = offset;
        drained = true;
    });
    int16_t result = 0;
    for (int i = 0; i < sends && result == 0; ++i) {
        sl_avetcp_send_buffer big[3] = {piece(chunk.data(), chunk.size()), piece(chunk.data(), chunk.size()),
                                        piece(chunk.data(), chunk.size())};
        result = tcp_send(c.handle, nullptr, 3, big);
    }
    const bool waited = draining.load(); // the last send returned after the test's end began reading
    CHECK(wait_for([&] { return drained.load(); }, 30s));
    drain.join();
    CHECK_EQ(result, int16_t{0});
    CHECK(waited);
    CHECK_EQ(read.load(), total);
    CHECK(intact.load());
}

TEST_CASE("kit avetcp: receives complete in the call, from the stack's thread, at the end and at a reset") {
    Stack stack;
    REQUIRE(stack.ok);
    Listener listener;
    const Connection c = connect_tcb(listener);
    uint8_t buffer[64];

    // In the call, with what the host has.
    send_text(c.server, "data1");
    CHECK(wait_for([&] { return recvwin_of(c.handle) >= 5; }));
    CHECK_EQ(tcp_receive(c.handle, nullptr, 64, buffer), int16_t{5});
    CHECK(std::memcmp(buffer, "data1", 5) == 0);

    // At most the length asked for, and at most the receive buffer.
    send_text(c.server, "0123456789");
    CHECK(wait_for([&] { return recvwin_of(c.handle) >= 10; }));
    CHECK_EQ(tcp_receive(c.handle, nullptr, 4, buffer), int16_t{4});
    CHECK(std::memcmp(buffer, "0123", 4) == 0);
    uint32_t window = 2;
    REQUIRE_EQ(tcp_get_opt(c.handle, 0x1002, &window), int16_t{0});
    CHECK_EQ(recvwin_of(c.handle), uint32_t{2});
    CHECK_EQ(tcp_receive(c.handle, nullptr, 64, buffer), int16_t{2});
    CHECK(std::memcmp(buffer, "45", 2) == 0);
    window = 0x2000;
    REQUIRE_EQ(tcp_get_opt(c.handle, 0x1002, &window), int16_t{0});
    CHECK_EQ(tcp_receive(c.handle, nullptr, 64, buffer), int16_t{4});
    CHECK(std::memcmp(buffer, "6789", 4) == 0);

    // A call back's receive waits for the data, then is called on the stack's thread.
    g_recv.reset();
    CHECK_EQ(tcp_receive(c.handle, on_recv, 64, buffer), int16_t{-1});
    CHECK_EQ(tcp_receive(c.handle, on_recv, 64, buffer), int16_t{-9}); // a receive under way
    pause_for(5);
    CHECK_EQ(g_recv.calls.load(), 0);
    send_text(c.server, "later");
    CHECK(wait_for([&] { return g_recv.calls.load() == 1; }));
    CHECK_EQ(g_recv.status.load(), 5);
    CHECK_EQ(g_recv.handle.load(), int{c.handle});
    CHECK(std::memcmp(buffer, "later", 5) == 0);

    // With the data there, the call back is made inside the call.
    send_text(c.server, "now");
    CHECK(wait_for([&] { return recvwin_of(c.handle) >= 3; }));
    g_recv.reset();
    CHECK_EQ(tcp_receive(c.handle, on_recv, 64, buffer), int16_t{-1});
    CHECK_EQ(g_recv.calls.load(), 1);
    CHECK_EQ(g_recv.status.load(), 3);

    // A receive asked for inside its own call back: the first is still under way.
    send_text(c.server, "nest");
    CHECK(wait_for([&] { return recvwin_of(c.handle) >= 4; }));
    g_recv.reset();
    g_nested = 0;
    CHECK_EQ(tcp_receive(c.handle, on_recv_nested, 64, buffer), int16_t{-1});
    CHECK_EQ(g_nested.load(), -9);
    CHECK_EQ(g_recv.status.load(), 4);

    // A caller with no function waits, and the stack's thread runs meanwhile.
    std::thread later([&] {
        std::this_thread::sleep_for(50ms);
        size_t sent = 0;
        (void)sl_net_send(c.server, "slow", 4, &sent);
    });
    const int16_t slow = tcp_receive(c.handle, nullptr, 64, buffer);
    later.join();
    CHECK_EQ(slow, int16_t{4});
    CHECK(std::memcmp(buffer, "slow", 4) == 0);

    // Under 0x2020 a receive completed in the call returns its status, with no call back; one that waits calls back.
    uint32_t on = 1;
    REQUIRE_EQ(tcp_get_opt(c.handle, 0x2020, &on), int16_t{0});
    send_text(c.server, "flag");
    CHECK(wait_for([&] { return recvwin_of(c.handle) >= 4; }));
    g_recv.reset();
    CHECK_EQ(tcp_receive(c.handle, on_recv, 64, buffer), int16_t{4});
    CHECK_EQ(g_recv.calls.load(), 0);
    CHECK_EQ(tcp_receive(c.handle, on_recv, 64, buffer), int16_t{-1});
    send_text(c.server, "back");
    CHECK(wait_for([&] { return g_recv.calls.load() == 1; }));
    CHECK_EQ(g_recv.status.load(), 4);
    uint32_t off = 0;
    REQUIRE_EQ(tcp_get_opt(c.handle, 0x2020, &off), int16_t{0});

    // The end of the data: -7, CLOSE_WAIT, and sending still goes.
    REQUIRE_EQ(sl_net_tcp_finish(c.server), SL_OK);
    CHECK_EQ(tcp_receive(c.handle, nullptr, 64, buffer), int16_t{-7});
    CHECK_EQ(tcp_receive(c.handle, nullptr, 64, buffer), int16_t{-7});
    CHECK_EQ(state_of(c.handle), int16_t{5});
    std::string text = "after";
    sl_avetcp_send_buffer one = piece(text);
    CHECK_EQ(tcp_send(c.handle, nullptr, 1, &one), int16_t{0});
    CHECK_EQ(read_exactly(c.server, 5), std::string("after"));

    // A reset: a waiting receive completes with -5, the next with -11.
    const Connection reset = connect_tcb(listener);
    g_recv.reset();
    CHECK_EQ(tcp_receive(reset.handle, on_recv, 64, buffer), int16_t{-1});
    sl_net_close(reset.server, SL_NET_CLOSE_ABORT);
    CHECK(wait_for([&] { return g_recv.calls.load() == 1; }));
    CHECK_EQ(g_recv.status.load(), -5);
    CHECK_EQ(tcp_receive(reset.handle, nullptr, 64, buffer), int16_t{-11});
    CHECK_EQ(state_of(reset.handle), int16_t{-1});
    CHECK_EQ(tcp_send(reset.handle, nullptr, 1, &one), int16_t{-9});
    CHECK_EQ(tcp_abort(reset.handle), int32_t{-9});
    CHECK_EQ(tcp_delete(reset.handle), int32_t{0});
}

TEST_CASE("kit avetcp: tcp_abort leaves a TCB to connect again; tcp_delete and avetcp_term end its calls") {
    Stack stack;
    REQUIRE(stack.ok);
    Listener listener;
    uint8_t buffer[16];

    // An abort resets the connection and leaves the TCB closed.
    const Connection c = connect_tcb(listener);
    CHECK_EQ(tcp_abort(c.handle), int32_t{0});
    CHECK_EQ(state_of(c.handle), int16_t{0});
    CHECK(wait_for([&] { return peer_ended(c.server); }));
    CHECK_EQ(status(c.server).state, SL_NET_STATE_FAILED);
    sl_avetcp_address to = loopback();
    CHECK_EQ(tcp_connect(c.handle, &to, listener.port, nullptr), int16_t{0});
    const sl_net_socket again = accept_one(listener);
    CHECK(wait_for([&] { return state_of(c.handle) == 4; }));
    std::string text = "again";
    sl_avetcp_send_buffer one = piece(text);
    CHECK_EQ(tcp_send(c.handle, nullptr, 1, &one), int16_t{0});
    CHECK_EQ(read_exactly(again, 5), std::string("again"));

    // A delete closes in order, after what was sent.
    text = "bye";
    one = piece(text);
    CHECK_EQ(tcp_send(c.handle, nullptr, 1, &one), int16_t{0});
    CHECK_EQ(tcp_delete(c.handle), int32_t{0});
    CHECK_EQ(read_exactly(again, 3), std::string("bye"));
    CHECK(wait_for([&] { return peer_ended(again); }));
    CHECK_EQ(status(again).state, SL_NET_STATE_FINISHED);

    // A delete gives a caller waiting in a call -5, on its own thread.
    const Connection waited = connect_tcb(listener);
    Blocked blocked;
    blocked.handle = waited.handle;
    const sl_os_thread thread = start_blocked(blocked);
    CHECK_EQ(blocked.result.load(), 1000);
    CHECK_EQ(tcp_delete(waited.handle), int32_t{0});
    CHECK_EQ(sl_os_thread_join(thread, nullptr), SL_OK);
    sl_os_thread_destroy(thread);
    CHECK_EQ(blocked.result.load(), -5);

    // A call back's call is dropped.
    const Connection dropped = connect_tcb(listener);
    g_recv.reset();
    CHECK_EQ(tcp_receive(dropped.handle, on_recv, 16, buffer), int16_t{-1});
    CHECK_EQ(tcp_delete(dropped.handle), int32_t{0});
    size_t sent = 0;
    (void)sl_net_send(dropped.server, "late", 4, &sent); // the host's socket is closed: nothing reads it
    pause_for(20);
    CHECK_EQ(g_recv.calls.load(), 0);

    // avetcp_term gives a waiting caller -5 too.
    const Connection ended = connect_tcb(listener);
    Blocked term_blocked;
    term_blocked.handle = ended.handle;
    const sl_os_thread term_thread = start_blocked(term_blocked);
    CHECK_EQ(avetcp_term(), int32_t{0});
    CHECK_EQ(sl_os_thread_join(term_thread, nullptr), SL_OK);
    sl_os_thread_destroy(term_thread);
    CHECK_EQ(term_blocked.result.load(), -5);
    CHECK(wait_for([&] { return peer_ended(ended.server); }));
    CHECK_EQ(state_of(ended.handle), int16_t{-99}); // no stack: tcp_stat fails
}

TEST_CASE("kit avetcp: UDP sockets send, and give datagrams to the receive function in two phases") {
    Stack stack;
    REQUIRE(stack.ok);
    for (UdpLog& log : g_udp)
        log.reset();
    g_event_calls = 0;
    const sl_net_socket peer = udp_peer();
    const uint16_t peer_port = port_of(peer);
    sl_avetcp_address to = loopback();

    const int16_t h = udp_open(nullptr, 0, nullptr, 0, on_event, on_datagram);
    REQUIRE_EQ(h, int16_t{0x400});

    // The last buffer given goes first; the peer learns the socket's port.
    std::string a = "a";
    std::string b = "b";
    std::string c = "c";
    sl_avetcp_send_buffer three[3] = {piece(c), piece(b), piece(a)};
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, 3, three), int16_t{0});
    sl_net_addr from{};
    CHECK_EQ(receive_datagram(peer, &from), std::string("abc"));
    const uint16_t port = from.port;
    REQUIRE(port != 0);

    // The two phases: the size and addresses first, then the bytes.
    UdpLog& log = g_udp[0];
    send_datagram(peer, port, "hello");
    CHECK(wait_for([&] { return log.seconds.load() == 1; }));
    CHECK_EQ(log.firsts.load(), 1);
    CHECK_EQ(log.socket, h);
    CHECK_EQ(log.first_len, int16_t{5});
    CHECK(log.first_buf_null);
    CHECK(same_bytes(log.src, to));
    CHECK_EQ(log.dst.family, uint32_t{0}); // the socket's local address: none given
    CHECK_EQ(log.port, peer_port);
    CHECK_EQ(log.second_len, int16_t{5});
    CHECK(std::memcmp(log.bytes, "hello", 5) == 0);

    // Cut short to what the function takes, and counted.
    const sl_avetcp_stats before = stats();
    log.take = 3;
    send_datagram(peer, port, "abcdef");
    CHECK(wait_for([&] { return log.seconds.load() == 2; }));
    CHECK_EQ(log.first_len, int16_t{6});
    CHECK_EQ(log.second_len, int16_t{3});
    CHECK(std::memcmp(log.bytes, "abc", 3) == 0);
    CHECK_EQ(stats().datagrams_cut, before.datagrams_cut + 1);

    // A datagram longer than a record's length: 0x7FFF of it, and counted.
    log.take = 0x7FFF;
    send_datagram(peer, port, std::string(0x8000, 'z'));
    CHECK(wait_for([&] { return log.seconds.load() == 3; }));
    CHECK_EQ(log.first_len, int16_t{0x7FFF});
    CHECK_EQ(log.second_len, int16_t{0x7FFF});
    CHECK_EQ(stats().datagrams_cut, before.datagrams_cut + 2);

    // Declined in the first phase: dropped, and counted.
    log.decline = true;
    send_datagram(peer, port, "no");
    CHECK(wait_for([&] { return log.firsts.load() == 4; }));
    pause_for(5);
    CHECK_EQ(log.seconds.load(), 3);
    CHECK_EQ(stats().datagrams_declined, before.datagrams_declined + 1);
    log.decline = false;

    // A socket with a remote takes its datagrams alone, and sends to it.
    const sl_net_socket other = udp_peer();
    const uint16_t other_port = port_of(other);
    const int16_t connected = udp_open(nullptr, 0, &to, other_port, on_event, on_datagram);
    REQUIRE_EQ(connected, int16_t{0x401});
    std::string x = "x";
    sl_avetcp_send_buffer one = piece(x);
    sl_avetcp_address elsewhere = v4(127, 0, 0, 9);
    CHECK_EQ(udp_send(connected, nullptr, &elsewhere, 9, nullptr, 1, &one), int16_t{0}); // to the remote
    CHECK_EQ(receive_datagram(other, &from), std::string("x"));
    const uint16_t connected_port = from.port;
    UdpLog& connected_log = g_udp[1];
    send_datagram(peer, connected_port, "not yours");
    send_datagram(other, connected_port, "yours");
    CHECK(wait_for([&] { return connected_log.seconds.load() == 1; }));
    CHECK_EQ(connected_log.firsts.load(), 1);
    CHECK(std::memcmp(connected_log.bytes, "yours", 5) == 0);
    CHECK_EQ(stats().datagrams_filtered, before.datagrams_filtered + 1);

    // The largest datagram, gathered.
    std::vector<uint8_t> large(0x7FE4);
    for (size_t i = 0; i < large.size(); ++i)
        large[i] = pattern(i);
    sl_avetcp_send_buffer halves[2] = {piece(large.data() + 0x4000, 0x3FE3), piece(large.data(), 0x4000)};
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, 2, halves), int16_t{0});
    const std::string gathered = receive_datagram(peer, nullptr);
    REQUIRE_EQ(gathered.size(), size_t{0x7FE3});
    CHECK(std::memcmp(gathered.data(), large.data(), 0x7FE3) == 0);

    // udp_send's codes, in the console's order.
    sl_avetcp_address any{};
    sl_avetcp_address other_family = loopback();
    other_family.family = 5;
    sl_avetcp_udp_send_options options{};
    options.family = SL_AVETCP_FAMILY_IPV6;
    CHECK_EQ(udp_send(0, nullptr, &to, peer_port, nullptr, 1, &one), int16_t{-4});
    CHECK_EQ(udp_send(h, nullptr, &any, peer_port, nullptr, 1, &one), int16_t{-2});
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, &options, 1, &one), int16_t{-2});
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, 4, three), int16_t{-2});
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, -1, three), int16_t{-2});
    sl_avetcp_send_buffer negative = piece(x);
    negative.len = -1;
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, 1, &negative), int16_t{-2});
    halves[0].len = 0x3FE4;
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, 2, halves), int16_t{-2});
    CHECK_EQ(udp_send(h, nullptr, &to, peer_port, nullptr, 0, nullptr), int16_t{0});
    CHECK_EQ(udp_send(0x407, nullptr, &to, peer_port, nullptr, 1, &one), int16_t{-4});
    CHECK_EQ(udp_send(h, nullptr, &other_family, peer_port, nullptr, 1, &one), int16_t{-2});
    int16_t outside = 0;
    std::thread([&] { outside = udp_send(h, nullptr, &to, peer_port, nullptr, 1, &one); }).join();
    CHECK_EQ(outside, int16_t{-4});

    // udp_open's codes.
    CHECK_EQ(udp_open(nullptr, 0, nullptr, 0, on_event, nullptr), int16_t{-2});
    CHECK_EQ(udp_open(&other_family, 0, nullptr, 0, on_event, on_datagram), int16_t{-4});
    CHECK_EQ(udp_open(nullptr, port, nullptr, 0, on_event, on_datagram), int16_t{-3});
    for (int16_t i = 2; i < 8; ++i)
        CHECK_EQ(udp_open(nullptr, 0, nullptr, 0, nullptr, on_datagram), static_cast<int16_t>(0x400 | i));
    CHECK_EQ(udp_open(nullptr, 0, nullptr, 0, nullptr, on_datagram), int16_t{-0x104});

    // udp_close tells the event function.
    CHECK_EQ(udp_close(0), int32_t{-4});
    CHECK_EQ(udp_close(0x408), int32_t{-4});
    const int events = g_event_calls.load();
    CHECK_EQ(udp_close(h), int32_t{0});
    CHECK_EQ(g_event_calls.load(), events + 1);
    CHECK_EQ(g_event_handle.load(), int{h});
    CHECK_EQ(g_event_code.load(), 0xFF);
    CHECK_EQ(udp_close(h), int32_t{-4});
    CHECK_EQ(udp_close(0x402), int32_t{0}); // no event function
    CHECK_EQ(g_event_calls.load(), events + 1);
    CHECK_EQ(udp_open(nullptr, 0, nullptr, 0, nullptr, on_datagram), int16_t{0x400});
    sl_net_close(peer, 0);
    sl_net_close(other, 0);
}

TEST_CASE("kit avetcp: DNS queries look names up through sonar.net.hosts and the host") {
    Stack stack;
    REQUIRE(stack.ok);
    REQUIRE_EQ(sl_net_settings_bind(), SL_OK);
    REQUIRE_EQ(sl_settings_set_string(sl_settings_find("sonar.net.hosts"),
                                      "game.invalid=192.0.2.7 dual.invalid=192.0.2.8 dual.invalid=2001:db8::1"),
               SL_OK);
    char numeric[] = "127.0.0.1";
    char game[] = "game.invalid.";
    char dual[] = "dual.invalid";
    CHECK_EQ(dns_open_addr(numeric, 9, 4), int16_t{-2}); // before dns_init
    REQUIRE_EQ(dns_init(), int16_t{0});
    CHECK_EQ(dns_open_addr(numeric, 9, 4), int16_t{-0x44}); // no server

    // The servers, kept for the console's checks.
    sl_avetcp_address first = v4(10, 0, 0, 1);
    sl_avetcp_address second = v4(10, 0, 0, 2);
    sl_avetcp_address third = v4(10, 0, 0, 3);
    sl_avetcp_address other_family = first;
    other_family.family = 5;
    CHECK_EQ(dns_set_server(nullptr), int16_t{-2});
    CHECK_EQ(dns_set_server(&other_family), int16_t{-2});
    CHECK_EQ(dns_set_server(&first), int16_t{0});
    CHECK_EQ(dns_set_server(&first), int16_t{-2});
    CHECK_EQ(dns_set_server(&second), int16_t{1});
    CHECK_EQ(dns_set_server(&third), int16_t{-2});
    CHECK_EQ(dns_clear_server(), int32_t{2});
    CHECK_EQ(dns_clear_server(), int32_t{0});
    CHECK_EQ(dns_set_server(&first), int16_t{0});

    // dns_open_addr's codes.
    CHECK_EQ(dns_open_addr(nullptr, 1, 0), int16_t{-2});
    CHECK_EQ(dns_open_addr(numeric, 0, 0), int16_t{-2});
    CHECK_EQ(dns_open_addr(numeric, 0x100, 0), int16_t{-2});
    CHECK_EQ(dns_open_addr(numeric, 9, 5), int16_t{-2});

    // A numeric name, polled in both of the polling mode's widths.
    sl_avetcp_address found[4]{};
    int16_t len = 4;
    const int16_t q = dns_open_addr(numeric, 9, 4);
    REQUIRE_EQ(q, int16_t{0});
    CHECK_EQ(poll_query(q, found, &len), int16_t{0});
    CHECK_EQ(len, int16_t{1});
    CHECK(same_bytes(found[0], loopback()));
    len = 4;
    CHECK_EQ(poll_query(q, found, &len, 0xFFFFFFFFu), int16_t{0});
    CHECK_EQ(len, int16_t{1});

    // sonar.net.hosts, the final '.' left off, waited for in mode 0.
    const int16_t g = dns_open_addr(game, 13, 0);
    REQUIRE_EQ(g, int16_t{1});
    len = 4;
    int16_t len2 = 5;
    char cname[8];
    CHECK_EQ(dns_get_addr(g, found, &len, cname, &len2, 0), int16_t{0});
    CHECK_EQ(len, int16_t{1});
    CHECK_EQ(len2, int16_t{0});
    CHECK(same_bytes(found[0], v4(192, 0, 2, 7)));

    // Type 0 asks for either family; 4 and 6 for their own.
    sl_avetcp_address v6{};
    v6.family = SL_AVETCP_FAMILY_IPV6;
    v6.address[0] = 0x20;
    v6.address[1] = 0x01;
    v6.address[2] = 0x0d;
    v6.address[3] = 0xb8;
    v6.address[15] = 1;
    const int16_t both = dns_open_addr(dual, 12, 0);
    REQUIRE(both >= 0);
    len = 4;
    CHECK_EQ(dns_get_addr(both, found, &len, nullptr, nullptr, 0), int16_t{0});
    CHECK_EQ(len, int16_t{2});
    CHECK(same_bytes(found[0], v4(192, 0, 2, 8)));
    CHECK(same_bytes(found[1], v6));
    len = 1;
    CHECK_EQ(dns_get_addr(both, found, &len, nullptr, nullptr, 0), int16_t{0});
    CHECK_EQ(len, int16_t{1}); // as many as there is room for
    len = 0;
    CHECK_EQ(dns_get_addr(both, nullptr, &len, nullptr, nullptr, 0), int16_t{0});
    CHECK_EQ(len, int16_t{2}); // with no buffer, how many
    const int16_t only6 = dns_open_addr(dual, 12, 6);
    REQUIRE(only6 >= 0);
    len = 4;
    CHECK_EQ(dns_get_addr(only6, found, &len, nullptr, nullptr, 0), int16_t{0});
    CHECK_EQ(len, int16_t{1});
    CHECK(same_bytes(found[0], v6));

    // A name of no address of the family.
    const int16_t missing = dns_open_addr(game, 13, 6);
    REQUIRE(missing >= 0);
    len = 4;
    CHECK_EQ(dns_get_addr(missing, found, &len, nullptr, nullptr, 0), int16_t{-0x47});

    // dns_get_addr's codes.
    const uint64_t left_out = stats().left_out_calls;
    len = 4;
    CHECK_EQ(dns_get_addr(-1, found, &len, nullptr, nullptr, 0), int16_t{-2});
    CHECK_EQ(dns_get_addr(7, found, &len, nullptr, nullptr, 0), int16_t{-2});
    CHECK_EQ(dns_get_addr(q, found, nullptr, nullptr, nullptr, 0), int16_t{-2});
    len = 0;
    CHECK_EQ(dns_get_addr(q, found, &len, nullptr, nullptr, 0), int16_t{-2});
    len = 4;
    CHECK_EQ(dns_get_addr(q, found, &len, cname, nullptr, 0), int16_t{-2});
    len2 = -1;
    CHECK_EQ(dns_get_addr(q, found, &len, cname, &len2, 0), int16_t{-2});
    CHECK_EQ(dns_get_addr(q, found, &len, nullptr, nullptr, 0x1234), int16_t{-2}); // a call back
    CHECK_EQ(stats().left_out_calls, left_out + 1);

    // dns_close's codes.
    CHECK_EQ(dns_close(q), int32_t{0});
    CHECK_EQ(dns_close(q), int32_t{-2});
    CHECK_EQ(dns_close(-1), int32_t{-2});
    CHECK_EQ(dns_close(8), int32_t{-2});
    CHECK_EQ(dns_get_addr(q, found, &len, nullptr, nullptr, 0), int16_t{-2});

    // Eight queries open, and the ninth.
    for (int16_t i : {g, both, only6, missing})
        CHECK_EQ(dns_close(i), int32_t{0});
    for (int16_t i = 0; i < 8; ++i)
        CHECK_EQ(dns_open_addr(numeric, 9, 4), i);
    CHECK_EQ(dns_open_addr(numeric, 9, 4), int16_t{-0x40});
    CHECK_EQ(dns_term(), int32_t{0});
    len = 4;
    CHECK_EQ(dns_get_addr(0, found, &len, nullptr, nullptr, 0), int16_t{-2});

    // dns_init again: no servers.
    REQUIRE_EQ(dns_init(), int16_t{0});
    CHECK_EQ(dns_open_addr(numeric, 9, 4), int16_t{-0x44});
}

TEST_CASE("kit avetcp: in deterministic mode there is no network, and the game goes on without one") {
    Stack stack(true, true);
    REQUIRE(stack.attached);
    CHECK_EQ(stack.kit, SL_ERROR_UNSUPPORTED);
    CHECK_EQ(avetcp_init(), int16_t{-1});
    CHECK_EQ(tcp_create(), int16_t{-0x103});
    CHECK_EQ(udp_open(nullptr, 0, nullptr, 0, nullptr, on_datagram), int16_t{-0x104});
}
