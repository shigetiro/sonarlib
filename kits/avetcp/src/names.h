// SPDX-License-Identifier: GPL-3.0-or-later
/* The 55 functions the kit defines under AVE-TCP's names, declared with the kit's records in place of the game's and
   the game's return and parameter types otherwise, for the kit's own sources and its tests. Internal: not installed;
   a port's decompilation declares them. Each definition's comment gives what the kit does. */
#ifndef SONAR_KIT_AVETCP_NAMES_H
#define SONAR_KIT_AVETCP_NAMES_H

#include <sonar/kit/avetcp/layouts.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/* Set-up. */
int16_t avetcp_init(void);
int32_t avetcp_term(void);
int32_t NetSetDefaultThreadPriority(int32_t priority);
int32_t AT_GetInitParam(sl_avetcp_transport_params* out);
int32_t AT_SetInitParam(sl_avetcp_transport_params* params);
int32_t AT_SetWorkArea(uint8_t* data, int32_t size);
int32_t AT_SetEtherNegoMode(int32_t mode);
void arp_start(void);
int32_t arp_term(void);
int16_t dix_init(void);
void dix_term(void);
int16_t init_loopback(void);
int32_t loopback_shutdown(void);
int16_t query_link_status(void);
int16_t if_config(int16_t iface, void* request);
int16_t if_down(int16_t idx, int32_t op);
int32_t route4_add(intptr_t dst, intptr_t mask, intptr_t gateway);
int32_t route4_del(intptr_t dst, intptr_t mask, intptr_t gateway);
uint32_t exi_read_status_byte(void);
uint32_t NetStringLength(const char* text);

/* DHCP. */
int16_t DHCP_init(int16_t iface);
int16_t DHCP_hostname(char* hostname);
int16_t dhcp_discover_and_request(int16_t iface, int32_t reserved, int32_t lease_time, void* ignored, int32_t* address,
                                  int32_t* netmask, int32_t* broadcast, int32_t retries);
int16_t DHCP_get_gateway(void* ignored, int32_t* router);
int16_t DHCP_get_dns(void* ignored, char* domain, int32_t* dns1, int32_t* dns2);
int16_t dhcp_get_lease_times(int32_t* lease, int32_t* renew, int32_t* rebind);
int32_t DHCP_release(int32_t session, int32_t ip, int32_t retries);
void dhcp_stop(void);
int32_t get_task_count(void);

/* PPP, left out. */
int16_t ppp_init(void);
int32_t ppp_term(void);
int32_t ppp_start(void* config);
int32_t ppp_stop(void* param);
int16_t ppp_stat(sl_avetcp_link_status* status);
int32_t ppp_get_opt(int32_t cmd, int32_t arg);
uint8_t* ppp_set_modem_property(void* source);

/* TCP. */
int16_t tcp_create(void);
int32_t tcp_bind(int32_t nh, void* addr, uint16_t port);
int16_t tcp_connect(int16_t nh, sl_avetcp_address* addr, uint16_t port, sl_avetcp_ip_option* option);
int16_t tcp_send(int32_t nh, sl_avetcp_tcp_completion notify, char bufnum, sl_avetcp_send_buffer* sb);
int16_t tcp_receive(int32_t handle, sl_avetcp_tcp_completion callback, int32_t length, void* buffer);
int32_t tcp_stat(int32_t nh, int16_t* stat, int16_t* backlog, uint32_t* sendwin, uint32_t* recvwin);
int16_t tcp_get_opt(int16_t nh, int16_t type, uint32_t* opt);
int32_t tcp_abort(int32_t nh);
int32_t tcp_delete(int32_t nh);

/* UDP. */
int16_t udp_open(void* src, int32_t sport, void* dst, int32_t dport, sl_avetcp_event_fn event_callback,
                 sl_avetcp_receive_fn callback);
int16_t udp_send(int32_t handle, sl_avetcp_address* src, sl_avetcp_address* dst, uint16_t port,
                 sl_avetcp_udp_send_options* options, int8_t count, sl_avetcp_send_buffer* buffers);
int32_t udp_close(int32_t nh);

/* DNS. */
int16_t dns_init(void);
int32_t dns_term(void);
int16_t dns_set_server(sl_avetcp_address* server);
int32_t dns_clear_server(void);
int16_t dns_open_addr(char* name, int16_t len, int32_t type);
int16_t dns_get_addr(int16_t idx, void* buf, int16_t* len, void* buf2, int16_t* len2, uintptr_t mode);
int32_t dns_close(int16_t i);

SL_EXTERN_C_END

#endif
