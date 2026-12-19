// SPDX-License-Identifier: GPL-3.0-or-later
// DNS: the console's query table on net's lookups. The servers a game sets are kept for the console's checks; names go
// to the host's resolver, through sonar.net.hosts first.
#include "internal.hpp"
#include "names.h"

#include <cstring>

using namespace sonar;
using namespace sonar::avetcp;

namespace {

constexpr int16_t dns_closed = -0x41;    // a query not open, or closed while waited for
constexpr int16_t dns_no_buffer = -0x43; // the host has as many lookups as it keeps
constexpr int16_t dns_no_server = -0x44;
constexpr int16_t dns_failed = -0x45;  // the host's resolver could not be asked
constexpr int16_t dns_no_name = -0x47; // the name has no address of the family

DnsQuery* find(int16_t index) {
    if (index < 0 || static_cast<uint32_t>(index) >= dns_queries || !g_kit.queries[index].active)
        return nullptr;
    return &g_kit.queries[index];
}

// Lets a query go: its lookup freed, its status the console's for a closed one, and a caller waiting on it woken.
void close_query(DnsQuery& query) {
    const auto index = static_cast<size_t>(&query - g_kit.queries);
    g_dns_boxes[index].id.store(0, std::memory_order_release);
    if (query.lookup.id)
        sl_net_lookup_free(query.lookup);
    const uint32_t generation = query.generation + 1;
    query = DnsQuery{};
    query.generation = generation;
    query.status = dns_closed;
}

// Takes the lookup's answer when it has one.
void refresh(DnsQuery& query) {
    if (query.status != 1)
        return;
    query.count = 0;
    const sl_result result = sl_net_lookup_get(query.lookup, query.results, SL_NET_LOOKUP_MAX, &query.count);
    if (result == SL_ERROR_BUSY)
        return;
    if (result == SL_OK) {
        query.status = 0;
        if (query.count > SL_NET_LOOKUP_MAX)
            query.count = SL_NET_LOOKUP_MAX;
    } else {
        query.status = result == SL_ERROR_NOT_FOUND ? dns_no_name : dns_failed;
        query.count = 0;
        if (result != SL_ERROR_NOT_FOUND)
            count(g_kit.host_errors);
    }
    g_dns_boxes[&query - g_kit.queries].id.store(0, std::memory_order_release);
    sl_net_lookup_free(query.lookup);
    query.lookup = {};
}

} // namespace

namespace sonar::avetcp {

void dns_service(uint32_t index) { refresh(g_kit.queries[index]); }

void dns_end_all() {
    for (DnsQuery& query : g_kit.queries)
        if (query.active)
            close_query(query);
}

} // namespace sonar::avetcp

// Makes DNS ready: no queries, no servers, names of up to 0xFF bytes. 0; -1, nothing made ready, when the stack is not
// running.
extern "C" int16_t dns_init(void) {
    Lock lock;
    if (!lock)
        return -1;
    Kit& kit = g_kit;
    dns_end_all();
    for (DnsQuery& query : kit.queries)
        query.status = dns_closed;
    for (sl_avetcp_address& server : kit.servers)
        server = sl_avetcp_address{};
    kit.dns_name_max = dns_max_name;
    return 0;
}

// Closes every query, a caller waiting on one given -0x41. 0.
extern "C" int32_t dns_term(void) {
    Lock lock;
    if (lock) {
        dns_end_all();
        sl_os_cond_broadcast(g_kit.cond);
    }
    return 0;
}

// Keeps a server, which only the console's checks use: its index; -2 for NULL, another family, a server kept already,
// or no room.
extern "C" int16_t dns_set_server(sl_avetcp_address* server) {
    if (!server || (server->family != SL_AVETCP_FAMILY_IPV4 && server->family != SL_AVETCP_FAMILY_IPV6))
        return -2;
    Lock lock;
    const size_t size = server->family == SL_AVETCP_FAMILY_IPV6 ? 16 : 4;
    int16_t slot = -2;
    for (uint32_t i = 0; i < dns_servers; ++i) {
        const sl_avetcp_address& kept = g_kit.servers[i];
        if (kept.family == SL_AVETCP_FAMILY_ANY) {
            if (slot < 0)
                slot = static_cast<int16_t>(i);
        } else if (kept.family == server->family && std::memcmp(kept.address, server->address, size) == 0) {
            return -2;
        }
    }
    if (slot >= 0)
        g_kit.servers[slot] = *server;
    return slot;
}

// Lets every server go: how many there were.
extern "C" int32_t dns_clear_server(void) {
    Lock lock;
    int32_t cleared = 0;
    for (sl_avetcp_address& server : g_kit.servers) {
        if (server.family != SL_AVETCP_FAMILY_ANY) {
            server = sl_avetcp_address{};
            ++cleared;
        }
    }
    return cleared;
}

// Begins looking up the first `len` bytes of `name`, less a final '.', for addresses of `type`, 4 or 6, or of either
// with 0. The query's index; -2 for NULL, a length of 0 or more than dns_init's, or another type; -0x40 with every
// query open; -0x44 with no server set; -0x43 when the host has as many lookups as it keeps; -0x45 when it will not
// begin one. -2 also before dns_init, as on the console, and -0x45 when the stack is not running.
extern "C" int16_t dns_open_addr(char* name, int16_t len, int32_t type) {
    Kit& kit = g_kit;
    if (!name || len <= 0 || len > kit.dns_name_max)
        return -2;
    if (type != 0 && type != 4 && type != 6)
        return -2;
    if (name[len - 1] == '.')
        --len;
    Lock lock;
    if (!lock)
        return dns_failed;
    DnsQuery* query = nullptr;
    uint32_t index = 0;
    for (; index < dns_queries; ++index) {
        if (!kit.queries[index].active) {
            query = &kit.queries[index];
            break;
        }
    }
    if (!query)
        return -0x40;
    bool has_server = false;
    for (const sl_avetcp_address& server : kit.servers)
        has_server = has_server || server.family != SL_AVETCP_FAMILY_ANY;
    if (!has_server)
        return dns_no_server;
    char text[dns_max_name + 1];
    std::memcpy(text, name, static_cast<size_t>(len));
    text[len] = '\0';
    const sl_net_family family = type == 4 ? SL_NET_IPV4 : type == 6 ? SL_NET_IPV6 : SL_NET_ANY;
    sl_net_lookup lookup{};
    const sl_result result = sl_net_lookup_begin(text, family, on_lookup, &g_dns_boxes[index], &lookup);
    if (result != SL_OK) {
        if (result != SL_ERROR_BUSY)
            count(kit.host_errors);
        return result == SL_ERROR_BUSY ? dns_no_buffer : dns_failed;
    }
    const uint32_t generation = query->generation;
    *query = DnsQuery{};
    query->generation = generation;
    query->active = true;
    query->lookup = lookup;
    query->family = static_cast<uint32_t>(type);
    query->status = 1;
    g_dns_boxes[index].id.store(lookup.id, std::memory_order_release);
    // An answer already given has woken the stack's thread with the box still empty; it is taken here instead.
    refresh(*query);
    return static_cast<int16_t>(index);
}

// A query's answer: up to *len of its addresses of the query's family into buf, when not NULL, and how many to *len,
// and *len2 0, no canonical name, when len2 is not NULL. 0. With a mode of 0 it waits for the answer; with 0xFFFFFFFF,
// or that -1 widened, it returns -1 while the lookup runs. The answer's error, -0x47 for a name with no address and
// -0x45 for a host that could not be asked, or -0x41 for a query closed while waited for; -2 for a query not open,
// NULL len, a buf with *len of 0 or less, a buf2 with no *len2 or a negative one, a second caller waiting, or a mode
// that is a call back, which the kit does not make (counted).
extern "C" int16_t dns_get_addr(int16_t idx, void* buf, int16_t* len, void* buf2, int16_t* len2, uintptr_t mode) {
    Lock lock;
    DnsQuery* query = lock ? find(idx) : nullptr;
    if (!query || !len || (buf && *len <= 0) || (buf2 && (!len2 || *len2 < 0)))
        return -2;
    refresh(*query);
    if (mode == 0) {
        if (query->status == 1) {
            if (query->waiter)
                return -2;
            query->waiter = true;
            const uint32_t generation = query->generation;
            const int16_t waited = wait_until([&] { return query->status != 1; },
                                              [&] { return query->generation != generation || !query->active; });
            if (waited < 0)
                return dns_closed;
            query->waiter = false;
        }
    } else if (mode == 0xFFFFFFFFu || mode == UINTPTR_MAX) {
        if (query->status == 1)
            return -1;
    } else {
        count(g_kit.left_out_calls);
        return -2;
    }
    if (query->status < 0)
        return query->status;
    auto* out = static_cast<sl_avetcp_address*>(buf);
    int16_t found = 0;
    for (uint32_t i = 0; i < query->count; ++i) {
        const sl_avetcp_address address = to_console(query->results[i]);
        if (query->family != 0 && address.family != query->family)
            continue;
        ++found;
        if (out) {
            *out++ = address;
            if (found >= *len)
                break;
        }
    }
    *len = found;
    if (len2)
        *len2 = 0;
    return 0;
}

// Closes a query, a caller waiting on it given -0x41. 0; -2 for a query not open.
extern "C" int32_t dns_close(int16_t i) {
    Lock lock;
    DnsQuery* query = lock ? find(i) : nullptr;
    if (!query)
        return -2;
    close_query(*query);
    sl_os_cond_broadcast(g_kit.cond);
    return 0;
}
