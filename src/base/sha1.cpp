// SPDX-License-Identifier: GPL-3.0-or-later
// SHA-1 as FIPS 180-4 section 6.1 specifies it.
#include <sonar/base/sha1.h>
#include <sonar/base/config.h>

#include <bit>
#include <cstring>

namespace {

void compress(uint32_t h[5], const unsigned char* block) {
    uint32_t w[80];
    for (int t = 0; t < 16; ++t)
        w[t] = uint32_t{block[4 * t]} << 24 | uint32_t{block[4 * t + 1]} << 16 | uint32_t{block[4 * t + 2]} << 8 |
               uint32_t{block[4 * t + 3]};
    for (int t = 16; t < 80; ++t)
        w[t] = std::rotl(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int t = 0; t < 80; ++t) {
        uint32_t f, k;
        if (t < 20) {
            f = (b & c) | (~b & d);
            k = 0x5a827999u;
        } else if (t < 40) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1u;
        } else if (t < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcu;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6u;
        }
        const uint32_t temp = std::rotl(a, 5) + f + e + k + w[t];
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = temp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
}

int hex_value(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

} // namespace

extern "C" {

void sl_sha1_reset(sl_sha1_state* state) {
    SL_ASSERT(state);
    state->h[0] = 0x67452301u;
    state->h[1] = 0xefcdab89u;
    state->h[2] = 0x98badcfeu;
    state->h[3] = 0x10325476u;
    state->h[4] = 0xc3d2e1f0u;
    state->length = 0;
}

void sl_sha1_update(sl_sha1_state* state, const void* data, size_t size) {
    SL_ASSERT(state && (data || size == 0));
    const auto* bytes = static_cast<const unsigned char*>(data);
    size_t used = static_cast<size_t>(state->length % 64);
    state->length += size;
    if (used != 0) {
        const size_t take = size < 64 - used ? size : 64 - used;
        std::memcpy(state->block + used, bytes, take);
        bytes += take;
        size -= take;
        used += take;
        if (used < 64)
            return;
        compress(state->h, state->block);
    }
    for (; size >= 64; bytes += 64, size -= 64)
        compress(state->h, bytes);
    if (size != 0)
        std::memcpy(state->block, bytes, size);
}

void sl_sha1_digest(const sl_sha1_state* state, unsigned char digest[SL_SHA1_SIZE]) {
    SL_ASSERT(state && digest);
    // Padding: a one bit, zeros to 56 bytes mod 64, then the length in bits, big-endian.
    sl_sha1_state end = *state;
    const uint64_t bits = state->length * 8;
    static const unsigned char pad[64] = {0x80};
    const size_t used = static_cast<size_t>(state->length % 64);
    sl_sha1_update(&end, pad, used < 56 ? 56 - used : 120 - used);
    unsigned char length[8];
    for (int i = 0; i < 8; ++i)
        length[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
    sl_sha1_update(&end, length, 8);
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j)
            digest[4 * i + j] = static_cast<unsigned char>(end.h[i] >> (24 - 8 * j));
}

void sl_sha1(const void* data, size_t size, unsigned char digest[SL_SHA1_SIZE]) {
    sl_sha1_state state;
    sl_sha1_reset(&state);
    sl_sha1_update(&state, data, size);
    sl_sha1_digest(&state, digest);
}

void sl_sha1_hex(const unsigned char digest[SL_SHA1_SIZE], char text[2 * SL_SHA1_SIZE + 1]) {
    SL_ASSERT(digest && text);
    static const char digits[] = "0123456789abcdef";
    for (int i = 0; i < SL_SHA1_SIZE; ++i) {
        text[2 * i] = digits[digest[i] >> 4];
        text[2 * i + 1] = digits[digest[i] & 15];
    }
    text[2 * SL_SHA1_SIZE] = '\0';
}

int sl_sha1_parse(const char* text, unsigned char digest[SL_SHA1_SIZE]) {
    SL_ASSERT(text && digest);
    unsigned char out[SL_SHA1_SIZE];
    for (int i = 0; i < SL_SHA1_SIZE; ++i) {
        const int high = hex_value(text[2 * i]);
        const int low = high < 0 ? -1 : hex_value(text[2 * i + 1]);
        if (low < 0)
            return 0;
        out[i] = static_cast<unsigned char>(high << 4 | low);
    }
    if (text[2 * SL_SHA1_SIZE] != '\0')
        return 0;
    std::memcpy(digest, out, sizeof out);
    return 1;
}

} // extern "C"
