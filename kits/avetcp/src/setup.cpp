// SPDX-License-Identifier: GPL-3.0-or-later
// The set-up calls: the stack's parameters, the interfaces, the routes, DHCP and PPP. They check and return as the
// console's did; what they would have set up, the host has.
#include "internal.hpp"
#include "names.h"

#include <cstring>

using namespace sonar;
using namespace sonar::avetcp;

namespace {

// The work area AT_SetWorkArea wants, the console's calc_work_area_size: a stack and its overhead for each of the
// stack's threads, two buffers for each TCB, the buffer pool twice and the modem's ring.
int32_t work_area_size(const sl_avetcp_transport_params& params) {
    int32_t threads = params.with_ethernet ? 3 : 2;
    if (params.with_ppp)
        threads += 2;
    return (params.thread_stack_size + 0x328) * threads + (params.tcp_buffer_size + 12) * params.tcp_socket_count * 2 +
           static_cast<int32_t>(params.buffer_pool_size * 2 + params.modem_ring_size);
}

bool has_dhcp_lease() { return g_kit.dhcp_state >= 3 && g_kit.dhcp_state <= 5; }

alignas(std::max_align_t) uint8_t g_modem_property[0x100];

} // namespace

// 0 for a priority from 0 to 0x1F, kept for the next avetcp_init's thread; -1 otherwise.
extern "C" int32_t NetSetDefaultThreadPriority(int32_t priority) {
    if (priority < 0 || priority > 0x1F)
        return -1;
    g_kit.priority = priority;
    return 0;
}

// Writes the parameters to *out, when not NULL, and returns the work area they need, the console's sum: each UDP
// socket's 0x44 bytes and each TCB's 0x544, the ring, and the threads' and buffers' room.
extern "C" int32_t AT_GetInitParam(sl_avetcp_transport_params* out) {
    const sl_avetcp_transport_params& params = g_kit.params;
    if (out)
        *out = params;
    return params.udp_socket_count * 0x44 + params.tcp_socket_count * 0x544 + params.ring_buffer_size +
           work_area_size(params);
}

// Keeps the parameters and returns the work area they need; -1, keeping none, for more than 0x200 UDP sockets or
// 0x400 TCBs, or a TCP buffer outside 0x400 to 0xFFFF.
extern "C" int32_t AT_SetInitParam(sl_avetcp_transport_params* params) {
    if (!params || params->udp_socket_count > max_udp || params->tcp_socket_count > max_tcp ||
        params->tcp_buffer_size < 0x400 || params->tcp_buffer_size > 0xFFFF)
        return -1;
    g_kit.params = *params;
    return AT_GetInitParam(nullptr);
}

// 0 for a work area of at least AT_GetInitParam's size, which the kit does not use, since it allocates its own; -1
// for a smaller one.
extern "C" int32_t AT_SetWorkArea(uint8_t*, int32_t size) {
    if (size < 0 || size < AT_GetInitParam(nullptr))
        return -1;
    return 0;
}

// 0 for a mode from 0 to 4, the host's to negotiate; -1 otherwise.
extern "C" int32_t AT_SetEtherNegoMode(int32_t mode) { return mode >= 0 && mode <= 4 ? 0 : -1; }

extern "C" void arp_start(void) {}
extern "C" int32_t arp_term(void) { return 0; }
// The Ethernet interface: 0, its index.
extern "C" int16_t dix_init(void) { return 0; }
extern "C" void dix_term(void) {}
extern "C" int16_t init_loopback(void) { return 0; }
extern "C" int32_t loopback_shutdown(void) { return 0; }

// 1 when the host has an address of its own to reach other networks by, of either family; 0 when not.
extern "C" int16_t query_link_status(void) {
    sl_net_addr address{};
    return sl_net_local_address(SL_NET_IPV4, &address) == SL_OK || sl_net_local_address(SL_NET_IPV6, &address) == SL_OK
               ? 1
               : 0;
}

// The interface's addresses, the host's already: 0 for an IPv4 request and an IPv6 one of a prefix from 0 to 0x80;
// -2 for a negative interface, NULL, another family or another prefix.
extern "C" int16_t if_config(int16_t iface, void* request) {
    if (iface < 0 || !request)
        return -2;
    const sl_avetcp_if_config* config = static_cast<const sl_avetcp_if_config*>(request);
    if (config->family == 4)
        return 0;
    if (config->family == 6)
        return config->ipv6.prefix_len < 0 || config->ipv6.prefix_len > 0x80 ? -2 : 0;
    return -2;
}

// 0 for an operation of 0, 4 or 6; -2 for a negative interface or another operation.
extern "C" int16_t if_down(int16_t idx, int32_t op) {
    if (idx < 0)
        return -2;
    return op == 0 || op == 4 || op == 6 ? 0 : -2;
}

extern "C" int32_t route4_add(intptr_t, intptr_t, intptr_t) { return 0; }
extern "C" int32_t route4_del(intptr_t, intptr_t, intptr_t) { return 0; }

// The broadband adapter's status byte: 0, an adapter at rest.
extern "C" uint32_t exi_read_status_byte(void) { return 0; }

extern "C" uint32_t NetStringLength(const char* text) { return static_cast<uint32_t>(std::strlen(text)); }

// 0, DHCP made ready; -1 for a negative interface.
extern "C" int16_t DHCP_init(int16_t iface) {
    if (iface < 0)
        return -1;
    g_kit.dhcp_state = 0;
    return 0;
}

// 0 for a name of 1 to 0x1F bytes, not sent since no request is; -1 for NULL or another length.
extern "C" int16_t DHCP_hostname(char* hostname) {
    if (!hostname)
        return -1;
    const uint16_t length = static_cast<uint16_t>(std::strlen(hostname));
    return length != 0 && length < 0x20 ? 0 : -1;
}

// The host's own IPv4 address as the lease's: its bytes in the console's memory order, an all-ones mask and the
// address as the broadcast, and 0. 1, the console's "no answer", when the host has no IPv4 address; -1 before
// DHCP_init, after a lease, or for NULL outputs.
extern "C" int16_t dhcp_discover_and_request(int16_t, int32_t, int32_t, void*, int32_t* address, int32_t* netmask,
                                             int32_t* broadcast, int32_t) {
    Kit& kit = g_kit;
    if (kit.dhcp_state != 0 || !address || !netmask || !broadcast)
        return -1;
    sl_net_addr host{};
    if (sl_net_local_address(SL_NET_IPV4, &host) != SL_OK) {
        kit.dhcp_state = -1;
        return 1;
    }
    std::memcpy(address, host.bytes, 4);
    *netmask = -1;
    *broadcast = *address;
    kit.dhcp_state = 3;
    return 0;
}

// The lease's router: 0, none, since the host routes. -1 without a lease.
extern "C" int16_t DHCP_get_gateway(void*, int32_t* router) {
    if (!has_dhcp_lease())
        return -1;
    if (router)
        *router = 0;
    return 0;
}

// The lease's domain and servers: empty and 0, since names go to the host's resolver. -1 without a lease.
extern "C" int16_t DHCP_get_dns(void*, char* domain, int32_t* dns1, int32_t* dns2) {
    if (!has_dhcp_lease())
        return -1;
    if (domain)
        domain[0] = '\0';
    if (dns1)
        *dns1 = 0;
    if (dns2)
        *dns2 = 0;
    return 0;
}

// The lease's times: 0xFFFFFFFF, a lease that never ends. -1 without a lease.
extern "C" int16_t dhcp_get_lease_times(int32_t* lease, int32_t* renew, int32_t* rebind) {
    if (!has_dhcp_lease())
        return -1;
    if (lease)
        *lease = -1;
    if (renew)
        *renew = -1;
    if (rebind)
        *rebind = -1;
    return 0;
}

// Lets the lease go: 0, and DHCP is as after DHCP_init.
extern "C" int32_t DHCP_release(int32_t, int32_t, int32_t) {
    g_kit.dhcp_state = 0;
    return 0;
}

extern "C" void dhcp_stop(void) {}

// DHCP's state: -2 before DHCP_init, 0 after it, -1 with no answer, 3 bound.
extern "C" int32_t get_task_count(void) { return g_kit.dhcp_state; }

// -1, the console's failure, so a game's PPPoE or modem set-up stops at once. Counted.
extern "C" int16_t ppp_init(void) {
    count(g_kit.left_out_calls);
    return -1;
}

extern "C" int32_t ppp_term(void) {
    count(g_kit.left_out_calls);
    return 0;
}

// -1, a session that cannot start. Counted.
extern "C" int32_t ppp_start(void*) {
    count(g_kit.left_out_calls);
    return -1;
}

extern "C" int32_t ppp_stop(void*) {
    count(g_kit.left_out_calls);
    return 0;
}

// A link that is down: *status zeroed, and 0. Counted.
extern "C" int16_t ppp_stat(sl_avetcp_link_status* status) {
    count(g_kit.left_out_calls);
    if (status)
        *status = sl_avetcp_link_status{};
    return 0;
}

extern "C" int32_t ppp_get_opt(int32_t, int32_t) {
    count(g_kit.left_out_calls);
    return 0;
}

// The modem's settings, which no modem takes: a static buffer of the kit's, not copied into. Counted.
extern "C" uint8_t* ppp_set_modem_property(void*) {
    count(g_kit.left_out_calls);
    return g_modem_property;
}
