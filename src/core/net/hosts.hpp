// SPDX-License-Identifier: GPL-3.0-or-later
// sonar.net.hosts's text: blank-separated "name=address" pairs that answer lookups of the name ahead of the host's
// resolver. Any thread.
#pragma once

#include <sonar/net.h>

#include <cstddef>
#include <cstdint>

namespace sonar::net {

// Whether `text` lists `name`, compared without case. When it does, its addresses of `family` (either with
// SL_NET_ANY) go to `out` in the order written, up to `capacity`, ports 0, and their count to `count`; a pair that
// does not parse is skipped.
bool hosts_find(const char* text, const char* name, sl_net_family family, sl_net_addr* out, uint32_t capacity,
                uint32_t& count);

// Calls bad(user, pair, length) for each pair of `text` that does not parse.
void hosts_check(const char* text, void (*bad)(void* user, const char* pair, size_t length), void* user);

} // namespace sonar::net
