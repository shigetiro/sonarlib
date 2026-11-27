// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the network header is valid C, and a C caller can parse and write an address, open UDP sockets on
 * the loopback and send a datagram between them, and read a socket's status. */
#include <sonar/net.h>

#include <string.h>

int sl_test_net_c(void);

int sl_test_net_c(void) {
    sl_net_addr addr;
    char text[SL_NET_ADDR_TEXT_MAX];
    size_t length = 0;
    if (sl_net_addr_parse("2001:db8:0:0:0:0:0:1", 7, &addr) != SL_OK || addr.family != SL_NET_IPV6 || addr.port != 7 ||
        sl_net_addr_format(&addr, text, sizeof text, &length) != SL_OK || strcmp(text, "2001:db8::1") != 0 ||
        length != 11)
        return 1;

    sl_init_desc init = {SL_SIZE(sl_init_desc), .app_name = "net-c", .log_level = SL_LOG_ERROR,
                         .flags = SL_INIT_NO_LOG_FILE};
    if (sl_init(&init) != SL_OK)
        return 2;
    sl_net_desc desc = {SL_SIZE(sl_net_desc), .max_sockets = 4, .max_lookups = 1};
    if (sl_net_init(&desc) != SL_OK) {
        sl_shutdown();
        return 3;
    }
    sl_net_udp_desc udp = {SL_SIZE(sl_net_udp_desc), .flags = 0};
    sl_net_socket a = {0}, b = {0};
    if (sl_net_addr_parse("127.0.0.1", 0, &udp.local) != SL_OK || sl_net_udp_open(&udp, &a) != SL_OK ||
        sl_net_udp_open(&udp, &b) != SL_OK) {
        sl_shutdown();
        return 4;
    }
    sl_net_status status = {SL_SIZE(sl_net_status)};
    if (sl_net_get_status(b, &status) != SL_OK || status.state != SL_NET_STATE_OPEN || status.local.port == 0 ||
        sl_net_send_to(a, &status.local, "c", 1) != SL_OK) {
        sl_shutdown();
        return 5;
    }
    char byte = 0;
    size_t received = 0;
    for (long tries = 0; tries < 1000000 && received == 0; ++tries) /* the loopback is quick; this bounds a slow host */
        if (sl_net_receive_from(b, &byte, 1, &received, NULL) != SL_OK)
            break;
    sl_net_close(a, 0);
    sl_net_close(b, SL_NET_CLOSE_ABORT);
    sl_shutdown();
    return received == 1 && byte == 'c' && !sl_net_is_initialized() ? 0 : 6;
}
