// SPDX-License-Identifier: GPL-3.0-or-later
// Numeric addresses as text, both ways, written here rather than by the host's inet_pton and inet_ntop, which
// Winsock gives only once started: dotted IPv4, and IPv6 as RFC 4291 reads it and RFC 5952 writes it.
#include <sonar/net.h>

#include <cstdio>
#include <cstring>

namespace {

int hex_digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

// Four decimal octets, no leading zeros, filling bytes[0..3]; the whole text.
bool parse_ipv4(const char* text, size_t length, uint8_t* bytes) {
    size_t at = 0;
    for (int octet = 0; octet < 4; ++octet) {
        if (octet > 0) {
            if (at >= length || text[at] != '.')
                return false;
            ++at;
        }
        const size_t begin = at;
        unsigned value = 0;
        while (at < length && text[at] >= '0' && text[at] <= '9' && at - begin < 3)
            value = value * 10 + static_cast<unsigned>(text[at++] - '0');
        const size_t digits = at - begin;
        if (digits == 0 || value > 255 || (digits > 1 && text[begin] == '0'))
            return false;
        bytes[octet] = static_cast<uint8_t>(value);
    }
    return at == length;
}

// Eight groups of one to four hex digits, one "::" for a run of zero groups, the last two groups optionally a
// dotted IPv4 address.
bool parse_ipv6(const char* text, size_t length, uint8_t* bytes) {
    uint16_t groups[8] = {};
    int count = 0;
    int gap = -1; // where "::" stands, as a group index
    size_t at = 0;
    if (length >= 2 && text[0] == ':' && text[1] == ':') {
        gap = 0;
        at = 2;
        if (at == length) {
            std::memset(bytes, 0, 16);
            return true;
        }
    } else if (length >= 1 && text[0] == ':') {
        return false;
    }
    for (;;) {
        // A dotted tail: the last group of the text, holding a '.', at most two groups' room left.
        const char* rest = text + at;
        const size_t rest_length = length - at;
        if (!std::memchr(rest, ':', rest_length) && std::memchr(rest, '.', rest_length)) {
            if (count > 6)
                return false;
            uint8_t v4[4];
            if (!parse_ipv4(rest, rest_length, v4))
                return false;
            groups[count++] = static_cast<uint16_t>(v4[0] << 8 | v4[1]);
            groups[count++] = static_cast<uint16_t>(v4[2] << 8 | v4[3]);
            break;
        }
        unsigned value = 0;
        size_t digits = 0;
        while (at < length && digits < 4 && hex_digit(text[at]) >= 0) {
            value = value << 4 | static_cast<unsigned>(hex_digit(text[at++]));
            ++digits;
        }
        if (digits == 0 || count == 8)
            return false;
        groups[count++] = static_cast<uint16_t>(value);
        if (at == length)
            break;
        if (text[at] != ':')
            return false;
        ++at;
        if (at < length && text[at] == ':') {
            if (gap >= 0)
                return false;
            gap = count;
            ++at;
            if (at == length)
                break;
        } else if (at == length) {
            return false; // a trailing single ':'
        }
    }
    if (gap < 0 ? count != 8 : count > 7)
        return false;
    uint16_t full[8] = {};
    if (gap < 0) {
        std::memcpy(full, groups, sizeof full);
    } else {
        const int tail = count - gap;
        for (int i = 0; i < gap; ++i)
            full[i] = groups[i];
        for (int i = 0; i < tail; ++i)
            full[8 - tail + i] = groups[gap + i];
    }
    for (int i = 0; i < 8; ++i) {
        bytes[i * 2] = static_cast<uint8_t>(full[i] >> 8);
        bytes[i * 2 + 1] = static_cast<uint8_t>(full[i]);
    }
    return true;
}

// RFC 5952: lowercase, no leading zeros, the longest run of two or more zero groups (the first of equal runs) as
// "::", and an IPv4-mapped address's last 32 bits dotted.
size_t format_ipv6(const uint8_t* bytes, char* out) {
    uint16_t groups[8];
    for (int i = 0; i < 8; ++i)
        groups[i] = static_cast<uint16_t>(bytes[i * 2] << 8 | bytes[i * 2 + 1]);
    const bool mapped =
        groups[0] == 0 && groups[1] == 0 && groups[2] == 0 && groups[3] == 0 && groups[4] == 0 && groups[5] == 0xffff;
    const int hex_groups = mapped ? 6 : 8;
    int best = -1, best_length = 0;
    for (int i = 0; i < hex_groups;) {
        if (groups[i] != 0) {
            ++i;
            continue;
        }
        int j = i;
        while (j < hex_groups && groups[j] == 0)
            ++j;
        if (j - i > best_length && j - i >= 2) {
            best = i;
            best_length = j - i;
        }
        i = j;
    }
    size_t n = 0;
    for (int i = 0; i < hex_groups; ++i) {
        if (i == best) {
            out[n++] = ':';
            out[n++] = ':';
            i += best_length - 1;
            continue;
        }
        if (i > 0 && i != best + best_length)
            out[n++] = ':';
        n += static_cast<size_t>(std::snprintf(out + n, 6, "%x", groups[i]));
    }
    if (mapped) {
        if (n == 0 || out[n - 1] != ':')
            out[n++] = ':';
        n += static_cast<size_t>(std::snprintf(out + n, 16, "%u.%u.%u.%u", bytes[12], bytes[13], bytes[14], bytes[15]));
    }
    out[n] = '\0';
    return n;
}

} // namespace

extern "C" {

sl_result sl_net_addr_parse(const char* text, uint16_t port, sl_net_addr* out) {
    if (!text || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t length = std::strlen(text);
    sl_net_addr addr{};
    addr.port = port;
    if (parse_ipv4(text, length, addr.bytes))
        addr.family = SL_NET_IPV4;
    else if (std::memchr(text, ':', length) && parse_ipv6(text, length, addr.bytes))
        addr.family = SL_NET_IPV6;
    else
        return SL_ERROR_INVALID_ARGUMENT;
    *out = addr;
    return SL_OK;
}

sl_result sl_net_addr_format(const sl_net_addr* addr, char* buffer, size_t capacity, size_t* length) {
    if (!addr || (!buffer && capacity))
        return SL_ERROR_INVALID_ARGUMENT;
    char text[SL_NET_ADDR_TEXT_MAX];
    size_t n;
    if (addr->family == SL_NET_IPV4)
        n = static_cast<size_t>(std::snprintf(text, sizeof text, "%u.%u.%u.%u", addr->bytes[0], addr->bytes[1],
                                              addr->bytes[2], addr->bytes[3]));
    else if (addr->family == SL_NET_IPV6)
        n = format_ipv6(addr->bytes, text);
    else
        return SL_ERROR_INVALID_ARGUMENT;
    if (length)
        *length = n;
    if (n + 1 > capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(buffer, text, n + 1);
    return SL_OK;
}

} // extern "C"
