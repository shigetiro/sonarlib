// SPDX-License-Identifier: GPL-3.0-or-later
// The host's sockets, POSIX or Winsock, behind one set of calls: non-blocking sockets of sl_net_addr addresses,
// readiness by poll, a waker that ends a poll from another thread, and the host's resolver. Every call is for any
// thread; the caller serializes calls on one socket.
#pragma once

#include <sonar/base/config.h>
#include <sonar/net.h>

#include <cstddef>
#include <cstdint>

namespace sonar::net {

#if defined(SL_PLATFORM_WINDOWS)
using HostSocket = uintptr_t; // SOCKET
#else
using HostSocket = int;
#endif
inline constexpr HostSocket no_socket = static_cast<HostSocket>(-1);

// Starts and stops the host's sockets (Winsock's WSAStartup and WSACleanup; nothing on POSIX). False when the host
// has none.
bool host_start();
void host_stop();

enum class Kind : uint8_t { stream, datagram };

// A new non-blocking socket, closed on exec, of the family and kind. SL_ERROR_UNSUPPORTED for a family the host
// lacks, SL_ERROR_IO otherwise. An IPv6 socket takes IPv6 alone.
sl_result host_open(sl_net_family family, Kind kind, HostSocket& out);
// Closes a socket; `abort` resets a TCP connection, dropping what is unsent.
void host_close(HostSocket socket, bool abort);

// Options. Each returns false when the host refuses it.
bool host_set_no_delay(HostSocket socket);
bool host_set_broadcast(HostSocket socket);
bool host_set_reuse(HostSocket socket); // a listener's: rebind a port whose connections are closing, never steal one

// SL_ERROR_BUSY for an address in use, SL_ERROR_IO for anything else.
sl_result host_bind(HostSocket socket, const sl_net_addr& local);
sl_result host_listen(HostSocket socket, uint32_t backlog);

// What a send or receive did.
enum class Io : uint8_t {
    ok,          // done, the count written
    would_block, // nothing now
    ended,       // a TCP receive: the peer finished sending, and every byte is read
    refused,     // a datagram's ICMP refusal reported back, which a UDP receive skips
    too_big,     // a datagram longer than the host sends
    denied,      // a broadcast without SO_BROADCAST
    failed       // the connection failed: `error` says why
};

// Begins a connection: Io::ok when made at once, Io::would_block while it is being made, Io::failed with `error`.
Io host_connect(HostSocket socket, const sl_net_addr& remote, sl_net_error& error);
// Takes a waiting connection, non-blocking like every socket here: Io::ok with `out` and `remote`, Io::would_block
// with none waiting, Io::failed when the host refuses.
Io host_accept(HostSocket listener, HostSocket& out, sl_net_addr& remote);
Io host_send(HostSocket socket, const void* data, size_t size, size_t& sent, sl_net_error& error);
Io host_receive(HostSocket socket, void* buffer, size_t capacity, size_t& received, sl_net_error& error);
// Io::ok and Io::ended without taking a byte when data or the end of it waits; Io::would_block with neither.
Io host_peek(HostSocket socket, sl_net_error& error);
// Ends a TCP connection's sending.
void host_finish(HostSocket socket);
Io host_send_to(HostSocket socket, const sl_net_addr& to, const void* data, size_t size);
// The next datagram, its first `capacity` bytes, the rest dropped.
Io host_receive_from(HostSocket socket, void* buffer, size_t capacity, size_t& received, sl_net_addr& from);
// The next datagram's size, peeked into `scratch` and left waiting; 0 with none.
size_t host_datagram_size(HostSocket socket, void* scratch, size_t capacity);

// The error a connection's failure left, taking it; SL_NET_ERROR_NONE for none.
sl_net_error host_take_error(HostSocket socket);
// Bytes waiting to be read, as the host counts them.
size_t host_readable(HostSocket socket);
bool host_local_addr(HostSocket socket, sl_net_addr& out);
bool host_peer_addr(HostSocket socket, sl_net_addr& out);

// Readiness. poll_want turns SL_NET_READABLE and SL_NET_WRITABLE into a HostPollFd's events; poll_got turns its
// revents back into the events that hold, an error or hang-up holding for both.
#if defined(SL_PLATFORM_WINDOWS)
struct HostPollFd { // WSAPOLLFD's layout
    uintptr_t fd;
    short events;
    short revents;
};
#else
struct HostPollFd { // pollfd's layout
    int fd;
    short events;
    short revents;
};
#endif
short poll_want(uint32_t events);
uint32_t poll_got(short revents);
// Waits until one of `count` sockets is ready or `timeout_ms` passes (-1: no limit). False when the host's poll fails.
bool host_poll(HostPollFd* fds, size_t count, int timeout_ms);
// One socket's events of `events` that hold now, without waiting.
uint32_t host_ready_now(HostSocket socket, uint32_t events);

// A waker: a pipe or socket pair whose read end a poll watches, so another thread can end the poll.
struct Waker {
    HostSocket read_end = no_socket;
    HostSocket write_end = no_socket;
};
bool waker_open(Waker& waker);
void waker_close(Waker& waker);
void waker_signal(const Waker& waker);
void waker_drain(const Waker& waker);

// The host resolver's addresses of `family` (either with SL_NET_ANY) for a name, ports 0, each once and in its
// order, up to `capacity`. SL_ERROR_NOT_FOUND for a name it has no address of, SL_ERROR_IO when it could not ask.
sl_result host_resolve(const char* name, sl_net_family family, sl_net_addr* out, uint32_t capacity, uint32_t& count);
// The address the host's route to other networks leaves from, found by connecting a UDP socket, which sends nothing.
sl_result host_route_address(sl_net_family family, sl_net_addr& out);

} // namespace sonar::net
