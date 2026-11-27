// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The host layouts of the records AVE-TCP shares with the game, in AVE-TCP's field order with pointers and callbacks
   at the host's width: what the game passes to the kit's functions and what the kit gives back, in memory the game
   owns. A port checks its decompilation's declarations against them with sonar/kit/avetcp/layout_check.h, which
   compares each record's size and the offset and size of each field. AVE-TCP's own names for them, or pso-decomp's
   where the stack's are lost, are in each record's comment. The stack's own records, its TCBs, its packets and its
   tables, are the kit's and no one else's. */
#ifndef SONAR_KIT_AVETCP_LAYOUTS_H
#define SONAR_KIT_AVETCP_LAYOUTS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** An address family, as AVE-TCP's records give it. */
typedef enum sl_avetcp_family {
    SL_AVETCP_FAMILY_ANY = 0,  /**< no address: a socket's any address, or a lookup of either family */
    SL_AVETCP_FAMILY_IPV4 = 4, /**< IPv4 */
    SL_AVETCP_FAMILY_IPV6 = 6  /**< IPv6 */
} sl_avetcp_family;

/** NetworkAddress, and struct at_ip_addr (its type is family, its ip46.ip6 address and its ip46.ip4 ipv4): an
    address of either family, its bytes in network order, as the console's memory held them. */
typedef struct sl_avetcp_address {
    uint32_t family; /**< family, at_ip_addr's type: an sl_avetcp_family */
    union {
        uint8_t address[16]; /**< address: an IPv6 address, or an IPv4 address in its first four bytes */
        uint32_t ipv4;       /**< ipv4: an IPv4 address, its bytes in network order */
    };
} sl_avetcp_address;

/** struct at_ip4_opt: tcp_connect's IPv4 options. */
typedef struct sl_avetcp_ip4_option {
    uint8_t ttl;     /**< ttl: the time to live */
    uint8_t svctype; /**< svctype: the type of service */
    uint8_t df_flag; /**< df_flag: nonzero for "don't fragment" */
} sl_avetcp_ip4_option;

/** struct at_ip6_opt: tcp_connect's IPv6 options. */
typedef struct sl_avetcp_ip6_option {
    uint8_t traffic_class; /**< traffic_class */
    uint32_t flow_label;   /**< flow_label */
    uint8_t hop_limit;     /**< hop_limit */
} sl_avetcp_ip6_option;

/** struct at_ip_option: tcp_connect's options, of the family of the address it connects to, or of none. The kit checks
    the family and leaves the rest to the host. */
typedef struct sl_avetcp_ip_option {
    uint32_t family; /**< type: an sl_avetcp_family; 0 for no options */
    union {
        sl_avetcp_ip6_option ip6; /**< ip6 */
        sl_avetcp_ip4_option ip4; /**< ip4 */
    } ip46;                       /**< ip46 */
} sl_avetcp_ip_option;

/** NetIPv6SendOptions: udp_send's IPv6 options. */
typedef struct sl_avetcp_ipv6_send_options {
    uint8_t traffic_class_bits; /**< traffic_class_bits */
    uint8_t pad1[3];            /**< pad1 */
    uint32_t flow_label;        /**< flow_label */
    uint8_t hop_limit;          /**< hop_limit */
    uint8_t pad9[3];            /**< pad9 */
} sl_avetcp_ipv6_send_options;

/** UdpSendOptions: udp_send's options, of the destination's family, or of none. The kit checks the family and leaves
    the rest to the host. */
typedef struct sl_avetcp_udp_send_options {
    uint32_t family; /**< family: an sl_avetcp_family; 0 for no options */
    union {
        uint8_t ipv4[3];                  /**< ipv4: the time to live, the type of service and "don't fragment" */
        sl_avetcp_ipv6_send_options ipv6; /**< ipv6 */
    };
} sl_avetcp_udp_send_options;

/** send_buffs: one of the up to four pieces tcp_send and udp_send send, the last given first. */
typedef struct sl_avetcp_send_buffer {
    int16_t len;   /**< len: the piece's size in bytes */
    uint8_t* buff; /**< buff: the piece */
} sl_avetcp_send_buffer;

/** NetworkReceivePrefix: what a receive function is given of a datagram, at the start of the record it is given. */
typedef struct sl_avetcp_receive_prefix {
    int16_t socket; /**< socket: the socket's handle */
    int16_t len;    /**< len: the datagram's size; the receive function sets it to the bytes it takes */
    uint8_t* buf;   /**< buf: where the bytes go; the receive function sets it in the first phase */
} sl_avetcp_receive_prefix;

/** UdpDatagram: the record a UDP socket's receive function is given, a datagram and where it came from and went. */
typedef struct sl_avetcp_udp_datagram {
    sl_avetcp_receive_prefix receive; /**< receive: the socket, the size and the buffer */
    sl_avetcp_address src;            /**< src: the sender's address */
    sl_avetcp_address dst;            /**< dst: the address it was sent to, the socket's local address */
    uint16_t port;                    /**< port: the sender's port */
} sl_avetcp_udp_datagram;

/** NetTransportParams: the stack's counts and sizes, set with AT_SetInitParam before avetcp_init. */
typedef struct sl_avetcp_transport_params {
    int16_t with_ethernet;     /**< with_ethernet: nonzero to run the Ethernet interface */
    int16_t with_ppp;          /**< with_ppp: nonzero to run PPP */
    uint16_t udp_socket_count; /**< udp_socket_count: at most 0x200 */
    uint16_t tcp_socket_count; /**< tcp_socket_count: at most 0x400 */
    int32_t tcp_buffer_size;   /**< tcp_buffer_size: each TCB's send and receive buffer, 0x400 to 0xFFFF */
    int32_t thread_stack_size; /**< thread_stack_size: each of the stack's threads' stacks */
    int32_t ring_buffer_size;  /**< ring_buffer_size */
    uint32_t buffer_pool_size; /**< buffer_pool_size */
    uint32_t modem_ring_size;  /**< modem_ring_size */
} sl_avetcp_transport_params;

/** The IPv4 part of IfConfigRequest. */
typedef struct sl_avetcp_if_config_ipv4 {
    uint32_t addr;      /**< addr, in network order */
    uint32_t mask;      /**< mask, in network order */
    uint32_t broadcast; /**< broadcast, in network order */
} sl_avetcp_if_config_ipv4;

/** Ipv6EventCallback: an IPv6 interface's event function. */
typedef int16_t (*sl_avetcp_ipv6_event_fn)(int16_t iface, int32_t event, void* data);

/** The IPv6 part of IfConfigRequest. */
typedef struct sl_avetcp_if_config_ipv6 {
    uint8_t addr[16];                 /**< addr */
    int16_t prefix_len;               /**< prefix_len: 0 to 0x80 */
    int16_t flags;                    /**< flags */
    sl_avetcp_ipv6_event_fn callback; /**< callback */
} sl_avetcp_if_config_ipv6;

/** IfConfigRequest: if_config's request, an interface's addresses. */
typedef struct sl_avetcp_if_config {
    int32_t family; /**< family: 4 or 6 */
    union {
        sl_avetcp_if_config_ipv4 ipv4; /**< ipv4 */
        sl_avetcp_if_config_ipv6 ipv6; /**< ipv6 */
    };
    uint8_t pad1c[4]; /**< pad1C */
} sl_avetcp_if_config;

/** NetLinkStatus: PPP's link, as ppp_stat gives it. */
typedef struct sl_avetcp_link_status {
    int16_t link_up;              /**< link_up */
    int16_t ppp_up;               /**< ppp_up */
    int16_t state;                /**< state */
    int16_t error;                /**< error */
    uint32_t result_code;         /**< result_code */
    int16_t session_active;       /**< session_active */
    uint8_t pad_e[2];             /**< padE */
    uint32_t addr_local;          /**< addr_local */
    uint32_t addr_peer;           /**< addr_peer */
    uint32_t dns_local_primary;   /**< dns_local_primary */
    uint32_t dns_local_secondary; /**< dns_local_secondary */
    uint32_t dns_peer_primary;    /**< dns_peer_primary */
    uint32_t dns_peer_secondary;  /**< dns_peer_secondary */
    uint8_t addr[4][4];           /**< addr */
} sl_avetcp_link_status;

/** TcpCompletion: a TCP call's completion function, given the call's status, a size or a code, and the handle. */
typedef void (*sl_avetcp_tcp_completion)(int16_t status, int16_t handle);
/** NetworkReceiveCallback, NetUdpReceiveCallback: a UDP socket's receive function, given mode 0 with the datagram's
    size, to set the buffer and the size it takes, or return nonzero to decline it, and then mode 1 with the bytes in
    the buffer. The record is an sl_avetcp_udp_datagram. */
typedef int16_t (*sl_avetcp_receive_fn)(int16_t mode, sl_avetcp_receive_prefix* record);
/** NetSocketEventCallback: a UDP socket's event function, given the handle and the event: 0x80 for an address that
    cannot be reached, 0xFF when the socket closes. */
typedef void (*sl_avetcp_event_fn)(int16_t handle, int16_t event);

SL_EXTERN_C_END

#endif
