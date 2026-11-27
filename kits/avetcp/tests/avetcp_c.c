// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's headers must be valid C, layout_check.h must check a port's records in a C unit, and the
   kit's AVE-TCP names must link from C. The game's records here are declared as a port's decompilation declares
   them: the TCP group as its own structs, the rest under their game names. */
#include <sonar/kit/avetcp/avetcp.h>
#include <sonar/kit/avetcp/layouts.h>

#include "names.h"

#include <stdint.h>

typedef sl_avetcp_address NetworkAddress;
typedef sl_avetcp_udp_send_options UdpSendOptions;
typedef sl_avetcp_send_buffer send_buffs;
typedef sl_avetcp_udp_datagram UdpDatagram;
typedef sl_avetcp_receive_prefix NetworkReceivePrefix;
typedef sl_avetcp_ipv6_send_options NetIPv6SendOptions;
typedef sl_avetcp_transport_params NetTransportParams;
typedef sl_avetcp_if_config IfConfigRequest;
typedef sl_avetcp_link_status NetLinkStatus;

struct at_ip_addr {
    uint32_t type;
    union {
        uint8_t ip6[16];
        uint32_t ip4;
    } ip46;
};
struct at_ip4_opt {
    uint8_t ttl;
    uint8_t svctype;
    uint8_t df_flag;
};
struct at_ip6_opt {
    uint8_t traffic_class;
    uint32_t flow_label;
    uint8_t hop_limit;
};
struct at_ip_option {
    uint32_t type;
    union {
        struct at_ip6_opt ip6;
        struct at_ip4_opt ip4;
    } ip46;
};

#include <sonar/kit/avetcp/layout_check.h>

int sl_test_avetcp_c(void);

int sl_test_avetcp_c(void) {
    sl_avetcp_desc desc = {SL_SIZE(sl_avetcp_desc), .net = NULL};
    sl_avetcp_stats stats = {SL_SIZE(sl_avetcp_stats)};
    sl_avetcp_transport_params params;
    sl_avetcp_address address = {SL_AVETCP_FAMILY_IPV4, {{127, 0, 0, 1}}};
    if (desc.struct_size != sizeof desc)
        return 1;
    if (sl_avetcp_get_stats(&stats) != SL_OK)
        return 2;
    if (AT_GetInitParam(&params) <= 0 || params.tcp_buffer_size != 0x2000)
        return 3;
    if (NetStringLength("pso") != 3)
        return 4;
    if (address.ipv4 == 0 || address.address[3] != 1)
        return 5;
    /* Before avetcp_init, the stack is not running. */
    if (tcp_create() != -0x103 || udp_close(0x400) != -4 || dns_close(0) != -2)
        return 6;
    return 0;
}
