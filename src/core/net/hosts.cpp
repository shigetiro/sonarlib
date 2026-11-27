// SPDX-License-Identifier: GPL-3.0-or-later
#include "net/hosts.hpp"

#include <cstring>

namespace sonar::net {
namespace {

constexpr size_t max_name = 253;

bool blank(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// One pair, `length` bytes at `pair`: its name's length and its address, or false.
bool parse_pair(const char* pair, size_t length, size_t& name_length, sl_net_addr& addr) {
    const char* equals = static_cast<const char*>(std::memchr(pair, '=', length));
    if (!equals)
        return false;
    name_length = static_cast<size_t>(equals - pair);
    const size_t address_length = length - name_length - 1;
    if (name_length == 0 || name_length > max_name || address_length == 0 || address_length >= SL_NET_ADDR_TEXT_MAX)
        return false;
    char address[SL_NET_ADDR_TEXT_MAX];
    std::memcpy(address, equals + 1, address_length);
    address[address_length] = '\0';
    return sl_net_addr_parse(address, 0, &addr) == SL_OK;
}

// Calls fn(pair, length) for each blank-separated pair of `text`.
template <class Fn>
void each_pair(const char* text, Fn&& fn) {
    if (!text)
        return;
    const char* at = text;
    for (;;) {
        while (*at && blank(*at))
            ++at;
        if (!*at)
            return;
        const char* begin = at;
        while (*at && !blank(*at))
            ++at;
        fn(begin, static_cast<size_t>(at - begin));
    }
}

} // namespace

bool hosts_find(const char* text, const char* name, sl_net_family family, sl_net_addr* out, uint32_t capacity,
                uint32_t& count) {
    count = 0;
    const size_t length = std::strlen(name);
    bool listed = false;
    each_pair(text, [&](const char* pair, size_t pair_length) {
        size_t name_length;
        sl_net_addr addr;
        if (!parse_pair(pair, pair_length, name_length, addr) || name_length != length)
            return;
        for (size_t i = 0; i < length; ++i)
            if (lower(pair[i]) != lower(name[i]))
                return;
        listed = true;
        if ((family == SL_NET_ANY || addr.family == family) && count < capacity)
            out[count++] = addr;
    });
    return listed;
}

void hosts_check(const char* text, void (*bad)(void* user, const char* pair, size_t length), void* user) {
    each_pair(text, [&](const char* pair, size_t pair_length) {
        size_t name_length;
        sl_net_addr addr;
        if (!parse_pair(pair, pair_length, name_length, addr))
            bad(user, pair, pair_length);
    });
}

} // namespace sonar::net
