// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Included by one C or C++ unit of a port after its AVE-TCP headers: asserts at compile time that the game's
   declarations of the records it shares with AVE-TCP have the kit's sizes and field offsets
   (sonar/kit/avetcp/layouts.h), named by AVE-TCP's field names. A port whose game lays out a record otherwise fails to
   build that unit. The checks are in seven groups, by the part of the stack a record belongs to; a port defines
   `SL_AVETCP_CHECK_NO_<GROUP>` for a group its headers lack:

   - UDP: NetworkAddress, UdpSendOptions, send_buffs and UdpDatagram;
   - RECEIVE: NetworkReceivePrefix;
   - IPV6: NetIPv6SendOptions;
   - TCP: struct at_ip_addr, struct at_ip4_opt, struct at_ip6_opt and struct at_ip_option;
   - TRANSPORT: NetTransportParams;
   - INTERFACE: IfConfigRequest;
   - PPP: NetLinkStatus.

   The callbacks' types, TcpCompletion, NetworkReceiveCallback, NetSocketEventCallback and Ipv6EventCallback, are not
   checked: their parameters are in each type's comment in layouts.h. */
#ifndef SONAR_KIT_AVETCP_LAYOUT_CHECK_H
#define SONAR_KIT_AVETCP_LAYOUT_CHECK_H

#include <sonar/kit/avetcp/layouts.h>

#include <stddef.h>

#ifdef __cplusplus
/** Asserts at compile time; C11's _Static_assert, or C++'s static_assert. */
#define SL_AVETCP_STATIC_ASSERT(condition, message) static_assert(condition, message)
#else
/** Asserts at compile time; C11's _Static_assert, or C++'s static_assert. */
#define SL_AVETCP_STATIC_ASSERT(condition, message) _Static_assert(condition, message)
#endif

/** Asserts at compile time that the game's record `game` has the size of the kit's `kit`, failing with a message
    that names `game`. */
#define SL_AVETCP_SAME_SIZE(game, kit) SL_AVETCP_STATIC_ASSERT(sizeof(game) == sizeof(kit), #game "'s size")
/** Asserts at compile time that `game_field` of the game's `game` has the offset and size of `kit_field` of the
    kit's `kit`, failing with a message that names the game's field. A field may be a nested designator. */
#define SL_AVETCP_SAME_FIELD(game, kit, game_field, kit_field)                                                         \
    SL_AVETCP_STATIC_ASSERT(offsetof(game, game_field) == offsetof(kit, kit_field) &&                                  \
                                sizeof(((game*)0)->game_field) == sizeof(((kit*)0)->kit_field),                        \
                            #game "." #game_field " is not where the kit has it")

/* ---- The UDP records --------------------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_UDP
/** @name NetworkAddress */
/** @{ */
/** Checks the game's NetworkAddress against sl_avetcp_address: its size and every field. */
SL_AVETCP_SAME_SIZE(NetworkAddress, sl_avetcp_address);
SL_AVETCP_SAME_FIELD(NetworkAddress, sl_avetcp_address, family, family);
SL_AVETCP_SAME_FIELD(NetworkAddress, sl_avetcp_address, address, address);
SL_AVETCP_SAME_FIELD(NetworkAddress, sl_avetcp_address, ipv4, ipv4);
/** @} */

/** @name UdpSendOptions */
/** @{ */
/** Checks the game's UdpSendOptions against sl_avetcp_udp_send_options: its size and every field. */
SL_AVETCP_SAME_SIZE(UdpSendOptions, sl_avetcp_udp_send_options);
SL_AVETCP_SAME_FIELD(UdpSendOptions, sl_avetcp_udp_send_options, family, family);
SL_AVETCP_SAME_FIELD(UdpSendOptions, sl_avetcp_udp_send_options, ipv4, ipv4);
SL_AVETCP_SAME_FIELD(UdpSendOptions, sl_avetcp_udp_send_options, ipv6, ipv6);
/** @} */

/** @name send_buffs */
/** @{ */
/** Checks the game's send_buffs against sl_avetcp_send_buffer: its size and both fields. */
SL_AVETCP_SAME_SIZE(send_buffs, sl_avetcp_send_buffer);
SL_AVETCP_SAME_FIELD(send_buffs, sl_avetcp_send_buffer, len, len);
SL_AVETCP_SAME_FIELD(send_buffs, sl_avetcp_send_buffer, buff, buff);
/** @} */

/** @name UdpDatagram */
/** @{ */
/** Checks the game's UdpDatagram against sl_avetcp_udp_datagram: its size and every field. */
SL_AVETCP_SAME_SIZE(UdpDatagram, sl_avetcp_udp_datagram);
SL_AVETCP_SAME_FIELD(UdpDatagram, sl_avetcp_udp_datagram, receive, receive);
SL_AVETCP_SAME_FIELD(UdpDatagram, sl_avetcp_udp_datagram, src, src);
SL_AVETCP_SAME_FIELD(UdpDatagram, sl_avetcp_udp_datagram, dst, dst);
SL_AVETCP_SAME_FIELD(UdpDatagram, sl_avetcp_udp_datagram, port, port);
/** @} */
#endif

/* ---- The receive function's record ------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_RECEIVE
/** @name NetworkReceivePrefix */
/** @{ */
/** Checks the game's NetworkReceivePrefix against sl_avetcp_receive_prefix: its size and every field. */
SL_AVETCP_SAME_SIZE(NetworkReceivePrefix, sl_avetcp_receive_prefix);
SL_AVETCP_SAME_FIELD(NetworkReceivePrefix, sl_avetcp_receive_prefix, socket, socket);
SL_AVETCP_SAME_FIELD(NetworkReceivePrefix, sl_avetcp_receive_prefix, len, len);
SL_AVETCP_SAME_FIELD(NetworkReceivePrefix, sl_avetcp_receive_prefix, buf, buf);
/** @} */
#endif

/* ---- The IPv6 send options --------------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_IPV6
/** @name NetIPv6SendOptions */
/** @{ */
/** Checks the game's NetIPv6SendOptions against sl_avetcp_ipv6_send_options: its size and every field but the padding.
 */
SL_AVETCP_SAME_SIZE(NetIPv6SendOptions, sl_avetcp_ipv6_send_options);
SL_AVETCP_SAME_FIELD(NetIPv6SendOptions, sl_avetcp_ipv6_send_options, traffic_class_bits, traffic_class_bits);
SL_AVETCP_SAME_FIELD(NetIPv6SendOptions, sl_avetcp_ipv6_send_options, flow_label, flow_label);
SL_AVETCP_SAME_FIELD(NetIPv6SendOptions, sl_avetcp_ipv6_send_options, hop_limit, hop_limit);
/** @} */
#endif

/* ---- The TCP records --------------------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_TCP
/** @name struct at_ip_addr */
/** @{ */
/** Checks the game's struct at_ip_addr against sl_avetcp_address: its size and every field. */
SL_AVETCP_SAME_SIZE(struct at_ip_addr, sl_avetcp_address);
SL_AVETCP_SAME_FIELD(struct at_ip_addr, sl_avetcp_address, type, family);
SL_AVETCP_SAME_FIELD(struct at_ip_addr, sl_avetcp_address, ip46.ip6, address);
SL_AVETCP_SAME_FIELD(struct at_ip_addr, sl_avetcp_address, ip46.ip4, ipv4);
/** @} */

/** @name struct at_ip4_opt */
/** @{ */
/** Checks the game's struct at_ip4_opt against sl_avetcp_ip4_option: its size and every field. */
SL_AVETCP_SAME_SIZE(struct at_ip4_opt, sl_avetcp_ip4_option);
SL_AVETCP_SAME_FIELD(struct at_ip4_opt, sl_avetcp_ip4_option, ttl, ttl);
SL_AVETCP_SAME_FIELD(struct at_ip4_opt, sl_avetcp_ip4_option, svctype, svctype);
SL_AVETCP_SAME_FIELD(struct at_ip4_opt, sl_avetcp_ip4_option, df_flag, df_flag);
/** @} */

/** @name struct at_ip6_opt */
/** @{ */
/** Checks the game's struct at_ip6_opt against sl_avetcp_ip6_option: its size and every field. */
SL_AVETCP_SAME_SIZE(struct at_ip6_opt, sl_avetcp_ip6_option);
SL_AVETCP_SAME_FIELD(struct at_ip6_opt, sl_avetcp_ip6_option, traffic_class, traffic_class);
SL_AVETCP_SAME_FIELD(struct at_ip6_opt, sl_avetcp_ip6_option, flow_label, flow_label);
SL_AVETCP_SAME_FIELD(struct at_ip6_opt, sl_avetcp_ip6_option, hop_limit, hop_limit);
/** @} */

/** @name struct at_ip_option */
/** @{ */
/** Checks the game's struct at_ip_option against sl_avetcp_ip_option: its size and every field. */
SL_AVETCP_SAME_SIZE(struct at_ip_option, sl_avetcp_ip_option);
SL_AVETCP_SAME_FIELD(struct at_ip_option, sl_avetcp_ip_option, type, family);
SL_AVETCP_SAME_FIELD(struct at_ip_option, sl_avetcp_ip_option, ip46.ip6, ip46.ip6);
SL_AVETCP_SAME_FIELD(struct at_ip_option, sl_avetcp_ip_option, ip46.ip4, ip46.ip4);
/** @} */
#endif

/* ---- The transport's parameters ---------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_TRANSPORT
/** @name NetTransportParams */
/** @{ */
/** Checks the game's NetTransportParams against sl_avetcp_transport_params: its size and every field. */
SL_AVETCP_SAME_SIZE(NetTransportParams, sl_avetcp_transport_params);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, with_ethernet, with_ethernet);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, with_ppp, with_ppp);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, udp_socket_count, udp_socket_count);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, tcp_socket_count, tcp_socket_count);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, tcp_buffer_size, tcp_buffer_size);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, thread_stack_size, thread_stack_size);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, ring_buffer_size, ring_buffer_size);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, buffer_pool_size, buffer_pool_size);
SL_AVETCP_SAME_FIELD(NetTransportParams, sl_avetcp_transport_params, modem_ring_size, modem_ring_size);
/** @} */
#endif

/* ---- The interface's request ------------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_INTERFACE
/** @name IfConfigRequest */
/** @{ */
/** Checks the game's IfConfigRequest against sl_avetcp_if_config: its size and every field but the padding. */
SL_AVETCP_SAME_SIZE(IfConfigRequest, sl_avetcp_if_config);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, family, family);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv4.addr, ipv4.addr);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv4.mask, ipv4.mask);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv4.broadcast, ipv4.broadcast);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv6.addr, ipv6.addr);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv6.prefix_len, ipv6.prefix_len);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv6.flags, ipv6.flags);
SL_AVETCP_SAME_FIELD(IfConfigRequest, sl_avetcp_if_config, ipv6.callback, ipv6.callback);
/** @} */
#endif

/* ---- PPP's link status ------------------------------------------------------------------------------------------- */

#ifndef SL_AVETCP_CHECK_NO_PPP
/** @name NetLinkStatus */
/** @{ */
/** Checks the game's NetLinkStatus against sl_avetcp_link_status: its size and every field but the padding. */
SL_AVETCP_SAME_SIZE(NetLinkStatus, sl_avetcp_link_status);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, link_up, link_up);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, ppp_up, ppp_up);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, state, state);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, error, error);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, result_code, result_code);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, session_active, session_active);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, addr_local, addr_local);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, addr_peer, addr_peer);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, dns_local_primary, dns_local_primary);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, dns_local_secondary, dns_local_secondary);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, dns_peer_primary, dns_peer_primary);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, dns_peer_secondary, dns_peer_secondary);
SL_AVETCP_SAME_FIELD(NetLinkStatus, sl_avetcp_link_status, addr, addr);
/** @} */
#endif

#endif
