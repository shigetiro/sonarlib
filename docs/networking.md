# Networking

This page covers the network module: TCP and UDP sockets on the host's, name lookup, and the host's own address. A
port seldom calls it itself. A kit that stands in for a console's network stack, or for a game's network middleware,
calls it from the stack's seams, so the game's own protocol code runs as the decompilation wrote it and its packets go
out through the host's sockets. Read it when you write such a kit, or bind the network's setting in a port.

The API is in `sonar/net.h`; the header gives each function's full contract. The AVE-TCP kit is such a kit, for the
TCP/IP stack GameCube games linked for the broadband adapter ([AVE-TCP](kits-and-formats.md#ave-tcp)).

## Starting the network

`sl_net_init` starts the network after `sl_init`, on any thread. It starts the host's sockets, net's thread, which
watches every socket and makes every call back, and a thread that looks names up:

```c
sl_net_desc net = {SL_SIZE(sl_net_desc)};
net.max_sockets = 64; /* 0: 256 */
sl_result result = sl_net_init(&net);
```

`NULL` takes every default. `sl_net_shutdown` stops it, and `sl_shutdown` does too, before it stops the CPU model:
every socket still open is closed with a reset, every lookup is dropped, and net's threads are joined once a call back
being made returns. A call back must not stop the network itself.

On a host without sockets, `sl_net_init` returns `SL_ERROR_UNSUPPORTED`. A game whose network is optional goes on
without it, as it would on a console with no adapter.

## Addresses

`sl_net_addr` holds an IPv4 or IPv6 address and a port. The address's bytes are in network order, as the address is
written, so 192.0.2.1 is `{192, 0, 2, 1}`; the port is a number. A console's stack that kept addresses in its own byte
order changes them at the kit's seam, once.

```c
sl_net_addr server;
sl_net_addr_parse("192.0.2.10", 9100, &server);

char text[SL_NET_ADDR_TEXT_MAX];
sl_net_addr_format(&server, text, sizeof text, NULL); /* "192.0.2.10" */
```

`sl_net_addr_parse` and `sl_net_addr_format` need no `sl_net_init` and read and write numeric addresses only: dotted
IPv4, and IPv6 as RFC 4291 reads it and RFC 5952 writes it. An address zeroed but for its family and port is the
family's any address, which a listening or UDP socket binds to take every local address.

## TCP

`sl_net_tcp_connect` begins a connection and returns at once. The connection is connecting until `sl_net_get_status`
says it is connected or failed:

```c
sl_net_tcp_desc tcp = {SL_SIZE(sl_net_tcp_desc)};
tcp.remote = server;
tcp.flags = SL_NET_TCP_NO_DELAY;
sl_net_socket socket;
result = sl_net_tcp_connect(&tcp, &socket);
```

Nothing in the module blocks. `sl_net_send` takes what the host's buffer has room for and `sl_net_receive` what has
arrived, and either takes 0 bytes when there is none, which is `SL_OK`:

```c
size_t sent = 0, received = 0;
sl_net_send(socket, request, request_size, &sent); /* sent may be less than request_size */
sl_net_receive(socket, reply, sizeof reply, &received);
```

A kit whose console stack kept a send ring keeps the bytes the host did not take and sends them when the socket is
writable again. A failure, a refused or a reset connection, is not an error of the call that finds it:
`sl_net_get_status` gives it as an `sl_net_error`, and a send or receive on a failed socket returns `SL_ERROR_IO`.

| State | Means |
|---|---|
| `SL_NET_STATE_CONNECTING` | the connection begun is not yet made |
| `SL_NET_STATE_CONNECTED` | data goes both ways |
| `SL_NET_STATE_FINISHED` | the peer has finished sending; what it sent may still be read |
| `SL_NET_STATE_LISTENING` | a listening socket |
| `SL_NET_STATE_OPEN` | a UDP socket |
| `SL_NET_STATE_FAILED` | the connection failed or was reset; `error` says why |

`sl_net_tcp_finish` ends a connection's sending and keeps its receiving, so the peer reads the end of the data.
`sl_net_close` closes in order, sending what was sent before the host finishes the connection;
`SL_NET_CLOSE_ABORT` resets it instead, as a console stack's abort did.

`sl_net_tcp_listen` listens on a local address and port, and `sl_net_tcp_accept` takes a waiting connection, or the
zero socket with none waiting. Connections it accepts are connected at once.

## UDP

`sl_net_udp_open` binds a UDP socket. `sl_net_send_to` sends one datagram whole, or returns `SL_ERROR_BUSY` and sends
nothing; `sl_net_receive_from` takes the next datagram, its first `capacity` bytes, and drops the rest. While a
datagram waits, `sl_net_get_status` gives its size as `readable`, so a kit that read a datagram's size before its
bytes, as a console's two-phase receive did, has it without taking the datagram:

```c
sl_net_udp_desc udp = {SL_SIZE(sl_net_udp_desc)};
udp.local.family = SL_NET_IPV4; /* any address, port 0: the host chooses one */
sl_net_socket peer;
sl_net_udp_open(&udp, &peer);

sl_net_status status = {SL_SIZE(sl_net_status)};
sl_net_get_status(peer, &status);
if (status.readable)
    sl_net_receive_from(peer, packet, sizeof packet, &received, &from);
```

`SL_NET_UDP_BROADCAST` lets a socket send to a broadcast address.

## Waiting for a socket

`sl_net_watch` asks for one call back when a socket can be read or written. The call back runs once on net's thread,
and the watch is then gone; the caller watches again after acting on it. A socket has one watch, which a new call
replaces, and closing the socket cancels it:

```c
static void ready(void* user, sl_net_socket socket, uint32_t events) {
    struct kit_socket* s = user;
    s->events |= events;
    sl_os_irq_raise(s->kit->irq); /* the game's threads see it in interrupt context */
}

sl_net_watch(socket, SL_NET_READABLE | SL_NET_WRITABLE, ready, s);
```

Net's thread is not a game thread. A call back may call any function of the module but `sl_net_shutdown`, and should
return soon, since every other socket waits for it. A kit reaches its game's threads from there by raising an
interrupt with `sl_os_irq_raise` ([Interrupts](threads-and-memory.md#interrupts)), whose handler wakes the stack's
thread or runs the game's callback as the console's stack did.

| Event | Holds when |
|---|---|
| `SL_NET_READABLE` | data or the end of it on a connection, a datagram, a connection waiting to be accepted, or a failure |
| `SL_NET_WRITABLE` | room to send, a connection made, or a failure |

## Names

`sl_net_lookup_begin` looks a name up on net's lookup thread while the caller goes on. Lookups are answered one at a
time, in the order begun; a numeric address is its own answer. `sl_net_lookup_get` returns `SL_ERROR_BUSY` until the
lookup is done, so a kit whose console stack polled for an answer polls it, and one with a call back passes `fn`:

```c
sl_net_lookup lookup;
sl_net_lookup_begin("game.example.net", SL_NET_IPV4, NULL, NULL, &lookup);
/* ... later ... */
sl_net_addr addrs[4];
uint32_t count = 0;
result = sl_net_lookup_get(lookup, addrs, 4, &count); /* SL_ERROR_BUSY while it runs */
if (result != SL_ERROR_BUSY)
    sl_net_lookup_free(lookup);
```

A lookup keeps at most `SL_NET_LOOKUP_MAX` addresses, each port 0. `SL_ERROR_NOT_FOUND` means the name has no address
of the family, and `SL_ERROR_IO` that the host's resolver could not be asked.

### Sending a game's names elsewhere

The servers a game was written for are often gone. `sl_net_settings_bind`, on the main thread after `sl_init`,
registers `sonar.net.hosts`, a string setting the player changes at once: blank-separated pairs of a name and a
numeric address, which lookups of the name, compared without case, give ahead of the host's resolver. In the settings
file:

```ini
[sonar.net]
hosts = "game.example.net=192.0.2.10 game.example.net=2001:db8::10"
```

A name the setting holds is answered from it alone, every pair of the name in the order written, so a lookup of the
other family finds nothing. A pair that does not parse is logged and skipped. The setting's label in the overlay is
"Server names".

## The host's address

Some console stacks report the console's own address to the game, which sends it to a server or another player.
`sl_net_local_address` gives the address of the interface the host's route to other networks leaves by, found without
sending a packet, or `SL_ERROR_NOT_FOUND` with no such route.

## Determinism and replays

While the CPU model runs in deterministic mode ([Deterministic mode](threads-and-memory.md#deterministic-mode)), no
socket is made and no name looked up: `sl_net_init` and those calls return `SL_ERROR_UNSUPPORTED`, so nothing from
outside reaches a run that replays. A kit treats that as a console with no network adapter.

## Hosts

The module uses POSIX sockets on Linux and macOS and Winsock on Windows. Only Linux is tested. On Windows, a refused
connection is reported only on Windows 10 version 2004 and later, whose poll reports a failed connection; on earlier
versions a refused connection stays connecting, and its watch is never called.
