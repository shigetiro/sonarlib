// SPDX-License-Identifier: GPL-3.0-or-later
// The network module (include/sonar/net.h), for sl_shutdown.
#pragma once

namespace sonar::net {

// sl_net_shutdown, which sl_shutdown calls before it stops the CPU model, whose interrupts a kit raises from net's
// call backs.
void net_shutdown();

} // namespace sonar::net
