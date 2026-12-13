// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>
#include <sonar/fmt/yaz0/yaz0.h>

#include <cstring>

extern "C" {

int sl_yaz0_is_compressed(const void* src, size_t src_size) {
    if (!src || src_size < SL_YAZ0_HEADER_SIZE)
        return 0;
    const auto* p = static_cast<const uint8_t*>(src);
    return (p[0] == 'Y' && p[1] == 'a' && p[2] == 'z' && p[3] == '0') ? 1 : 0;
}

sl_result sl_yaz0_decoded_size(const void* src, size_t src_size, size_t* out_size) {
    if (!out_size || !sl_yaz0_is_compressed(src, src_size))
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* p = static_cast<const uint8_t*>(src);
    *out_size = sl_load_be32(p + 4);
    return SL_OK;
}

sl_result sl_yaz0_decode(const void* src, size_t src_size, void* dst, size_t dst_capacity, size_t* out_written) {
    if (out_written)
        *out_written = 0;
    size_t decoded_size = 0;
    if (sl_yaz0_decoded_size(src, src_size, &decoded_size) != SL_OK)
        return SL_ERROR_INVALID_ARGUMENT;
    if (decoded_size == 0)
        return SL_OK;
    if (!dst)
        return SL_ERROR_INVALID_ARGUMENT;
    if (dst_capacity < decoded_size)
        return SL_ERROR_OUT_OF_MEMORY;

    const auto* in = static_cast<const uint8_t*>(src);
    auto* out = static_cast<uint8_t*>(dst);

    size_t in_pos = SL_YAZ0_HEADER_SIZE;
    size_t out_pos = 0;
    uint32_t valid_bits = 0;
    uint8_t group_header = 0;

    while (out_pos < decoded_size) {
        if (valid_bits == 0) {
            if (in_pos >= src_size)
                return SL_ERROR_INVALID_ARGUMENT;
            group_header = in[in_pos++];
            valid_bits = 8;
        }

        if ((group_header & 0x80u) != 0) {
            if (in_pos >= src_size)
                return SL_ERROR_INVALID_ARGUMENT;
            out[out_pos++] = in[in_pos++];
        } else {
            if (in_pos + 2 > src_size)
                return SL_ERROR_INVALID_ARGUMENT;
            const uint8_t b0 = in[in_pos++];
            const uint8_t b1 = in[in_pos++];
            const size_t dist = (static_cast<size_t>(b0 & 0x0Fu) << 8) | static_cast<size_t>(b1);
            const size_t copy_offset = dist + 1u;
            if (copy_offset > out_pos)
                return SL_ERROR_INVALID_ARGUMENT;

            size_t count = static_cast<size_t>(b0 >> 4);
            if (count == 0) {
                if (in_pos >= src_size)
                    return SL_ERROR_INVALID_ARGUMENT;
                count = static_cast<size_t>(in[in_pos++]) + 0x12u;
            } else {
                count += 2u;
            }

            if (out_pos + count > decoded_size)
                count = decoded_size - out_pos;

            size_t copy_pos = out_pos - copy_offset;
            for (size_t i = 0; i < count; ++i)
                out[out_pos++] = out[copy_pos++];
        }

        group_header <<= 1;
        --valid_bits;
    }

    if (out_written)
        *out_written = out_pos;
    return SL_OK;
}

sl_result sl_yaz0_encode(const void* src, size_t src_size, void* dst, size_t dst_capacity, size_t* out_written) {
    if (out_written)
        *out_written = 0;
    if ((!src && src_size > 0) || !dst || src_size > 0xFFFFFFFFu)
        return SL_ERROR_INVALID_ARGUMENT;
    if (dst_capacity < SL_YAZ0_HEADER_SIZE)
        return SL_ERROR_OUT_OF_MEMORY;

    const auto* in = static_cast<const uint8_t*>(src);
    auto* out = static_cast<uint8_t*>(dst);

    out[0] = 'Y';
    out[1] = 'a';
    out[2] = 'z';
    out[3] = '0';
    sl_store_be32(out + 4, static_cast<uint32_t>(src_size));
    std::memset(out + 8, 0, 8);

    size_t in_pos = 0;
    size_t out_pos = SL_YAZ0_HEADER_SIZE;

    while (in_pos < src_size) {
        if (out_pos >= dst_capacity)
            return SL_ERROR_OUT_OF_MEMORY;
        const size_t hdr_pos = out_pos++;
        uint8_t hdr = 0;

        for (int bit = 0; bit < 8 && in_pos < src_size; ++bit) {
            size_t best_len = 0;
            size_t best_dist = 0;
            const size_t max_dist = in_pos < 0x1000u ? in_pos : 0x1000u;
            const size_t max_len = (src_size - in_pos) < 0x111u ? (src_size - in_pos) : 0x111u;

            if (max_len >= 3) {
                const uint8_t c0 = in[in_pos];
                const uint8_t c1 = in[in_pos + 1];
                const uint8_t c2 = in[in_pos + 2];
                for (size_t d = 1; d <= max_dist; ++d) {
                    const size_t cand = in_pos - d;
                    if (in[cand] != c0 || in[cand + 1] != c1 || in[cand + 2] != c2)
                        continue;
                    size_t len = 3;
                    while (len < max_len && in[cand + len] == in[in_pos + len])
                        ++len;
                    if (len > best_len) {
                        best_len = len;
                        best_dist = d;
                        if (best_len == max_len)
                            break;
                    }
                }
            }

            if (best_len >= 3) {
                const uint32_t dist_m1 = static_cast<uint32_t>(best_dist - 1u);
                if (best_len >= 0x12u) {
                    if (out_pos + 3 > dst_capacity)
                        return SL_ERROR_OUT_OF_MEMORY;
                    out[out_pos++] = static_cast<uint8_t>((dist_m1 >> 8) & 0x0Fu);
                    out[out_pos++] = static_cast<uint8_t>(dist_m1 & 0xFFu);
                    out[out_pos++] = static_cast<uint8_t>(best_len - 0x12u);
                } else {
                    if (out_pos + 2 > dst_capacity)
                        return SL_ERROR_OUT_OF_MEMORY;
                    out[out_pos++] = static_cast<uint8_t>(((best_len - 2u) << 4) | ((dist_m1 >> 8) & 0x0Fu));
                    out[out_pos++] = static_cast<uint8_t>(dist_m1 & 0xFFu);
                }
                in_pos += best_len;
            } else {
                if (out_pos + 1 > dst_capacity)
                    return SL_ERROR_OUT_OF_MEMORY;
                hdr |= static_cast<uint8_t>(0x80u >> bit);
                out[out_pos++] = in[in_pos++];
            }
        }
        out[hdr_pos] = hdr;
    }

    if (out_written)
        *out_written = out_pos;
    return SL_OK;
}

} // extern "C"
