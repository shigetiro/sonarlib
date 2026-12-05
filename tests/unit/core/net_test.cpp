// SPDX-License-Identifier: GPL-3.0-or-later
// The network through its C API (net.h): address text, the sonar.net.hosts parser, its lifetime, TCP and UDP on the
// loopback, watches and lookups on net's thread, and deterministic mode, which makes no socket.
#include "net/hosts.hpp"

#include <sonar/net.h>
#include <sonar/os.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

extern "C" int sl_test_net_c(void);

namespace {

using namespace std::chrono_literals;

// sl_init and, unless told not to, sl_net_init for one test case; sl_shutdown at its end, which stops the network.
class Library {
  public:
    explicit Library(bool start_net = true) {
        sl_init_desc init{};
        init.app_name = "net-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        if (start_net)
            REQUIRE_EQ(sl_net_init(nullptr), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

sl_net_addr addr(const char* text, uint16_t port = 0) {
    sl_net_addr a{};
    REQUIRE_EQ(sl_net_addr_parse(text, port, &a), SL_OK);
    return a;
}

std::string text(const sl_net_addr& a) {
    char buffer[SL_NET_ADDR_TEXT_MAX];
    size_t length = 0;
    if (sl_net_addr_format(&a, buffer, sizeof buffer, &length) != SL_OK)
        return "(bad)";
    return std::string(buffer, length);
}

// Parses and writes back.
std::string round_trip(const char* in) {
    sl_net_addr a{};
    if (sl_net_addr_parse(in, 0, &a) != SL_OK)
        return "(bad)";
    return text(a);
}

sl_net_status status(sl_net_socket socket) {
    sl_net_status s{};
    (void)sl_net_get_status(socket, &s);
    return s;
}

// Waits up to five seconds for `done`, which is checked every millisecond.
template <class F>
bool wait_for(F done) {
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (!done()) {
        if (std::chrono::steady_clock::now() > end)
            return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}

sl_net_socket listen_on(const char* local, uint32_t flags = 0) {
    sl_net_listen_desc desc{};
    desc.local = addr(local);
    desc.flags = flags;
    sl_net_socket s{};
    REQUIRE_EQ(sl_net_tcp_listen(&desc, &s), SL_OK);
    REQUIRE(s.id != 0);
    return s;
}

sl_net_socket connect_to(const sl_net_addr& remote, uint32_t flags = 0) {
    sl_net_tcp_desc desc{};
    desc.remote = remote;
    desc.flags = flags;
    sl_net_socket s{};
    REQUIRE_EQ(sl_net_tcp_connect(&desc, &s), SL_OK);
    REQUIRE(s.id != 0);
    return s;
}

sl_net_socket udp_on(const char* local, uint32_t flags = 0) {
    sl_net_udp_desc desc{};
    desc.local = addr(local);
    desc.flags = flags;
    sl_net_socket s{};
    REQUIRE_EQ(sl_net_udp_open(&desc, &s), SL_OK);
    REQUIRE(s.id != 0);
    return s;
}

// The connection the listener takes, waited for.
sl_net_socket accept_one(sl_net_socket listener, sl_net_addr* remote = nullptr) {
    sl_net_socket s{};
    CHECK(wait_for([&] { return sl_net_tcp_accept(listener, &s, remote) == SL_OK && s.id != 0; }));
    return s;
}

// Receives exactly `size` bytes, waited for.
std::string receive_all(sl_net_socket socket, size_t size) {
    std::string out;
    (void)wait_for([&] {
        char buffer[256];
        size_t got = 0;
        if (sl_net_receive(socket, buffer, sizeof buffer, &got) != SL_OK)
            return true;
        out.append(buffer, got);
        return out.size() >= size;
    });
    return out;
}

// A watch's call: counts, keeps its events and whether it ran on another thread than the test's.
struct Watch {
    std::atomic<int> calls{0};
    std::atomic<uint32_t> events{0};
    std::atomic<bool> other_thread{false};
    std::thread::id test_thread = std::this_thread::get_id();

    static void fn(void* user, sl_net_socket, uint32_t events) {
        auto* self = static_cast<Watch*>(user);
        self->events = events;
        self->other_thread = std::this_thread::get_id() != self->test_thread;
        ++self->calls;
    }
};

struct LookupDone {
    std::atomic<int> calls{0};
    std::atomic<uint32_t> id{0};
    static void fn(void* user, sl_net_lookup lookup) {
        auto* self = static_cast<LookupDone*>(user);
        self->id = lookup.id;
        ++self->calls;
    }
};

// Begins a lookup and waits for its answer.
sl_result look_up(const char* name, sl_net_family family, std::vector<sl_net_addr>& found) {
    sl_net_lookup lookup{};
    if (const sl_result result = sl_net_lookup_begin(name, family, nullptr, nullptr, &lookup); result != SL_OK)
        return result;
    sl_net_addr addrs[SL_NET_LOOKUP_MAX];
    uint32_t count = 0;
    sl_result result = SL_ERROR_BUSY;
    (void)wait_for([&] {
        result = sl_net_lookup_get(lookup, addrs, SL_NET_LOOKUP_MAX, &count);
        return result != SL_ERROR_BUSY;
    });
    found.assign(addrs, addrs + (result == SL_OK ? count : 0));
    sl_net_lookup_free(lookup);
    return result;
}

bool host_has_ipv6() {
    sl_net_udp_desc desc{};
    desc.local = addr("::1");
    sl_net_socket s{};
    if (sl_net_udp_open(&desc, &s) != SL_OK)
        return false;
    sl_net_close(s, 0);
    return true;
}

} // namespace

TEST_CASE("addresses parse and are written as RFC 5952 writes them") {
    CHECK_EQ(round_trip("192.0.2.1"), std::string("192.0.2.1"));
    CHECK_EQ(round_trip("0.0.0.0"), std::string("0.0.0.0"));
    CHECK_EQ(round_trip("255.255.255.255"), std::string("255.255.255.255"));
    CHECK_EQ(round_trip("2001:db8::1"), std::string("2001:db8::1"));
    CHECK_EQ(round_trip("2001:0DB8:0000:0000:0000:0000:0000:0001"), std::string("2001:db8::1"));
    CHECK_EQ(round_trip("::"), std::string("::"));
    CHECK_EQ(round_trip("::1"), std::string("::1"));
    CHECK_EQ(round_trip("1::"), std::string("1::"));
    CHECK_EQ(round_trip("2001:db8:0:0:1:0:0:1"), std::string("2001:db8::1:0:0:1"));    // the first of equal runs
    CHECK_EQ(round_trip("2001:db8:0:1:1:1:1:1"), std::string("2001:db8:0:1:1:1:1:1")); // one zero group stays
    CHECK_EQ(round_trip("2001:0:0:1:0:0:0:1"), std::string("2001:0:0:1::1"));          // the longest run
    CHECK_EQ(round_trip("::ffff:192.0.2.1"), std::string("::ffff:192.0.2.1"));
    CHECK_EQ(round_trip("::ffff:c000:201"), std::string("::ffff:192.0.2.1"));
    CHECK_EQ(round_trip("64:ff9b::192.0.2.33"), std::string("64:ff9b::c000:221"));

    for (const char* bad : {"",
                            "1.2.3",
                            "1.2.3.4.5",
                            "01.2.3.4",
                            "256.0.0.1",
                            "1.2.3.4 ",
                            " 1.2.3.4",
                            "a.b.c.d",
                            ":::",
                            "1::2::3",
                            ":1::",
                            "1::2:",
                            "1:2:3:4:5:6:7",
                            "1:2:3:4:5:6:7:8:9",
                            "12345::",
                            "ffff:1.2.3.4",
                            "1:2:3:4:5:6:7:1.2.3.4",
                            "::1.2.3",
                            "g::1",
                            "example.com"}) {
        sl_net_addr a{};
        CHECK_EQ(sl_net_addr_parse(bad, 0, &a), SL_ERROR_INVALID_ARGUMENT);
    }

    const sl_net_addr a = addr("192.0.2.1", 5000);
    CHECK_EQ(a.family, SL_NET_IPV4);
    CHECK_EQ(a.port, 5000);
    CHECK_EQ(a.bytes[0], 192);
    CHECK_EQ(a.bytes[3], 1);
    const sl_net_addr six = addr("2001:db8::1");
    CHECK_EQ(six.family, SL_NET_IPV6);
    CHECK_EQ(six.bytes[0], 0x20);
    CHECK_EQ(six.bytes[1], 0x01);
    CHECK_EQ(six.bytes[15], 1);

    char small[4];
    size_t length = 0;
    CHECK_EQ(sl_net_addr_format(&a, small, sizeof small, &length), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(length, size_t{9});
    CHECK_EQ(sl_net_addr_format(&a, nullptr, 0, &length), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(length, size_t{9});
    CHECK_EQ(sl_net_addr_format(&a, nullptr, 4, &length), SL_ERROR_INVALID_ARGUMENT);
    sl_net_addr none{};
    char buffer[SL_NET_ADDR_TEXT_MAX];
    CHECK_EQ(sl_net_addr_format(&none, buffer, sizeof buffer, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_addr_parse(nullptr, 0, &none), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_addr_parse("1.2.3.4", 0, nullptr), SL_ERROR_INVALID_ARGUMENT);

    // The longest text there is fits.
    CHECK(round_trip("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff").size() < SL_NET_ADDR_TEXT_MAX);
    CHECK(round_trip("::ffff:255.255.255.255").size() < SL_NET_ADDR_TEXT_MAX);
}

TEST_CASE("sonar.net.hosts gives a name's pairs in order, and skips a pair that does not parse") {
    const char* list = "  game.example=192.0.2.5\tGAME.example=2001:db8::5 bad other=1.2.3 Game.Example=192.0.2.6 "
                       "v6only.example=::1";
    sl_net_addr out[4];
    uint32_t count = 0;
    CHECK(sonar::net::hosts_find(list, "Game.EXAMPLE", SL_NET_ANY, out, 4, count));
    REQUIRE_EQ(count, 3u);
    CHECK_EQ(text(out[0]), std::string("192.0.2.5"));
    CHECK_EQ(text(out[1]), std::string("2001:db8::5"));
    CHECK_EQ(text(out[2]), std::string("192.0.2.6"));
    CHECK(sonar::net::hosts_find(list, "game.example", SL_NET_IPV4, out, 4, count));
    CHECK_EQ(count, 2u);
    CHECK(sonar::net::hosts_find(list, "game.example", SL_NET_ANY, out, 1, count));
    CHECK_EQ(count, 1u); // up to the capacity
    // A name the list holds is answered from it alone, even with no address of the family.
    CHECK(sonar::net::hosts_find(list, "v6only.example", SL_NET_IPV4, out, 4, count));
    CHECK_EQ(count, 0u);
    // A name only in a bad pair, or in none, is not held.
    CHECK(!sonar::net::hosts_find(list, "other", SL_NET_ANY, out, 4, count));
    CHECK(!sonar::net::hosts_find(list, "game", SL_NET_ANY, out, 4, count));
    CHECK(!sonar::net::hosts_find("", "game.example", SL_NET_ANY, out, 4, count));

    std::vector<std::string> bad;
    sonar::net::hosts_check(
        list,
        [](void* user, const char* pair, size_t length) {
            static_cast<std::vector<std::string>*>(user)->emplace_back(pair, length);
        },
        &bad);
    REQUIRE_EQ(bad.size(), size_t{2});
    CHECK_EQ(bad[0], std::string("bad"));
    CHECK_EQ(bad[1], std::string("other=1.2.3"));
}

TEST_CASE("the network needs sl_init, starts once and stops with sl_shutdown") {
    CHECK_EQ(sl_net_init(nullptr), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_net_settings_bind(), SL_ERROR_NOT_INITIALIZED);
    {
        Library library(false);
        sl_net_socket s{};
        sl_net_udp_desc udp{};
        udp.local = addr("127.0.0.1");
        CHECK_EQ(sl_net_udp_open(&udp, &s), SL_ERROR_NOT_INITIALIZED);
        sl_net_lookup lookup{};
        CHECK_EQ(sl_net_lookup_begin("localhost", SL_NET_ANY, nullptr, nullptr, &lookup), SL_ERROR_NOT_INITIALIZED);
        sl_net_addr local{};
        CHECK_EQ(sl_net_local_address(SL_NET_IPV4, &local), SL_ERROR_NOT_INITIALIZED);
        sl_net_status st{};
        CHECK_EQ(sl_net_get_status(s, &st), SL_ERROR_NOT_INITIALIZED);
        sl_net_close(s, 0);
        sl_net_shutdown(); // nothing while stopped

        sl_net_desc desc{};
        desc.max_sockets = 4097;
        CHECK_EQ(sl_net_init(&desc), SL_ERROR_INVALID_ARGUMENT);
        desc.max_sockets = 0;
        desc.max_lookups = 1025;
        CHECK_EQ(sl_net_init(&desc), SL_ERROR_INVALID_ARGUMENT);
        desc.max_lookups = 0;
        CHECK_EQ(sl_net_init(&desc), SL_OK);
        CHECK(sl_net_is_initialized());
        CHECK_EQ(sl_net_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
        sl_net_shutdown();
        CHECK(!sl_net_is_initialized());
        CHECK_EQ(sl_net_init(nullptr), SL_OK);
        (void)udp_on("127.0.0.1"); // left open: sl_shutdown closes it
    }
    CHECK(!sl_net_is_initialized());
}

TEST_CASE("TCP on the loopback: connect, accept, send both ways, finish and close") {
    Library library;
    const sl_net_socket listener = listen_on("127.0.0.1", SL_NET_TCP_NO_DELAY);
    const sl_net_status ls = status(listener);
    CHECK_EQ(ls.state, SL_NET_STATE_LISTENING);
    CHECK_EQ(ls.local.family, SL_NET_IPV4);
    REQUIRE(ls.local.port != 0);
    CHECK_EQ(ls.remote.family, SL_NET_ANY);

    sl_net_socket none{};
    CHECK_EQ(sl_net_tcp_accept(listener, &none, nullptr), SL_OK);
    CHECK_EQ(none.id, 0u); // none waiting

    const sl_net_socket client = connect_to(addr("127.0.0.1", ls.local.port), SL_NET_TCP_NO_DELAY);
    sl_net_addr peer{};
    const sl_net_socket server = accept_one(listener, &peer);
    REQUIRE(server.id != 0);
    CHECK(wait_for([&] { return status(client).state == SL_NET_STATE_CONNECTED; }));
    const sl_net_status cs = status(client);
    CHECK_EQ(cs.remote.port, ls.local.port);
    CHECK_EQ(text(cs.remote), std::string("127.0.0.1"));
    CHECK_EQ(peer.port, cs.local.port);
    CHECK_EQ(status(server).state, SL_NET_STATE_CONNECTED);
    CHECK_EQ(status(server).remote.port, cs.local.port);

    size_t sent = 0;
    CHECK_EQ(sl_net_send(client, "hello", 5, &sent), SL_OK);
    CHECK_EQ(sent, size_t{5});
    CHECK_EQ(receive_all(server, 5), std::string("hello"));
    CHECK_EQ(sl_net_send(server, "world!", 6, &sent), SL_OK);
    CHECK(wait_for([&] { return status(client).readable == 6; }));
    CHECK_EQ(receive_all(client, 6), std::string("world!"));

    // Nothing waiting: SL_OK and 0 bytes, still connected.
    char byte;
    size_t got = 1;
    CHECK_EQ(sl_net_receive(server, &byte, 1, &got), SL_OK);
    CHECK_EQ(got, size_t{0});
    CHECK_EQ(status(server).state, SL_NET_STATE_CONNECTED);

    // The client finishes: the server reads the rest and then the end, and can still send.
    CHECK_EQ(sl_net_send(client, "bye", 3, &sent), SL_OK);
    CHECK_EQ(sl_net_tcp_finish(client), SL_OK);
    CHECK_EQ(sl_net_send(client, "x", 1, &sent), SL_ERROR_IO);
    CHECK_EQ(receive_all(server, 3), std::string("bye"));
    CHECK(wait_for([&] { return status(server).state == SL_NET_STATE_FINISHED; }));
    CHECK_EQ(sl_net_receive(server, &byte, 1, &got), SL_OK);
    CHECK_EQ(got, size_t{0});
    CHECK_EQ(sl_net_send(server, "ok", 2, &sent), SL_OK);
    CHECK_EQ(receive_all(client, 2), std::string("ok"));

    // Wrong kinds of socket.
    const sl_net_socket udp = udp_on("127.0.0.1");
    CHECK_EQ(sl_net_send(udp, "x", 1, &sent), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_receive(listener, &byte, 1, &got), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_tcp_accept(client, &none, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_tcp_finish(udp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_send_to(client, &cs.remote, "x", 1), SL_ERROR_INVALID_ARGUMENT);

    sl_net_close(server, 0);
    sl_net_close(client, SL_NET_CLOSE_ABORT);
    sl_net_close(listener, 0);
    sl_net_close(udp, 0);
    sl_net_status gone{};
    CHECK_EQ(sl_net_get_status(client, &gone), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(gone.state, SL_NET_STATE_NONE);
    CHECK_EQ(sl_net_send(client, "x", 1, &sent), SL_ERROR_INVALID_ARGUMENT);
    sl_net_close(client, 0); // stale: nothing
}

TEST_CASE("a connection nothing listens for fails as refused; a reset is the peer's") {
    Library library;
    // A port nothing listens on: one the host gave a listener, closed again.
    const sl_net_socket listener = listen_on("127.0.0.1");
    const uint16_t port = status(listener).local.port;
    sl_net_close(listener, 0);
    const sl_net_socket refused = connect_to(addr("127.0.0.1", port));
    CHECK(wait_for([&] { return status(refused).state == SL_NET_STATE_FAILED; }));
    CHECK_EQ(status(refused).error, SL_NET_ERROR_REFUSED);
    size_t sent = 1;
    CHECK_EQ(sl_net_send(refused, "x", 1, &sent), SL_ERROR_IO);
    CHECK_EQ(sent, size_t{0});
    char byte;
    size_t got = 0;
    CHECK_EQ(sl_net_receive(refused, &byte, 1, &got), SL_ERROR_IO);
    sl_net_close(refused, 0);

    // An abort resets the peer's side.
    const sl_net_socket l2 = listen_on("127.0.0.1");
    const sl_net_socket client = connect_to(addr("127.0.0.1", status(l2).local.port));
    const sl_net_socket server = accept_one(l2);
    REQUIRE(server.id != 0);
    CHECK(wait_for([&] { return status(client).state == SL_NET_STATE_CONNECTED; }));
    sl_net_close(client, SL_NET_CLOSE_ABORT);
    CHECK(wait_for([&] {
        (void)sl_net_receive(server, &byte, 1, &got);
        return status(server).state == SL_NET_STATE_FAILED;
    }));
    CHECK_EQ(status(server).error, SL_NET_ERROR_RESET);
    sl_net_close(server, 0);
    sl_net_close(l2, 0);

    // Arguments.
    sl_net_tcp_desc desc{};
    sl_net_socket s{};
    desc.remote = addr("0.0.0.0", 80);
    CHECK_EQ(sl_net_tcp_connect(&desc, &s), SL_ERROR_INVALID_ARGUMENT); // the any address
    desc.remote = addr("127.0.0.1", 0);
    CHECK_EQ(sl_net_tcp_connect(&desc, &s), SL_ERROR_INVALID_ARGUMENT); // no port
    desc.remote = addr("127.0.0.1", 80);
    desc.flags = 0x80;
    CHECK_EQ(sl_net_tcp_connect(&desc, &s), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_tcp_connect(nullptr, &s), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_tcp_connect(&desc, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("a listener's address in use is SL_ERROR_BUSY, and max_sockets bounds the sockets") {
    sl_init_desc init{};
    init.app_name = "net-test";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_net_desc desc{};
    desc.max_sockets = 2;
    REQUIRE_EQ(sl_net_init(&desc), SL_OK);
    const sl_net_socket listener = listen_on("127.0.0.1");
    sl_net_listen_desc again{};
    again.local = addr("127.0.0.1", status(listener).local.port);
    sl_net_socket s{};
    CHECK_EQ(sl_net_tcp_listen(&again, &s), SL_ERROR_BUSY);
    CHECK_EQ(s.id, 0u);
    const sl_net_socket client = connect_to(addr("127.0.0.1", status(listener).local.port));
    // Two open: the waiting connection is not taken, and waits on.
    CHECK(wait_for([&] { return status(client).state == SL_NET_STATE_CONNECTED; }));
    CHECK_EQ(sl_net_tcp_accept(listener, &s, nullptr), SL_ERROR_BUSY);
    sl_net_udp_desc udp{};
    udp.local = addr("127.0.0.1");
    CHECK_EQ(sl_net_udp_open(&udp, &s), SL_ERROR_BUSY);
    sl_net_close(client, 0);
    sl_net_socket server{};
    CHECK(wait_for([&] { return sl_net_tcp_accept(listener, &server, nullptr) == SL_OK && server.id != 0; }));
    sl_shutdown();
}

TEST_CASE("UDP on the loopback: datagrams whole, their size and sender, and truncation") {
    Library library;
    const sl_net_socket a = udp_on("127.0.0.1");
    const sl_net_socket b = udp_on("127.0.0.1");
    const sl_net_status as = status(a);
    const sl_net_status bs = status(b);
    CHECK_EQ(as.state, SL_NET_STATE_OPEN);
    REQUIRE(as.local.port != 0);
    REQUIRE(bs.local.port != 0);
    CHECK_EQ(as.readable, size_t{0});

    char buffer[64];
    size_t got = 1;
    sl_net_addr from = addr("192.0.2.9", 9);
    CHECK_EQ(sl_net_receive_from(b, buffer, sizeof buffer, &got, &from), SL_OK);
    CHECK_EQ(got, size_t{0});
    CHECK_EQ(text(from), std::string("192.0.2.9")); // left as it was

    CHECK_EQ(sl_net_send_to(a, &bs.local, "first", 5), SL_OK);
    CHECK_EQ(sl_net_send_to(a, &bs.local, "second!", 7), SL_OK);
    CHECK(wait_for([&] { return status(b).readable == 5; })); // the next datagram's size, not every one's
    CHECK_EQ(sl_net_receive_from(b, buffer, sizeof buffer, &got, &from), SL_OK);
    CHECK_EQ(std::string(buffer, got), std::string("first"));
    CHECK_EQ(from.port, as.local.port);
    CHECK_EQ(text(from), std::string("127.0.0.1"));
    CHECK_EQ(status(b).readable, size_t{7});
    CHECK_EQ(sl_net_receive_from(b, buffer, 3, &got, nullptr), SL_OK); // the rest dropped
    CHECK_EQ(std::string(buffer, got), std::string("sec"));
    CHECK_EQ(status(b).readable, size_t{0});

    // A zero capacity takes the datagram, copying nothing.
    CHECK_EQ(sl_net_send_to(b, &as.local, "drop", 4), SL_OK);
    CHECK(wait_for([&] { return status(a).readable == 4; }));
    CHECK_EQ(sl_net_receive_from(a, nullptr, 0, &got, &from), SL_OK);
    CHECK_EQ(got, size_t{0});
    CHECK_EQ(from.port, bs.local.port);
    CHECK_EQ(status(a).readable, size_t{0});

    // Arguments.
    const sl_net_addr six = addr("::1", bs.local.port);
    CHECK_EQ(sl_net_send_to(a, &six, "x", 1), SL_ERROR_INVALID_ARGUMENT); // the other family
    CHECK_EQ(sl_net_send_to(a, nullptr, "x", 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_send_to(a, &bs.local, nullptr, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_receive_from(a, nullptr, 1, &got, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_receive_from(a, buffer, 1, nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_net_udp_desc desc{};
    sl_net_socket s{};
    desc.local = addr("127.0.0.1");
    desc.flags = SL_NET_TCP_NO_DELAY;
    CHECK_EQ(sl_net_udp_open(&desc, &s), SL_ERROR_INVALID_ARGUMENT);
    desc.local.family = SL_NET_ANY;
    desc.flags = 0;
    CHECK_EQ(sl_net_udp_open(&desc, &s), SL_ERROR_INVALID_ARGUMENT);
    sl_net_close(a, 0);
    sl_net_close(b, 0);
}

TEST_CASE("a watch calls back once, on net's thread, and again only when watched again") {
    Library library;
    const sl_net_socket a = udp_on("127.0.0.1");
    const sl_net_socket b = udp_on("127.0.0.1");
    const sl_net_addr to = status(b).local;
    Watch watch;
    CHECK_EQ(sl_net_watch(b, 0x4, Watch::fn, &watch), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_watch(b, SL_NET_READABLE, Watch::fn, &watch), SL_OK);
    std::this_thread::sleep_for(20ms);
    CHECK_EQ(watch.calls.load(), 0); // nothing to read yet
    CHECK_EQ(sl_net_send_to(a, &to, "1", 1), SL_OK);
    CHECK(wait_for([&] { return watch.calls == 1; }));
    CHECK_EQ(watch.events.load(), SL_NET_READABLE);
    CHECK(watch.other_thread.load());
    CHECK_EQ(sl_net_send_to(a, &to, "2", 1), SL_OK);
    std::this_thread::sleep_for(20ms);
    CHECK_EQ(watch.calls.load(), 1); // the watch is gone
    CHECK_EQ(sl_net_watch(b, SL_NET_READABLE | SL_NET_WRITABLE, Watch::fn, &watch), SL_OK);
    CHECK(wait_for([&] { return watch.calls == 2; })); // at once: both hold
    CHECK_EQ(watch.events.load(), SL_NET_READABLE | SL_NET_WRITABLE);

    // Cancelled, then closed with a watch: no call.
    char buffer[4];
    size_t got = 0;
    CHECK_EQ(sl_net_receive_from(b, buffer, sizeof buffer, &got, nullptr), SL_OK);
    CHECK_EQ(sl_net_receive_from(b, buffer, sizeof buffer, &got, nullptr), SL_OK);
    CHECK_EQ(sl_net_watch(b, SL_NET_READABLE, Watch::fn, &watch), SL_OK);
    CHECK_EQ(sl_net_watch(b, 0, nullptr, nullptr), SL_OK);
    CHECK_EQ(sl_net_send_to(a, &to, "3", 1), SL_OK);
    std::this_thread::sleep_for(20ms);
    CHECK_EQ(watch.calls.load(), 2);
    CHECK_EQ(sl_net_watch(a, SL_NET_READABLE, Watch::fn, &watch), SL_OK);
    sl_net_close(a, 0);
    std::this_thread::sleep_for(20ms);
    CHECK_EQ(watch.calls.load(), 2);

    // A connection being made: writable once it is.
    const sl_net_socket listener = listen_on("127.0.0.1");
    const sl_net_socket client = connect_to(addr("127.0.0.1", status(listener).local.port));
    Watch made;
    CHECK_EQ(sl_net_watch(client, SL_NET_WRITABLE, Watch::fn, &made), SL_OK);
    CHECK(wait_for([&] { return made.calls == 1; }));
    CHECK_EQ(status(client).state, SL_NET_STATE_CONNECTED);
    // A listener: readable with a connection waiting.
    Watch waiting;
    CHECK_EQ(sl_net_watch(listener, SL_NET_READABLE, Watch::fn, &waiting), SL_OK);
    CHECK(wait_for([&] { return waiting.calls == 1; }));
    CHECK(accept_one(listener).id != 0);
    sl_net_socket stale{};
    CHECK_EQ(sl_net_watch(stale, SL_NET_READABLE, Watch::fn, &watch), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("lookups: a numeric address, localhost, and sonar.net.hosts ahead of the host's resolver") {
    Library library;
    std::vector<sl_net_addr> found;
    CHECK_EQ(look_up("192.0.2.7", SL_NET_ANY, found), SL_OK);
    REQUIRE_EQ(found.size(), size_t{1});
    CHECK_EQ(text(found[0]), std::string("192.0.2.7"));
    CHECK_EQ(found[0].port, 0);
    CHECK_EQ(look_up("192.0.2.7", SL_NET_IPV6, found), SL_ERROR_NOT_FOUND);
    CHECK_EQ(look_up("2001:db8::7", SL_NET_IPV6, found), SL_OK);

    CHECK_EQ(look_up("localhost", SL_NET_IPV4, found), SL_OK);
    REQUIRE(!found.empty());
    CHECK_EQ(found[0].family, SL_NET_IPV4);
    CHECK_EQ(found[0].bytes[0], 127);

    REQUIRE_EQ(sl_net_settings_bind(), SL_OK);
    REQUIRE_EQ(sl_net_settings_bind(), SL_OK); // again: the one setting, watched once
    const sl_setting hosts = sl_settings_find("sonar.net.hosts");
    REQUIRE(hosts.id != 0);
    REQUIRE_EQ(sl_settings_set_string(hosts, "game.invalid=192.0.2.5 GAME.invalid=2001:db8::5 junk localhost=10.0.0.1"),
               SL_OK);
    CHECK_EQ(look_up("Game.Invalid", SL_NET_ANY, found), SL_OK);
    REQUIRE_EQ(found.size(), size_t{2});
    CHECK_EQ(text(found[0]), std::string("192.0.2.5"));
    CHECK_EQ(text(found[1]), std::string("2001:db8::5"));
    CHECK_EQ(look_up("game.invalid", SL_NET_IPV6, found), SL_OK);
    REQUIRE_EQ(found.size(), size_t{1});
    CHECK_EQ(look_up("localhost", SL_NET_IPV4, found), SL_OK); // ahead of the host's
    REQUIRE_EQ(found.size(), size_t{1});
    CHECK_EQ(text(found[0]), std::string("10.0.0.1"));
    CHECK_EQ(look_up("localhost", SL_NET_IPV6, found), SL_ERROR_NOT_FOUND); // from it alone
    REQUIRE_EQ(sl_settings_set_string(hosts, ""), SL_OK);
    CHECK_EQ(look_up("localhost", SL_NET_IPV4, found), SL_OK); // the host's again
    REQUIRE(!found.empty());
    CHECK_EQ(found[0].bytes[0], 127);

    // A call back on net's thread; one freed first is never made.
    LookupDone done;
    sl_net_lookup lookup{};
    REQUIRE_EQ(sl_net_lookup_begin("192.0.2.8", SL_NET_IPV4, LookupDone::fn, &done, &lookup), SL_OK);
    CHECK(wait_for([&] { return done.calls == 1; }));
    CHECK_EQ(done.id.load(), lookup.id);
    sl_net_addr one{};
    uint32_t count = 0;
    CHECK_EQ(sl_net_lookup_get(lookup, &one, 1, &count), SL_OK);
    CHECK_EQ(count, 1u);
    CHECK_EQ(sl_net_lookup_get(lookup, nullptr, 0, &count), SL_OK); // the count alone
    CHECK_EQ(count, 1u);
    CHECK_EQ(sl_net_lookup_get(lookup, nullptr, 1, &count), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_lookup_get(lookup, &one, 1, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_net_lookup_free(lookup);
    CHECK_EQ(sl_net_lookup_get(lookup, &one, 1, &count), SL_ERROR_INVALID_ARGUMENT);
    sl_net_lookup_free(lookup); // stale: nothing

    // Arguments.
    CHECK_EQ(sl_net_lookup_begin("", SL_NET_ANY, nullptr, nullptr, &lookup), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_lookup_begin(nullptr, SL_NET_ANY, nullptr, nullptr, &lookup), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_net_lookup_begin("x", static_cast<sl_net_family>(5), nullptr, nullptr, &lookup),
             SL_ERROR_INVALID_ARGUMENT);
    const std::string long_name(254, 'a');
    CHECK_EQ(sl_net_lookup_begin(long_name.c_str(), SL_NET_ANY, nullptr, nullptr, &lookup), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("max_lookups bounds the lookups not freed, and shutdown drops those still running") {
    sl_init_desc init{};
    init.app_name = "net-test";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_net_desc desc{};
    desc.max_lookups = 2;
    REQUIRE_EQ(sl_net_init(&desc), SL_OK);
    LookupDone done;
    sl_net_lookup a{}, b{}, c{};
    CHECK_EQ(sl_net_lookup_begin("192.0.2.1", SL_NET_ANY, LookupDone::fn, &done, &a), SL_OK);
    CHECK_EQ(sl_net_lookup_begin("192.0.2.2", SL_NET_ANY, nullptr, nullptr, &b), SL_OK);
    CHECK_EQ(sl_net_lookup_begin("192.0.2.3", SL_NET_ANY, nullptr, nullptr, &c), SL_ERROR_BUSY);
    CHECK_EQ(c.id, 0u);
    sl_net_lookup_free(b);
    CHECK_EQ(sl_net_lookup_begin("192.0.2.3", SL_NET_ANY, nullptr, nullptr, &c), SL_OK);
    sl_shutdown(); // with lookups not freed, maybe not done
    CHECK(done.calls <= 1);
}

TEST_CASE("the host's own address: of one family, never SL_NET_ANY") {
    Library library;
    sl_net_addr out{};
    CHECK_EQ(sl_net_local_address(SL_NET_ANY, &out), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(sl_net_local_address(SL_NET_IPV4, nullptr), SL_ERROR_INVALID_ARGUMENT);
    // A host with no route to other networks has none; either way it is no error of the call.
    const sl_result result = sl_net_local_address(SL_NET_IPV4, &out);
    CHECK(result == SL_OK || result == SL_ERROR_NOT_FOUND);
    if (result == SL_OK) {
        CHECK_EQ(out.family, SL_NET_IPV4);
        CHECK_EQ(out.port, 0);
    }
}

TEST_CASE("IPv6 on the loopback, where the host has it") {
    Library library;
    if (!host_has_ipv6())
        return;
    const sl_net_socket listener = listen_on("::1");
    const uint16_t port = status(listener).local.port;
    CHECK_EQ(status(listener).local.family, SL_NET_IPV6);
    const sl_net_socket client = connect_to(addr("::1", port));
    const sl_net_socket server = accept_one(listener);
    REQUIRE(server.id != 0);
    CHECK(wait_for([&] { return status(client).state == SL_NET_STATE_CONNECTED; }));
    size_t sent = 0;
    CHECK_EQ(sl_net_send(client, "v6", 2, &sent), SL_OK);
    CHECK_EQ(receive_all(server, 2), std::string("v6"));
    CHECK_EQ(text(status(server).remote), std::string("::1"));
    // A local address of the other family.
    sl_net_tcp_desc desc{};
    desc.remote = addr("127.0.0.1", port);
    const sl_net_addr local = addr("::1");
    desc.local = &local;
    sl_net_socket s{};
    CHECK_EQ(sl_net_tcp_connect(&desc, &s), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("deterministic mode makes no socket and looks up no name") {
    Library library;
    sl_os_desc os{};
    os.deterministic = 1;
    REQUIRE_EQ(sl_os_start(&os), SL_OK);
    sl_net_socket s{};
    sl_net_udp_desc udp{};
    udp.local = addr("127.0.0.1");
    CHECK_EQ(sl_net_udp_open(&udp, &s), SL_ERROR_UNSUPPORTED);
    sl_net_listen_desc listen{};
    listen.local = addr("127.0.0.1");
    CHECK_EQ(sl_net_tcp_listen(&listen, &s), SL_ERROR_UNSUPPORTED);
    sl_net_tcp_desc tcp{};
    tcp.remote = addr("127.0.0.1", 80);
    CHECK_EQ(sl_net_tcp_connect(&tcp, &s), SL_ERROR_UNSUPPORTED);
    sl_net_lookup lookup{};
    CHECK_EQ(sl_net_lookup_begin("localhost", SL_NET_ANY, nullptr, nullptr, &lookup), SL_ERROR_UNSUPPORTED);
    sl_net_addr local{};
    CHECK_EQ(sl_net_local_address(SL_NET_IPV4, &local), SL_ERROR_UNSUPPORTED);
    sl_net_shutdown();
    CHECK_EQ(sl_net_init(nullptr), SL_ERROR_UNSUPPORTED);
    sl_os_stop();
}

TEST_CASE("a network started live works in deterministic mode until it stops") {
    Library library(false);
    sl_os_desc os{};
    os.deterministic = 1;
    REQUIRE_EQ(sl_os_start(&os), SL_OK);
    sl_net_desc desc{};
    desc.flags = 0x2u;
    CHECK_EQ(sl_net_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.flags = SL_NET_INIT_LIVE;
    REQUIRE_EQ(sl_net_init(&desc), SL_OK);
    const sl_net_socket listener = listen_on("127.0.0.1");
    const sl_net_socket client = connect_to(addr("127.0.0.1", status(listener).local.port));
    const sl_net_socket server = accept_one(listener);
    CHECK(server.id != 0);
    CHECK(wait_for([&] { return status(client).state == SL_NET_STATE_CONNECTED; }));
    sl_net_close(server, 0);
    sl_net_close(client, 0);
    sl_net_close(listener, 0);
    sl_net_shutdown();
    CHECK_EQ(sl_net_init(nullptr), SL_ERROR_UNSUPPORTED);
    sl_os_stop();
}

TEST_CASE("the network header compiles and works as C") { CHECK_EQ(sl_test_net_c(), 0); }
