// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   AVE-TCP, the TCP/IP stack GameCube games linked for the broadband adapter, for any port whose game links it: its
   sockets, its name lookups and its set-up, under AVE-TCP's names, on core's network (sonar/net.h). The host's
   sockets carry the game's connections; no packet is built, no adapter is driven and no stack runs. The game's own
   network code, its protocol and its sessions, is the game's, compiled as it is; a port leaves the stack's units out
   of its build and links this kit.

   AVE-TCP's names are AVE-TCP's interface, not sonarlib's API: no sonarlib header declares them, and the port's
   decompilation does. Where a name the stack had is lost, the kit takes pso-decomp's. The kit defines, with C linkage,
   the 55 functions a game calls:

   - set-up: avetcp_init, avetcp_term, NetSetDefaultThreadPriority, AT_GetInitParam, AT_SetInitParam, AT_SetWorkArea,
     AT_SetEtherNegoMode, arp_start, arp_term, dix_init, dix_term, init_loopback, loopback_shutdown,
     query_link_status, if_config, if_down, route4_add and route4_del;
   - DHCP: DHCP_init, DHCP_hostname, dhcp_discover_and_request, DHCP_get_gateway, DHCP_get_dns,
     dhcp_get_lease_times, DHCP_release, dhcp_stop and get_task_count;
   - PPP, left out: ppp_init, ppp_term, ppp_start, ppp_stop, ppp_stat, ppp_get_opt and ppp_set_modem_property;
   - TCP: tcp_create, tcp_bind, tcp_connect, tcp_send, tcp_receive, tcp_stat, tcp_get_opt, tcp_abort and tcp_delete;
   - UDP: udp_open, udp_send and udp_close;
   - DNS: dns_init, dns_term, dns_set_server, dns_clear_server, dns_open_addr, dns_get_addr and dns_close;
   - the adapter's status byte, exi_read_status_byte, and NetStringLength.

   It needs nothing from the game. The records the two sides share are in sonar/kit/avetcp/layouts.h. A port whose
   game also called the stack's get_launch_dol_context, which is not the network's, defines it itself.

   The kit is a static library in every build, the shared one too, so its functions carry no SL_API.

   What the stack did, the kit does on core:

   - **The stack's thread.** avetcp_init creates, in core os, a queue, a condition and the stack's thread, at
     NetSetDefaultThreadPriority's priority mapped as kits/dolphin_os maps a thread's, so the default, 0x10, is the
     main thread's. Net's call backs, on net's threads, only check that their socket is still the one they were made
     for and send to the queue without blocking; the stack's thread then reads and writes the host's sockets and
     makes the completions. The game's call backs so run on a game thread, the stack's, as they ran on the console's
     dispatch thread. A call with no completion function waits on the condition, and the stack's thread runs
     meanwhile.
   - **TCP.** The table has AT_SetInitParam's count of TCBs, allocated round-robin as the console's were. Each call
     checks its arguments and its TCB's state in the console's order and returns the console's codes. tcp_connect
     begins a host connection from the address tcp_bind kept, with SL_NET_TCP_NO_DELAY, since the console's stack
     gave each send to the wire at once; the host's refusal to make one is -6. tcp_stat's state is the host's at the
     call: connecting is SYN_SENT (2), connected ESTABLISHED (4), finished CLOSE_WAIT (5), failed -1, and an aborted
     or unconnected TCB CLOSED (0). A send gives the host what it takes and keeps the rest in a ring of the TCB's send
     buffer's size, completing with 0 when the ring has it, as the console's completed when its ring had it; a
     receive completes with the bytes the host has, -7 at the end of the data, and -11 after a failure, or waits for
     them; a failure completes a waiting call with -8 for a timeout and -5 otherwise, the send first. Completions are
     the console's: the call back, then the call marked done, and option 0x2020 makes a call completed inside itself
     return its status. Options are checked and kept as the console's were; the send and receive buffers' sizes and
     0x2020 change what the kit does, and the rest are the host's to decide.
   - **UDP.** udp_open binds a host socket to the source port on the family's any address and keeps the remote
     address and port, taking datagrams from that remote alone when one is given. A datagram is given to the receive
     function in the console's two phases as a UdpDatagram, its destination the socket's local address. udp_send
     sends its buffers as one datagram; the host's SL_ERROR_BUSY is -0x101 and an address it cannot reach -6, after
     the event function is told 0x80. udp_close tells the event function 0xFF, as the console's did.
   - **DNS.** dns_set_server keeps the console's two servers, checked as the console checked them, but lookups go to
     core's (sl_net_lookup_begin, with sonar.net.hosts ahead of the host's resolver); with no server set,
     dns_open_addr returns -0x44, as the console's did. Query type 0 asks for either family. dns_get_addr waits in
     mode 0 and polls in mode 0xFFFFFFFF; the host's "not found" is -0x47 and its failure -0x45.
   - **Set-up.** The thread priority, the transport's parameters with the console's size formula, the work area and
     the Ethernet mode are checked and returned as the console's were; the work area is not used, since the kit
     allocates its own. ARP, the Ethernet interface, the loopback, the interface's addresses and the routes do
     nothing and succeed, with the console's argument checks. query_link_status is 1 when the host has an address of
     its own (sl_net_local_address), and 0 when not. dhcp_discover_and_request gives the host's own IPv4 address,
     with an all-ones mask and itself as the broadcast address, or returns 1, the console's "no answer", when the host
     has none; the gateway and the DNS servers are 0, the domain empty, and the lease times 0xFFFFFFFF, a lease that
     never ends.

   Not done: PPP, PPPoE and the modem (ppp_init returns -1, the console's failure, ppp_stat gives a zeroed link
   status, and the rest return as for a session that never started, each counted in left_out_calls), dns_get_addr's
   call back mode (-2, counted), IPv6 interface set-up, the stack's ICMP events, a listening TCP socket, and the
   stack's own timing: completions run when the host's sockets are ready. Differences the kit keeps are in
   docs/kits-and-formats.md, "AVE-TCP".

   Addresses are in the console's memory order, which is network order: a NetworkAddress's bytes are the address's,
   and a 32-bit address the game passes or the kit writes as a number (route4_add's, DHCP's, if_config's) holds the
   address's bytes in the order the console's memory held them, which on a little-endian host is not the number the
   console saw. Ports and lengths are numbers. AVE-TCP's uaddr must be an integer a host pointer fits in: the port
   declares it as uintptr_t, and saddr as intptr_t, as it declares the address types of sonarlib's host64 rewrite
   pass; dns_get_addr takes either 0xFFFFFFFF or UINTPTR_MAX as the polling mode. A port checks the rest of its
   declarations with sonar/kit/avetcp/layout_check.h. */
#ifndef SONAR_KIT_AVETCP_AVETCP_H
#define SONAR_KIT_AVETCP_AVETCP_H

#include <sonar/net.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** How sl_avetcp_init sets the kit up. A zeroed desc takes every default. */
typedef struct sl_avetcp_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_avetcp_desc); /**< in C: SL_SIZE(sl_avetcp_desc) */
    /** How the kit starts core's network when the port has not started it; NULL takes net's defaults. Ignored when
        the network runs already. */
    const sl_net_desc* net;
} sl_avetcp_desc;

/** The kit's counts since sl_avetcp_init, from sl_avetcp_get_stats: what the console's stack would have done
    otherwise. */
typedef struct sl_avetcp_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_avetcp_stats); /**< in C: SL_SIZE(sl_avetcp_stats) */
    uint64_t datagrams_declined; /**< datagrams a UDP receive function declined in its first phase, dropped */
    uint64_t datagrams_cut;      /**< datagrams longer than the buffer the receive function gave, cut short */
    uint64_t datagrams_filtered; /**< datagrams from other than a socket's remote, dropped */
    uint64_t left_out_calls;     /**< calls of what the kit leaves out: PPP's, and dns_get_addr's call back mode */
    uint64_t host_errors;        /**< host failures the kit turned into the console's codes */
} sl_avetcp_stats;

/** Sets the kit up, after sl_init and before the game's avetcp_init, and starts core's network when the port has
    not (sl_net_is_initialized), with desc->net; sl_avetcp_shutdown stops it if this started it. NULL takes every
    default. Returns SL_OK; SL_ERROR_ALREADY_INITIALIZED until sl_avetcp_shutdown; SL_ERROR_INVALID_ARGUMENT for a
    desc of a size the kit does not know; and the network's errors, among them SL_ERROR_UNSUPPORTED on a host without
    sockets or in deterministic mode, when the port reports no adapter and the game goes on without one, as it would
    on a console. Main thread. */
sl_result sl_avetcp_init(const sl_avetcp_desc* desc);
/** Stops the kit: ends what avetcp_init made, if the game did not end it with avetcp_term (every socket aborted, a
    waiting call given -5, every lookup freed, the stack's thread joined), destroys the kit's os objects, resets its
    state, and stops core's network if sl_avetcp_init started it. Safe before sl_avetcp_init, and after sl_os_stop.
    Main thread, before sl_shutdown, while no call of the game's into the kit runs on another thread. */
void sl_avetcp_shutdown(void);
/** The kit's counts. Returns SL_OK, or SL_ERROR_INVALID_ARGUMENT for NULL or a struct of a size the kit does not
    know. Any thread; the counts are read without a lock, so a call on another thread may be part-way through its
    counting. */
sl_result sl_avetcp_get_stats(sl_avetcp_stats* stats);

SL_EXTERN_C_END

#endif
