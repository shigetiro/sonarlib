// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The network: TCP and UDP sockets on the host's, name lookup, and the host's own address, for a kit that stands in
   for a console's network stack, as kits/avetcp does for AVE-TCP.

   Nothing blocks. A TCP connection begun by sl_net_tcp_connect is connecting until sl_net_get_status says it is
   connected or failed. A send takes what the host's buffer has room for and a receive what has arrived, either of
   them 0 bytes when there is none; a datagram is sent whole or not at all. A name is looked up on net's own thread
   while the caller goes on.

   Readiness. sl_net_watch asks for one call back when a socket can be read or written, made on net's thread, so a
   caller waits for the host's sockets without polling them. A kit reaches its game's threads from there by raising
   an interrupt (sonar/os.h, sl_os_irq_raise). A lookup calls back the same way when it is done.

   Addresses. sl_net_addr holds an IPv4 or IPv6 address and a port: the address's bytes in network order, as the
   address is written (192.0.2.1 is {192, 0, 2, 1}), and the port as a number.

   Names. The setting sonar.net.hosts, which sl_net_settings_bind registers, gives addresses for names ahead of the
   host's resolver, so a player can send a game's names to servers of their choosing.

   Errors. Before sl_net_init, every call returns SL_ERROR_NOT_INITIALIZED, or does nothing. A zero or stale handle
   is SL_ERROR_INVALID_ARGUMENT, and so is a NULL pointer where a call writes. A socket's own failure, a refused or
   reset connection, is not an error of the call that finds it: sl_net_get_status gives it as an sl_net_error, and
   sends and receives on a failed socket return SL_ERROR_IO. Every function may be called from any thread.

   Deterministic mode. While sonar/os.h's CPU model runs in deterministic mode, no socket is made and no name looked
   up: those calls return SL_ERROR_UNSUPPORTED, so nothing from outside reaches a run that replays. A network started
   with SL_NET_INIT_LIVE is the exception, for a test against a server on the host. */
#ifndef SONAR_NET_H
#define SONAR_NET_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** A socket, made by sl_net_tcp_connect, sl_net_tcp_listen, sl_net_tcp_accept or sl_net_udp_open and freed by
    sl_net_close or sl_net_shutdown. A zero id is no socket. */
typedef struct sl_net_socket {
    uint32_t id; /**< the socket's id; 0 is none */
} sl_net_socket;
/** A name lookup, made by sl_net_lookup_begin and freed by sl_net_lookup_free or sl_net_shutdown. A zero id is no
    lookup. */
typedef struct sl_net_lookup {
    uint32_t id; /**< the lookup's id; 0 is none */
} sl_net_lookup;

/** An address's family. */
typedef enum sl_net_family {
    SL_NET_ANY = 0,  /**< in sl_net_lookup_begin, either family; elsewhere, no address */
    SL_NET_IPV4 = 4, /**< bytes[0..3] hold the address */
    SL_NET_IPV6 = 6  /**< bytes[0..15] hold the address */
} sl_net_family;

/** An address and a port. Zeroed but for its family and port, it is the family's any address, which a socket binds to
    take every local address. */
typedef struct sl_net_addr {
    sl_net_family family; /**< SL_NET_IPV4 or SL_NET_IPV6 */
    uint16_t port;        /**< the port, as a number; 0 where a socket binds means any port */
    uint16_t reserved;    /**< 0 */
    uint8_t bytes[16];    /**< the address in network order; IPv4 uses the first four */
    uint32_t scope_id;    /**< IPv6: the zone of a link-local address, as the host numbers its interfaces; else 0 */
} sl_net_addr;

/** Parses a numeric address, "192.0.2.1" or "2001:db8::1", into *out with the port given. SL_ERROR_INVALID_ARGUMENT
    for text that is neither, or NULL. Needs no sl_net_init. */
SL_API sl_result sl_net_addr_parse(const char* text, uint16_t port, sl_net_addr* out);
/** Writes an address without its port or zone, NUL-terminated: "192.0.2.1", or IPv6 as RFC 5952 writes it,
    "2001:db8::1". The text's length goes to *length when length is not NULL, also when the buffer is too small
    (SL_ERROR_INVALID_ARGUMENT). SL_NET_ADDR_TEXT_MAX bytes always suffice. Needs no sl_net_init. */
SL_API sl_result sl_net_addr_format(const sl_net_addr* addr, char* buffer, size_t capacity, size_t* length);
/** The longest text sl_net_addr_format writes, its NUL included. */
#define SL_NET_ADDR_TEXT_MAX 64

/* ---- Lifetime -------------------------------------------------------------------------------------------- */

/** Describes the network for sl_net_init. A zeroed field means its documented default. */
typedef struct sl_net_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_net_desc); /**< in C: SL_SIZE(sl_net_desc) */
    /** Most sockets open at once; 0 means 256, at most 4096. */
    uint32_t max_sockets;
    /** Most lookups not yet freed; 0 means 32, at most 1024. */
    uint32_t max_lookups;
    /** SL_NET_INIT_* flags; 0 for none. */
    uint32_t flags;
} sl_net_desc;

/** @name sl_net_desc flags */
/** @{ */
/** Sockets and lookups also while the CPU model runs in deterministic mode: for a test that drives a deterministic run
    against a server on the host. What they bring is not recorded, so such a run is not one a recording replays. */
#define SL_NET_INIT_LIVE 0x1u
/** @} */

/** Starts the network: the host's sockets, net's thread, which watches the sockets and makes every call back, and a
    thread that looks names up. NULL means every default. Returns SL_ERROR_NOT_INITIALIZED before sl_init;
    SL_ERROR_ALREADY_INITIALIZED while the network runs; SL_ERROR_INVALID_ARGUMENT for a count out of range or a flag
    it does not know; SL_ERROR_UNSUPPORTED on a host without sockets, or in deterministic mode without
    SL_NET_INIT_LIVE; SL_ERROR_OUT_OF_MEMORY when it cannot allocate or its threads do not start. */
SL_API sl_result sl_net_init(const sl_net_desc* desc);
/** Stops the network: every socket is closed, as SL_NET_CLOSE_ABORT closes it, every lookup is dropped, and net's
    threads are joined, after any call back being made returns and any name the host's resolver is answering is
    answered. A call back must not call it. sl_shutdown does this too. Does nothing while the network is stopped. */
SL_API void sl_net_shutdown(void);
/** Nonzero while the network runs. */
SL_API int sl_net_is_initialized(void);

/** Registers sonar.net.hosts, a string setting the player can change at once: blank-separated pairs of a name and a
    numeric address, "name=address", which lookups of the name, compared without case, give ahead of the host's
    resolver, every pair of the name in the order written. A name the setting holds is answered from it alone, so a
    lookup of another family finds nothing. A pair that does not parse is logged and skipped. Returns
    SL_ERROR_NOT_INITIALIZED before sl_init, or the settings' errors. Main thread. */
SL_API sl_result sl_net_settings_bind(void);

/* ---- Sockets --------------------------------------------------------------------------------------------- */

/** @name Socket flags */
/** @{ */
#define SL_NET_TCP_NO_DELAY 0x1u  /**< TCP: send each write at once, never waiting to fill a segment (Nagle off) */
#define SL_NET_UDP_BROADCAST 0x2u /**< UDP: may send to a broadcast address */
/** @} */

/** Describes a TCP connection for sl_net_tcp_connect. */
typedef struct sl_net_tcp_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_net_tcp_desc); /**< in C: SL_SIZE(sl_net_tcp_desc) */
    sl_net_addr remote;                                 /**< required: the address and port connected to */
    const sl_net_addr* local; /**< the local address and port bound first; NULL lets the host choose */
    uint32_t flags;           /**< SL_NET_TCP_NO_DELAY, or 0 */
} sl_net_tcp_desc;

/** Begins a TCP connection and writes its socket to *out, connecting until sl_net_get_status gives connected or
    failed; data sent meanwhile waits for the connection. Returns SL_ERROR_INVALID_ARGUMENT for an address that is
    not of one family, or the any address; SL_ERROR_BUSY when max_sockets are open; SL_ERROR_UNSUPPORTED for an IPv6
    address on a host without IPv6, or in deterministic mode; SL_ERROR_IO when the host refuses the socket or the
    local address. A refusal that comes later is the socket's status. */
SL_API sl_result sl_net_tcp_connect(const sl_net_tcp_desc* desc, sl_net_socket* out);

/** Describes a listening TCP socket for sl_net_tcp_listen. */
typedef struct sl_net_listen_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_net_listen_desc); /**< in C: SL_SIZE(sl_net_listen_desc) */
    sl_net_addr local; /**< required: the address and port listened on; port 0 lets the host choose one */
    uint32_t backlog;  /**< connections the host keeps waiting to be accepted; 0 means 16 */
    uint32_t flags;    /**< SL_NET_TCP_NO_DELAY, which the connections it accepts take, or 0 */
} sl_net_listen_desc;

/** Listens for TCP connections and writes the socket to *out. Errors as sl_net_tcp_connect's, and SL_ERROR_BUSY when
    the host's address is in use. */
SL_API sl_result sl_net_tcp_listen(const sl_net_listen_desc* desc, sl_net_socket* out);
/** Takes a connection waiting on a listening socket: writes its socket to *out, connected, and its peer's address to
    *remote when remote is not NULL. With none waiting it returns SL_OK and the zero socket. SL_ERROR_INVALID_ARGUMENT
    for a socket that does not listen; SL_ERROR_BUSY when max_sockets are open, and the connection waits on. */
SL_API sl_result sl_net_tcp_accept(sl_net_socket listener, sl_net_socket* out, sl_net_addr* remote);

/** Describes a UDP socket for sl_net_udp_open. */
typedef struct sl_net_udp_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_net_udp_desc); /**< in C: SL_SIZE(sl_net_udp_desc) */
    sl_net_addr local; /**< required: the local address and port bound, the family's any address for every one */
    uint32_t flags;    /**< SL_NET_UDP_BROADCAST, or 0 */
} sl_net_udp_desc;

/** Opens a UDP socket and writes it to *out. Errors as sl_net_tcp_listen's. */
SL_API sl_result sl_net_udp_open(const sl_net_udp_desc* desc, sl_net_socket* out);

/** @name sl_net_close flags */
/** @{ */
#define SL_NET_CLOSE_ABORT 0x1u /**< TCP: drop what is unsent and reset the connection, as an abort does */
/** @} */

/** Closes a socket and frees its handle, and its watch with it. A TCP connection is closed in order: what was sent
    still goes, after which the host finishes the connection on its own; SL_NET_CLOSE_ABORT resets it instead. A zero
    or stale handle does nothing. A call back for the socket already being made may still run. */
SL_API void sl_net_close(sl_net_socket socket, uint32_t flags);
/** Ends a TCP connection's sending after what was sent, keeping its receiving: the peer reads the end of the data.
    SL_ERROR_INVALID_ARGUMENT for a socket that is not a connection. */
SL_API sl_result sl_net_tcp_finish(sl_net_socket socket);

/** Sends up to `size` bytes on a TCP connection: *sent gets how many the host took, 0 when its buffer is full, which
    is SL_OK. A connection still connecting takes nothing. SL_ERROR_IO on a connection that failed or was finished;
    SL_ERROR_INVALID_ARGUMENT for a socket that is not a connection. */
SL_API sl_result sl_net_send(sl_net_socket socket, const void* data, size_t size, size_t* sent);
/** Receives up to `capacity` bytes that have arrived on a TCP connection: *received gets how many, 0 when none has,
    which is SL_OK, as it is once the peer has finished and every byte is read (sl_net_get_status tells the two
    apart). SL_ERROR_IO on a connection that failed; SL_ERROR_INVALID_ARGUMENT for a socket that is not a connection.
    */
SL_API sl_result sl_net_receive(sl_net_socket socket, void* buffer, size_t capacity, size_t* received);

/** Sends one datagram on a UDP socket. Returns SL_ERROR_BUSY when the host's buffer has no room, and nothing is sent;
    SL_ERROR_INVALID_ARGUMENT for a socket that is not UDP, an address of the other family, a broadcast without
    SL_NET_UDP_BROADCAST, or a datagram longer than the host sends; SL_ERROR_IO when the host refuses it. */
SL_API sl_result sl_net_send_to(sl_net_socket socket, const sl_net_addr* to, const void* data, size_t size);
/** Receives the next datagram that has arrived on a UDP socket, its first `capacity` bytes, the rest dropped:
    *received gets how many were copied and *from, when from is not NULL, its sender. With none waiting, SL_OK and 0
    bytes, from left as it was. SL_ERROR_INVALID_ARGUMENT for a socket that is not UDP. */
SL_API sl_result sl_net_receive_from(sl_net_socket socket, void* buffer, size_t capacity, size_t* received,
                                     sl_net_addr* from);

/** What a socket is doing. */
typedef enum sl_net_state {
    SL_NET_STATE_NONE = 0,       /**< no such socket */
    SL_NET_STATE_CONNECTING = 1, /**< TCP: the connection begun is not yet made */
    SL_NET_STATE_CONNECTED = 2,  /**< TCP: data goes both ways */
    SL_NET_STATE_FINISHED = 3,   /**< TCP: the peer has finished sending; what it sent may still be read */
    SL_NET_STATE_LISTENING = 4,  /**< TCP: a listening socket */
    SL_NET_STATE_OPEN = 5,       /**< UDP */
    SL_NET_STATE_FAILED = 6      /**< TCP: the connection failed or was reset; error says why */
} sl_net_state;

/** Why a connection failed. */
typedef enum sl_net_error {
    SL_NET_ERROR_NONE = 0,        /**< it has not */
    SL_NET_ERROR_REFUSED = 1,     /**< nothing listens at the address */
    SL_NET_ERROR_RESET = 2,       /**< the peer reset it */
    SL_NET_ERROR_TIMED_OUT = 3,   /**< the host gave up on the connection or the peer */
    SL_NET_ERROR_UNREACHABLE = 4, /**< no route to the address, or the network is down */
    SL_NET_ERROR_OTHER = 5        /**< anything else the host reports */
} sl_net_error;

/** A socket's state, as sl_net_get_status gives it. */
typedef struct sl_net_status {
    uint32_t struct_size SL_SIZE_INIT(sl_net_status); /**< in C: SL_SIZE(sl_net_status) */
    sl_net_state state;                               /**< where the socket is in its life */
    sl_net_error error;                               /**< SL_NET_STATE_FAILED's reason; otherwise SL_NET_ERROR_NONE */
    /** TCP: bytes that have arrived and wait to be read. UDP: the next datagram's size, 0 with none waiting. As the
        host counts them, which may be fewer than will arrive by the next read. */
    size_t readable;
    sl_net_addr local;  /**< the address and port the socket is bound to; zeroed before the host has bound it */
    sl_net_addr remote; /**< TCP: the peer's; zeroed for a listening or UDP socket */
} sl_net_status;

/** Writes a socket's state to *status, whose struct_size the caller sets. A zero or stale handle gives
    SL_NET_STATE_NONE and SL_ERROR_INVALID_ARGUMENT. */
SL_API sl_result sl_net_get_status(sl_net_socket socket, sl_net_status* status);

/* ---- Readiness ------------------------------------------------------------------------------------------- */

/** @name sl_net_watch events */
/** @{ */
/** Something to read: data or the end of it on a connection, a datagram, a connection waiting to be accepted, or a
    failure. */
#define SL_NET_READABLE 0x1u
/** Room to send, or a connection made, or a failure. */
#define SL_NET_WRITABLE 0x2u
/** @} */

/** A socket's events have come: `events` holds those of the watch's that hold now. Runs on net's thread, which watches
    every socket and calls back one call at a time; it may call any function here but sl_net_shutdown, and should
    return soon, since every other watch waits for it. */
typedef void (*sl_net_ready_fn)(void* user, sl_net_socket socket, uint32_t events);

/** Watches a socket for one of `events`: fn is called once, on net's thread, when one of them holds, which may be at
    once, and the watch is then gone; a caller watches again after acting on it. A socket has one watch, which this
    replaces; events of 0, or a NULL fn, cancel it. SL_ERROR_INVALID_ARGUMENT for another bit in events. */
SL_API sl_result sl_net_watch(sl_net_socket socket, uint32_t events, sl_net_ready_fn fn, void* user);

/* ---- Names ----------------------------------------------------------------------------------------------- */

/** A lookup is done: sl_net_lookup_get no longer returns SL_ERROR_BUSY. Runs on net's thread, as sl_net_ready_fn does.
 */
typedef void (*sl_net_lookup_fn)(void* user, sl_net_lookup lookup);

/** Begins looking up a name, through sonar.net.hosts and then the host's resolver, for addresses of `family`, or of
    either with SL_NET_ANY, and writes the lookup to *out. A numeric address is its own answer. fn, when not NULL, is
    called once when the lookup is done. Lookups are answered one at a time, in the order begun. The name is copied, up
    to 253 bytes. SL_ERROR_INVALID_ARGUMENT for an empty or longer name; SL_ERROR_BUSY when max_lookups are not freed;
    SL_ERROR_UNSUPPORTED in deterministic mode. */
SL_API sl_result sl_net_lookup_begin(const char* name, sl_net_family family, sl_net_lookup_fn fn, void* user,
                                     sl_net_lookup* out);
/** A lookup's answer: up to `capacity` of its addresses into `addrs`, in the order found, their ports 0, and how many
    it found, at most SL_NET_LOOKUP_MAX, to *count. Returns SL_ERROR_BUSY while it runs; SL_ERROR_NOT_FOUND when the
    name has no address of the family; SL_ERROR_IO when the host's resolver could not be asked;
    SL_ERROR_INVALID_ARGUMENT for a zero or stale lookup, or NULL count, or NULL addrs with a capacity. */
SL_API sl_result sl_net_lookup_get(sl_net_lookup lookup, sl_net_addr* addrs, uint32_t capacity, uint32_t* count);
/** The most addresses a lookup keeps. */
#define SL_NET_LOOKUP_MAX 16
/** Frees a lookup, done or not; one not done is dropped, its call back never made. A zero or stale handle does
    nothing. A call back already being made may still run. */
SL_API void sl_net_lookup_free(sl_net_lookup lookup);

/* ---- The host ------------------------------------------------------------------------------------------------ */

/** The address the host sends from to reach other networks, of `family`, its port 0: the address of the interface
    its route to them leaves by, found with no packet sent. SL_ERROR_NOT_FOUND when it has no such route;
    SL_ERROR_UNSUPPORTED for SL_NET_ANY, or in deterministic mode. */
SL_API sl_result sl_net_local_address(sl_net_family family, sl_net_addr* out);

SL_EXTERN_C_END

#endif
