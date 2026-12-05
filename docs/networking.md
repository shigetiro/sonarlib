# Networking

The network module gives TCP and UDP sockets, name lookup and the host's own address. A port seldom calls it itself. A
kit that stands in for a console's network stack or a game's network middleware calls it from the stack's seams, so the
game's own protocol code runs as the decompilation wrote it and its packets go out through the host's sockets. The
AVE-TCP kit is one, for the TCP/IP stack games linked for the broadband adapter
([AVE-TCP](kits-and-formats.md#ave-tcp)). The API is in `sonar/net.h`, and the header gives each call's contract.

## Starting the network

`sl_net_init` starts the network after `sl_init`, on any thread, with a thread that watches every socket and makes every
callback, and one that looks names up. `sl_net_shutdown` stops it, closing every open socket with a reset, and
`sl_shutdown` does too, before it stops the CPU model. On a host without sockets `sl_net_init` returns
`SL_ERROR_UNSUPPORTED`, and a game whose network is optional goes on without it, as on a console with no adapter.

`sl_net_addr` holds an IPv4 or IPv6 address in network byte order, as the address is written, and a port number. A
console stack that kept addresses in its own byte order converts them at the kit's seam, once. `sl_net_addr_parse` and
`sl_net_addr_format` read and write numeric addresses.

## Sockets

Nothing in the module blocks. `sl_net_tcp_connect` begins a connection and returns at once, and the socket stays
connecting until `sl_net_get_status` says it is connected or failed. `sl_net_send` takes what the host's buffer has
room for and `sl_net_receive` what has arrived, either of which may be 0 bytes with `SL_OK`:

```c
sl_net_tcp_desc tcp = {SL_SIZE(sl_net_tcp_desc)};
tcp.remote = server;
tcp.flags = SL_NET_TCP_NO_DELAY;
sl_net_socket socket;
result = sl_net_tcp_connect(&tcp, &socket);

size_t sent = 0, received = 0;
sl_net_send(socket, request, request_size, &sent); /* sent may be less than request_size */
sl_net_receive(socket, reply, sizeof reply, &received);
```

A kit whose console stack kept a send ring keeps the bytes the host did not take and sends them when the socket is
writable again. A refused or reset connection is not an error of the call that finds it: `sl_net_get_status` reports
it, and later sends and receives return `SL_ERROR_IO`. `sl_net_close` closes in order; `SL_NET_CLOSE_ABORT` resets
instead, as a console stack's abort did. `sl_net_tcp_finish` ends a connection's sending and keeps its receiving.
`sl_net_tcp_listen` listens on a local port, and `sl_net_tcp_accept` takes a waiting connection, or the zero socket
with none waiting.

`sl_net_udp_open` binds a UDP socket. `sl_net_send_to` sends a datagram whole or not at all, and `sl_net_receive_from`
takes the next one. While a datagram waits, `sl_net_get_status` gives its size as `readable`, for a kit whose console
read a datagram's size before its bytes.

## Waiting for a socket

`sl_net_watch` asks for one callback when a socket can be read or written. It runs once on the network's thread and
the watch is then gone, so the kit watches again after acting on it. That thread is not a game thread, and every other
socket waits while a callback runs, so a kit reaches its game's threads by raising an interrupt
([Interrupts](threads-and-memory.md#interrupts)), whose handler wakes the stack's thread or runs the game's callback
as the console's stack did:

```c
static void ready(void* user, sl_net_socket socket, uint32_t events) {
    struct kit_socket* s = user;
    s->events |= events;
    sl_os_irq_raise(s->kit->irq); /* the game's threads see it in interrupt context */
}

sl_net_watch(socket, SL_NET_READABLE | SL_NET_WRITABLE, ready, s);
```

A callback must not call `sl_net_shutdown`.

## Names

`sl_net_lookup_begin` looks a name up on the lookup thread while the caller goes on. `sl_net_lookup_get` returns
`SL_ERROR_BUSY` until the lookup is done, so a kit whose console stack polled for an answer polls it, and one that took
a callback passes one to `sl_net_lookup_begin`. `sl_net_lookup_free` releases a lookup once it is done.

### Sending a game's names elsewhere

The servers a game was written for are often gone. `sl_net_settings_bind`, on the main thread after `sl_init`,
registers `sonar.net.hosts`: pairs of a name and a numeric address, which lookups of the name give ahead of the host's
resolver. In the settings file:

```ini
[sonar.net]
hosts = "game.example.net=192.0.2.10 game.example.net=2001:db8::10"
```

A name the setting holds is answered from it alone, so a lookup of a family it lists no address of finds nothing. A
pair that does not parse is logged and skipped.

## The host's address, determinism and hosts

Some console stacks report the console's own address to the game, which sends it to a server or another player.
`sl_net_local_address` gives the address of the interface the host's route to other networks leaves by, without
sending a packet.

While the CPU model runs in deterministic mode ([Deterministic mode](threads-and-memory.md#deterministic-mode)),
`sl_net_init`, sockets and lookups return `SL_ERROR_UNSUPPORTED`, so nothing from outside reaches a run that replays.
A kit treats that as a console with no network adapter.
A network started with `SL_NET_INIT_LIVE` in `sl_net_desc.flags` is the exception: its sockets and lookups work in
deterministic mode, for a test that drives a deterministic run against a server on the host. What they bring is not
recorded, so such a run is not one a recording replays. The flag lasts until `sl_net_shutdown`.

The module uses POSIX sockets on Linux and macOS and Winsock on Windows. Only Linux is tested. On Windows before
Windows 10 version 2004 a refused connection stays connecting and its watch is never called.
