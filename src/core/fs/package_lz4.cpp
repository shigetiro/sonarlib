// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/package_lz4.hpp"

#include <sonar/base/config.h>
#include <sonar/base/vector.hpp>
#include <sonar/endian.h>

#include <algorithm>
#include <cstring>

namespace sonar::fs::package {
namespace {

#if !defined(SL_PLATFORM_CONSOLE)
constexpr uint32_t hash_bits = 14;
constexpr size_t hash_size = size_t{1} << hash_bits;
constexpr uint32_t max_chain_steps = 16;

uint32_t hash4(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return (v * 2654435761u) >> (32u - hash_bits);
}
#endif
constexpr uint32_t max_distance = 65535;
constexpr size_t min_match = 4;
constexpr size_t last_literals = 5;
constexpr size_t mf_limit = 12;

bool emit_length(size_t len, uint8_t*& op, uint8_t* oend) {
    while (len >= 255) {
        if (op >= oend)
            return false;
        *op++ = 255;
        len -= 255;
    }
    if (op >= oend)
        return false;
    *op++ = static_cast<uint8_t>(len);
    return true;
}

bool emit_sequence(const uint8_t* anchor, size_t lit_len, uint32_t offset, size_t match_len, uint8_t*& op,
                   uint8_t* oend) {
    if (op >= oend)
        return false;
    uint8_t* token = op++;
    const size_t lit_code = lit_len < 15 ? lit_len : 15;
    *token = static_cast<uint8_t>(lit_code << 4);
    if (lit_len >= 15 && !emit_length(lit_len - 15, op, oend))
        return false;
    if (static_cast<size_t>(oend - op) < lit_len)
        return false;
    if (lit_len > 0) {
        std::memcpy(op, anchor, lit_len);
        op += lit_len;
    }
    if (match_len == 0)
        return true;
    if (static_cast<size_t>(oend - op) < 2)
        return false;
    sl_store_le16(op, static_cast<uint16_t>(offset));
    op += 2;
    const size_t mlen = match_len - min_match;
    const size_t match_code = mlen < 15 ? mlen : 15;
    *token |= static_cast<uint8_t>(match_code);
    if (mlen >= 15 && !emit_length(mlen - 15, op, oend))
        return false;
    return true;
}

} // namespace

size_t lz4_compress_block(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_capacity) {
    if (!src || !dst || src_size == 0 || dst_capacity == 0)
        return 0;

    uint8_t* op = dst;
    uint8_t* const oend = dst + dst_capacity;
    if (src_size < mf_limit) {
        if (!emit_sequence(src, src_size, 0, 0, op, oend))
            return 0;
        return static_cast<size_t>(op - dst);
    }

    const size_t match_limit = src_size - last_literals;
    const size_t mf_end = src_size - mf_limit;
    size_t anchor = 0;
    size_t ip = 0;

#if defined(SL_PLATFORM_CONSOLE)
    // Low-RAM consoles use a single 16 KiB direct-mapped hash table (4096 entries) instead of 320 KiB of hash-chain
    // arrays. Emits 100% standard LZ4 blocks with 20x less peak RAM and ~10x faster compression on embedded CPUs.
    constexpr uint32_t console_hash_bits = 12;
    constexpr size_t console_hash_size = size_t{1} << console_hash_bits;
    constexpr uint32_t no_pos = UINT32_MAX;
    Vector<uint32_t> head;
    if (!head.resize(console_hash_size, no_pos))
        return 0;

    auto console_hash4 = [](const uint8_t* p) -> uint32_t {
        uint32_t v = 0;
        std::memcpy(&v, p, 4);
        return (v * 2654435761u) >> (32u - console_hash_bits);
    };

    while (ip <= mf_end) {
        const uint32_t h = console_hash4(src + ip);
        const uint32_t cand = head[h];
        head[h] = static_cast<uint32_t>(ip);
        if (cand == no_pos || ip - cand > max_distance || std::memcmp(src + cand, src + ip, min_match) != 0) {
            ++ip;
            continue;
        }
        size_t match_len = min_match;
        const size_t max_len = match_limit - ip;
        while (match_len + 4 <= max_len && std::memcmp(src + cand + match_len, src + ip + match_len, 4) == 0)
            match_len += 4;
        while (match_len < max_len && src[cand + match_len] == src[ip + match_len])
            ++match_len;
        const uint32_t offset = static_cast<uint32_t>(ip - cand);
        if (!emit_sequence(src + anchor, ip - anchor, offset, match_len, op, oend))
            return 0;
        ip += match_len;
        anchor = ip;
        if (ip >= 2 && ip <= mf_end)
            head[console_hash4(src + ip - 2)] = static_cast<uint32_t>(ip - 2);
    }
#else
    // Hash-chain match finder over a single block (at most 1 MiB, typically 64 KiB).
    constexpr uint32_t no_pos = UINT32_MAX;
    constexpr size_t chain_mask = 65535;
    Vector<uint32_t> head;
    Vector<uint32_t> prev;
    if (!head.resize(hash_size, no_pos) || !prev.resize(chain_mask + 1, no_pos))
        return 0;

    auto insert_pos = [&](size_t pos) {
        const uint32_t h = hash4(src + pos);
        prev[pos & chain_mask] = head[h];
        head[h] = static_cast<uint32_t>(pos);
    };

    auto find_best_match = [&](size_t pos, uint32_t& best_offset) -> size_t {
        const uint32_t h = hash4(src + pos);
        uint32_t cand = head[h];
        size_t best_len = min_match - 1;
        best_offset = 0;
        const size_t max_len = match_limit - pos;
        for (uint32_t step = 0; step < max_chain_steps && cand != no_pos; ++step) {
            if (cand >= pos || pos - cand > max_distance)
                break;
            if (best_len >= min_match && src[cand + best_len] != src[pos + best_len]) {
                const uint32_t next = prev[cand & chain_mask];
                if (next >= cand)
                    break;
                cand = next;
                continue;
            }
            if (std::memcmp(src + cand, src + pos, min_match) == 0) {
                size_t len = min_match;
                while (len + 8 <= max_len && std::memcmp(src + cand + len, src + pos + len, 8) == 0)
                    len += 8;
                while (len < max_len && src[cand + len] == src[pos + len])
                    ++len;
                if (len > best_len) {
                    best_len = len;
                    best_offset = static_cast<uint32_t>(pos - cand);
                    if (best_len >= 128 || best_len == max_len)
                        break;
                }
            }
            const uint32_t next = prev[cand & chain_mask];
            if (next >= cand)
                break;
            cand = next;
        }
        return best_len >= min_match ? best_len : 0;
    };

    while (ip <= mf_end) {
        uint32_t offset = 0;
        size_t match_len = find_best_match(ip, offset);
        insert_pos(ip);
        if (match_len == 0) {
            ++ip;
            continue;
        }
        // Lazy evaluation: check if starting one byte later yields a strictly longer match.
        if (ip + 1 <= mf_end && match_len < 128) {
            uint32_t next_offset = 0;
            const size_t next_len = find_best_match(ip + 1, next_offset);
            if (next_len > match_len + 1) {
                ++ip;
                insert_pos(ip);
                offset = next_offset;
                match_len = next_len;
            }
        }
        if (!emit_sequence(src + anchor, ip - anchor, offset, match_len, op, oend))
            return 0;
        const size_t next_ip = ip + match_len;
        const size_t insert_end = std::min(next_ip, mf_end + 1);
        for (size_t p = ip + 1; p < insert_end; ++p)
            insert_pos(p);
        ip = next_ip;
        anchor = ip;
    }
#endif

    if (!emit_sequence(src + anchor, src_size - anchor, 0, 0, op, oend))
        return 0;
    return static_cast<size_t>(op - dst);
}

size_t lz4_compress_block_two_parts(const uint8_t* p0, size_t l0, const uint8_t* p1, size_t l1, uint8_t* dst,
                                    size_t dst_capacity) {
    if (l0 == 0)
        return lz4_compress_block(p1, l1, dst, dst_capacity);
    if (l1 == 0)
        return lz4_compress_block(p0, l0, dst, dst_capacity);
    if (!p0 || !p1 || !dst || dst_capacity == 0)
        return 0;

    uint8_t* op = dst;
    uint8_t* const oend = dst + dst_capacity;

    auto emit_prefix_sequence = [&](size_t p1_lit_len, uint32_t offset, size_t match_len) -> bool {
        const size_t lit_len = l0 + p1_lit_len;
        if (op >= oend)
            return false;
        uint8_t* token = op++;
        const size_t lit_code = lit_len < 15 ? lit_len : 15;
        *token = static_cast<uint8_t>(lit_code << 4);
        if (lit_len >= 15 && !emit_length(lit_len - 15, op, oend))
            return false;
        if (static_cast<size_t>(oend - op) < lit_len)
            return false;
        std::memcpy(op, p0, l0);
        op += l0;
        if (p1_lit_len > 0) {
            std::memcpy(op, p1, p1_lit_len);
            op += p1_lit_len;
        }
        if (match_len == 0)
            return true;
        if (static_cast<size_t>(oend - op) < 2)
            return false;
        sl_store_le16(op, static_cast<uint16_t>(offset));
        op += 2;
        const size_t mlen = match_len - min_match;
        const size_t match_code = mlen < 15 ? mlen : 15;
        *token |= static_cast<uint8_t>(match_code);
        if (mlen >= 15 && !emit_length(mlen - 15, op, oend))
            return false;
        return true;
    };

    if (l1 < mf_limit) {
        if (!emit_prefix_sequence(l1, 0, 0))
            return 0;
        return static_cast<size_t>(op - dst);
    }

    constexpr uint32_t fast_hash_bits = 12;
    constexpr size_t fast_hash_size = size_t{1} << fast_hash_bits;
    constexpr uint32_t no_pos = UINT32_MAX;
    Vector<uint32_t> head;
    if (!head.resize(fast_hash_size, no_pos))
        return 0;

    auto fast_hash4 = [](const uint8_t* p) -> uint32_t {
        uint32_t v = 0;
        std::memcpy(&v, p, 4);
        return (v * 2654435761u) >> (32u - fast_hash_bits);
    };

    const size_t match_limit = l1 - last_literals;
    const size_t mf_end = l1 - mf_limit;
    size_t anchor = 0;
    size_t ip = 0;
    bool prefix_emitted = false;

    while (ip <= mf_end) {
        const uint32_t h = fast_hash4(p1 + ip);
        const uint32_t cand = head[h];
        head[h] = static_cast<uint32_t>(ip);
        if (cand == no_pos || ip - cand > max_distance || std::memcmp(p1 + cand, p1 + ip, min_match) != 0) {
            ++ip;
            continue;
        }
        size_t match_len = min_match;
        const size_t max_len = match_limit - ip;
        while (match_len + 4 <= max_len && std::memcmp(p1 + cand + match_len, p1 + ip + match_len, 4) == 0)
            match_len += 4;
        while (match_len < max_len && p1[cand + match_len] == p1[ip + match_len])
            ++match_len;
        const uint32_t offset = static_cast<uint32_t>(ip - cand);
        if (!prefix_emitted) {
            if (!emit_prefix_sequence(ip, offset, match_len))
                return 0;
            prefix_emitted = true;
        } else {
            if (!emit_sequence(p1 + anchor, ip - anchor, offset, match_len, op, oend))
                return 0;
        }
        ip += match_len;
        anchor = ip;
        if (ip >= 2 && ip <= mf_end)
            head[fast_hash4(p1 + ip - 2)] = static_cast<uint32_t>(ip - 2);
    }

    if (!prefix_emitted) {
        if (!emit_prefix_sequence(l1, 0, 0))
            return 0;
    } else {
        if (!emit_sequence(p1 + anchor, l1 - anchor, 0, 0, op, oend))
            return 0;
    }
    return static_cast<size_t>(op - dst);
}

bool lz4_decompress_block(const uint8_t* src, size_t src_size, uint8_t* dst, size_t expected_size) {
    if ((!src && src_size != 0) || (!dst && expected_size != 0))
        return false;
    if (expected_size == 0)
        return src_size == 0;
    const uint8_t* ip = src;
    const uint8_t* const iend = src + src_size;
    uint8_t* op = dst;
    uint8_t* const oend = dst + expected_size;

    while (ip < iend) {
        const uint8_t token = *ip++;
        size_t lit_len = token >> 4;
        if (lit_len == 15) {
            uint8_t s = 0;
            do {
                if (ip >= iend)
                    return false;
                s = *ip++;
                if (lit_len > SIZE_MAX - s)
                    return false;
                lit_len += s;
            } while (s == 255);
        }
        if (lit_len > static_cast<size_t>(iend - ip) || lit_len > static_cast<size_t>(oend - op))
            return false;
        if (lit_len > 0) {
            std::memcpy(op, ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }
        if (ip == iend)
            break;

        if (static_cast<size_t>(iend - ip) < 2)
            return false;
        const uint32_t offset = sl_load_le16(ip);
        ip += 2;
        if (offset == 0 || offset > static_cast<size_t>(op - dst))
            return false;

        size_t match_len = (token & 0x0Fu) + min_match;
        if ((token & 0x0Fu) == 15) {
            uint8_t s = 0;
            do {
                if (ip >= iend)
                    return false;
                s = *ip++;
                if (match_len > SIZE_MAX - s)
                    return false;
                match_len += s;
            } while (s == 255);
        }
        if (match_len > static_cast<size_t>(oend - op))
            return false;

        const uint8_t* match = op - offset;
        if (offset >= match_len) {
            std::memcpy(op, match, match_len);
            op += match_len;
        } else {
            for (size_t i = 0; i < match_len; ++i)
                op[i] = match[i];
            op += match_len;
        }
    }

    return ip == iend && op == oend;
}

size_t lz4_decompress_prefix(const uint8_t* src, size_t src_size, uint8_t* dst, size_t want_size) {
    if (!src || !dst || src_size == 0 || want_size == 0)
        return 0;
    const uint8_t* ip = src;
    const uint8_t* const iend = src + src_size;
    uint8_t* op = dst;
    uint8_t* const oend = dst + want_size;

    while (ip < iend && op < oend) {
        const uint8_t token = *ip++;
        size_t lit_len = token >> 4;
        if (lit_len == 15) {
            uint8_t s = 0;
            do {
                if (ip >= iend)
                    return static_cast<size_t>(op - dst);
                s = *ip++;
                if (lit_len > SIZE_MAX - s)
                    return static_cast<size_t>(op - dst);
                lit_len += s;
            } while (s == 255);
        }
        const size_t out_rem = static_cast<size_t>(oend - op);
        const size_t in_rem = static_cast<size_t>(iend - ip);
        if (lit_len >= out_rem) {
            const size_t take = std::min(out_rem, in_rem);
            if (take > 0) {
                std::memcpy(op, ip, take);
                op += take;
            }
            return static_cast<size_t>(op - dst);
        }
        if (lit_len > in_rem)
            return static_cast<size_t>(op - dst);
        if (lit_len > 0) {
            std::memcpy(op, ip, lit_len);
            ip += lit_len;
            op += lit_len;
        }
        if (ip == iend || op == oend)
            break;

        if (static_cast<size_t>(iend - ip) < 2)
            break;
        const uint32_t offset = sl_load_le16(ip);
        ip += 2;
        if (offset == 0 || offset > static_cast<size_t>(op - dst))
            break;

        size_t match_len = (token & 0x0Fu) + min_match;
        if ((token & 0x0Fu) == 15) {
            uint8_t s = 0;
            do {
                if (ip >= iend)
                    return static_cast<size_t>(op - dst);
                s = *ip++;
                if (match_len > SIZE_MAX - s)
                    return static_cast<size_t>(op - dst);
                match_len += s;
            } while (s == 255);
        }
        const size_t copy_len = std::min(match_len, static_cast<size_t>(oend - op));
        const uint8_t* match = op - offset;
        if (offset >= copy_len) {
            std::memcpy(op, match, copy_len);
            op += copy_len;
        } else {
            for (size_t i = 0; i < copy_len; ++i)
                op[i] = match[i];
            op += copy_len;
        }
    }

    return static_cast<size_t>(op - dst);
}

} // namespace sonar::fs::package
