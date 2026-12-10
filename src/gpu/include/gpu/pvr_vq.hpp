// SPDX-License-Identifier: GPL-3.0-or-later
// Fast online PowerVR2 2x2 Vector Quantization (VQ) encoder for twiddled 16-bit textures (Dreamcast CLX2).
//
// Input is a square power-of-two (16..512) 16-bit Morton-twiddled image in native PowerVR2 pixel format
// (RGB565, ARGB1555, or ARGB4444). Because PowerVR2 interleaves Y in even bits and X in odd bits, every four
// consecutive uint16_t texels `twiddled[4*b .. 4*b+3]` are already the 2x2 VQ block in hardware codebook order
// ((0,0), (0,1), (1,0), (1,1)), and `b` is already its twiddled index in the VQ index map.
//
// Uses greedy 256-bucket median-cut over the 16 per-block channels with strided range estimation on large buckets,
// duplicate-block skipping, and branchless shift/mask partitioning so textures with <= 256 distinct 2x2 blocks encode
// losslessly while 256x256 textures compress 7.1x (128 KiB -> 18 KiB) at full native resolution rapidly on SH-4.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sonar::gpu {

enum class Pvr16Format : uint8_t {
    rgb565 = 0,
    argb1555 = 1,
    argb4444 = 2,
};

constexpr size_t pvr_vq_codebook_entries = 256u;
constexpr size_t pvr_vq_codebook_bytes = pvr_vq_codebook_entries * 4u * sizeof(uint16_t); // 2048 bytes

inline size_t pvr_vq_bytes(uint32_t side) {
    const uint32_t half = side >> 1;
    return pvr_vq_codebook_bytes + size_t{half} * half;
}

namespace detail {

inline void pvr16_channel_shift_mask(Pvr16Format fmt, uint32_t c, uint32_t& shift, uint32_t& mask) {
    switch (fmt) {
    case Pvr16Format::rgb565:
        if (c == 0u) {
            shift = 11u;
            mask = 0x1Fu;
        } else if (c == 1u) {
            shift = 5u;
            mask = 0x3Fu;
        } else {
            shift = 0u;
            mask = 0x1Fu;
        }
        return;
    case Pvr16Format::argb1555:
        if (c == 0u) {
            shift = 10u;
            mask = 0x1Fu;
        } else if (c == 1u) {
            shift = 5u;
            mask = 0x1Fu;
        } else if (c == 2u) {
            shift = 0u;
            mask = 0x1Fu;
        } else {
            shift = 15u;
            mask = 0x01u;
        }
        return;
    case Pvr16Format::argb4444:
        if (c == 0u) {
            shift = 8u;
            mask = 0x0Fu;
        } else if (c == 1u) {
            shift = 4u;
            mask = 0x0Fu;
        } else if (c == 2u) {
            shift = 0u;
            mask = 0x0Fu;
        } else {
            shift = 12u;
            mask = 0x0Fu;
        }
        return;
    }
    shift = 0u;
    mask = 0u;
}

inline uint16_t pvr16_pack(Pvr16Format fmt, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    switch (fmt) {
    case Pvr16Format::rgb565: return static_cast<uint16_t>(((r & 0x1Fu) << 11) | ((g & 0x3Fu) << 5) | (b & 0x1Fu));
    case Pvr16Format::argb1555:
        return static_cast<uint16_t>(((a ? 1u : 0u) << 15) | ((r & 0x1Fu) << 10) | ((g & 0x1Fu) << 5) | (b & 0x1Fu));
    case Pvr16Format::argb4444:
        return static_cast<uint16_t>(((a & 0x0Fu) << 12) | ((r & 0x0Fu) << 8) | ((g & 0x0Fu) << 4) | (b & 0x0Fu));
    }
    return 0u;
}

inline uint32_t pvr_vq_ilog2(uint32_t v) {
    uint32_t r = 0u;
    while (v >>= 1)
        ++r;
    return r;
}

struct VqBucket {
    uint32_t begin = 0;
    uint32_t count = 0;
    uint32_t score = 0;
    uint8_t split_dim = 0;
    uint8_t split_val = 0;
};

template <Pvr16Format Fmt>
inline void scan_vq_range(const uint16_t* twiddled, const uint16_t* order, uint32_t begin, uint32_t end,
                          uint32_t stride, uint8_t lo[16], uint8_t hi[16]) {
    for (uint32_t d = 0; d < 16u; ++d) {
        lo[d] = 255u;
        hi[d] = 0u;
    }

    uint16_t prev0 = 0;
    uint16_t prev1 = 0;
    uint16_t prev2 = 0;
    uint16_t prev3 = 0;
    bool have_prev = false;

    for (uint32_t i = begin; i < end; i += stride) {
        const uint16_t* blk = twiddled + (size_t{order[i]} << 2);
        const uint16_t p0 = blk[0];
        const uint16_t p1 = blk[1];
        const uint16_t p2 = blk[2];
        const uint16_t p3 = blk[3];
        if (have_prev && p0 == prev0 && p1 == prev1 && p2 == prev2 && p3 == prev3)
            continue;
        prev0 = p0;
        prev1 = p1;
        prev2 = p2;
        prev3 = p3;
        have_prev = true;

        const uint16_t px[4] = {p0, p1, p2, p3};
        for (uint32_t p = 0; p < 4u; ++p) {
            const uint16_t v = px[p];
            const uint32_t d = p << 2;
            if constexpr (Fmt == Pvr16Format::rgb565) {
                const uint8_t r = static_cast<uint8_t>((v >> 11) & 0x1Fu);
                const uint8_t g = static_cast<uint8_t>((v >> 5) & 0x3Fu);
                const uint8_t bl = static_cast<uint8_t>(v & 0x1Fu);
                if (r < lo[d])
                    lo[d] = r;
                if (r > hi[d])
                    hi[d] = r;
                if (g < lo[d + 1u])
                    lo[d + 1u] = g;
                if (g > hi[d + 1u])
                    hi[d + 1u] = g;
                if (bl < lo[d + 2u])
                    lo[d + 2u] = bl;
                if (bl > hi[d + 2u])
                    hi[d + 2u] = bl;
            } else if constexpr (Fmt == Pvr16Format::argb1555) {
                const uint8_t r = static_cast<uint8_t>((v >> 10) & 0x1Fu);
                const uint8_t g = static_cast<uint8_t>((v >> 5) & 0x1Fu);
                const uint8_t bl = static_cast<uint8_t>(v & 0x1Fu);
                const uint8_t a = static_cast<uint8_t>(v >> 15);
                if (r < lo[d])
                    lo[d] = r;
                if (r > hi[d])
                    hi[d] = r;
                if (g < lo[d + 1u])
                    lo[d + 1u] = g;
                if (g > hi[d + 1u])
                    hi[d + 1u] = g;
                if (bl < lo[d + 2u])
                    lo[d + 2u] = bl;
                if (bl > hi[d + 2u])
                    hi[d + 2u] = bl;
                if (a < lo[d + 3u])
                    lo[d + 3u] = a;
                if (a > hi[d + 3u])
                    hi[d + 3u] = a;
            } else {
                const uint8_t r = static_cast<uint8_t>((v >> 8) & 0x0Fu);
                const uint8_t g = static_cast<uint8_t>((v >> 4) & 0x0Fu);
                const uint8_t bl = static_cast<uint8_t>(v & 0x0Fu);
                const uint8_t a = static_cast<uint8_t>((v >> 12) & 0x0Fu);
                if (r < lo[d])
                    lo[d] = r;
                if (r > hi[d])
                    hi[d] = r;
                if (g < lo[d + 1u])
                    lo[d + 1u] = g;
                if (g > hi[d + 1u])
                    hi[d + 1u] = g;
                if (bl < lo[d + 2u])
                    lo[d + 2u] = bl;
                if (bl > hi[d + 2u])
                    hi[d + 2u] = bl;
                if (a < lo[d + 3u])
                    lo[d + 3u] = a;
                if (a > hi[d + 3u])
                    hi[d + 3u] = a;
            }
        }
    }
}

template <Pvr16Format Fmt>
inline void compute_vq_bucket_stats_t(const uint16_t* twiddled, const uint16_t* order, VqBucket& b, bool exact) {
    b.score = 0;
    b.split_dim = 0;
    b.split_val = 0;
    if (b.count <= 1u)
        return;

    // On large buckets (> 512 blocks), stride-sample ~512 blocks first to avoid scanning 16K blocks on upper splits.
    // If sampling sees zero span, fall back to an exact scan so sparse details are never missed.
    uint32_t stride = (!exact && b.count > 512u) ? (b.count >> 9) : 1u;
    if (stride < 1u)
        stride = 1u;

    uint8_t lo[16];
    uint8_t hi[16];
    for (;;) {
        scan_vq_range<Fmt>(twiddled, order, b.begin, b.begin + b.count, stride, lo, hi);

        uint32_t best_wspan = 0u;
        uint32_t best_dim = 0u;
        for (uint32_t d = 0; d < 16u; ++d) {
            const uint32_t c = d & 3u;
            if constexpr (Fmt == Pvr16Format::rgb565) {
                if (c == 3u)
                    continue;
            }
            if (hi[d] <= lo[d])
                continue;
            const uint32_t span = static_cast<uint32_t>(hi[d] - lo[d]);
            uint32_t weight = 1u;
            if constexpr (Fmt == Pvr16Format::rgb565)
                weight = (c == 1u) ? 1u : 2u; // normalize 5-bit R/B against 6-bit G
            else if constexpr (Fmt == Pvr16Format::argb1555)
                weight = (c == 3u) ? 124u : 1u; // keep 1-bit alpha islands strictly separated
            else
                weight = (c == 3u) ? 2u : 1u; // prioritize crisp UI alpha edges
            const uint32_t wspan = span * weight;
            if (wspan > best_wspan) {
                best_wspan = wspan;
                best_dim = d;
            }
        }

        if (best_wspan > 0u) {
            b.split_dim = static_cast<uint8_t>(best_dim);
            b.split_val = static_cast<uint8_t>((static_cast<uint32_t>(lo[best_dim]) + hi[best_dim]) >> 1);
            b.score = best_wspan * best_wspan * (1u + pvr_vq_ilog2(b.count));
            return;
        }
        if (stride == 1u)
            return;
        stride = 1u;
    }
}

inline void compute_vq_bucket_stats(const uint16_t* twiddled, const uint16_t* order, Pvr16Format fmt, VqBucket& b,
                                    bool exact = false) {
    if (fmt == Pvr16Format::rgb565)
        compute_vq_bucket_stats_t<Pvr16Format::rgb565>(twiddled, order, b, exact);
    else if (fmt == Pvr16Format::argb1555)
        compute_vq_bucket_stats_t<Pvr16Format::argb1555>(twiddled, order, b, exact);
    else
        compute_vq_bucket_stats_t<Pvr16Format::argb4444>(twiddled, order, b, exact);
}

template <Pvr16Format Fmt>
inline void emit_vq_codebook(const uint16_t* twiddled, const uint16_t* order, const VqBucket* buckets,
                             uint32_t num_buckets, uint8_t* out) {
    uint8_t* indices = out + pvr_vq_codebook_bytes;
    for (uint32_t k = 0; k < num_buckets; ++k) {
        const VqBucket& b = buckets[k];
        uint32_t sum_r[4] = {};
        uint32_t sum_g[4] = {};
        uint32_t sum_b[4] = {};
        uint32_t sum_a[4] = {};
        const uint32_t end = b.begin + b.count;
        for (uint32_t i = b.begin; i < end; ++i) {
            const uint16_t idx = order[i];
            indices[idx] = static_cast<uint8_t>(k);
            const uint16_t* blk = twiddled + (size_t{idx} << 2);
            for (uint32_t p = 0; p < 4u; ++p) {
                const uint16_t px = blk[p];
                if constexpr (Fmt == Pvr16Format::rgb565) {
                    sum_r[p] += (px >> 11) & 0x1Fu;
                    sum_g[p] += (px >> 5) & 0x3Fu;
                    sum_b[p] += px & 0x1Fu;
                } else if constexpr (Fmt == Pvr16Format::argb1555) {
                    sum_r[p] += (px >> 10) & 0x1Fu;
                    sum_g[p] += (px >> 5) & 0x1Fu;
                    sum_b[p] += px & 0x1Fu;
                    sum_a[p] += px >> 15;
                } else {
                    sum_r[p] += (px >> 8) & 0x0Fu;
                    sum_g[p] += (px >> 4) & 0x0Fu;
                    sum_b[p] += px & 0x0Fu;
                    sum_a[p] += (px >> 12) & 0x0Fu;
                }
            }
        }
        const uint32_t half_cnt = b.count >> 1;
        for (uint32_t p = 0; p < 4u; ++p) {
            const uint32_t r = (sum_r[p] + half_cnt) / b.count;
            const uint32_t g = (sum_g[p] + half_cnt) / b.count;
            const uint32_t bl = (sum_b[p] + half_cnt) / b.count;
            const uint32_t a = Fmt != Pvr16Format::rgb565 ? ((sum_a[p] + half_cnt) / b.count) : 0u;
            const uint16_t packed = pvr16_pack(Fmt, r, g, bl, a);
            const size_t off = (size_t{k} * 4u + p) * 2u;
            out[off] = static_cast<uint8_t>(packed & 0xFFu);
            out[off + 1u] = static_cast<uint8_t>(packed >> 8);
        }
    }
}

} // namespace detail

// Encodes `twiddled` (`side * side` native PowerVR2 16-bit twiddled texels, `side` a power of two in [16, 512])
// into `out` (`pvr_vq_bytes(side)` bytes: 2048-byte little-endian codebook followed by `(side/2)^2` twiddled indices).
// `order_scratch` must hold at least `(side/2) * (side/2)` uint16_t entries.
inline bool encode_pvr_vq_twiddled(const uint16_t* twiddled, uint32_t side, Pvr16Format fmt, uint16_t* order_scratch,
                                   uint8_t* out) {
    if (!twiddled || !order_scratch || !out || side < 16u || side > 512u || (side & (side - 1u)) != 0u)
        return false;

    const uint32_t half = side >> 1;
    const uint32_t block_count = half * half; // <= 65536
    for (uint32_t i = 0; i < block_count; ++i)
        order_scratch[i] = static_cast<uint16_t>(i);

    detail::VqBucket buckets[pvr_vq_codebook_entries];
    uint32_t num_buckets = 1u;
    buckets[0].begin = 0u;
    buckets[0].count = block_count;
    detail::compute_vq_bucket_stats(twiddled, order_scratch, fmt, buckets[0]);

    while (num_buckets < pvr_vq_codebook_entries) {
        uint32_t best = 0u;
        uint32_t best_score = 0u;
        for (uint32_t i = 0; i < num_buckets; ++i) {
            if (buckets[i].score > best_score) {
                best_score = buckets[i].score;
                best = i;
            }
        }
        if (best_score == 0u)
            break;

        const detail::VqBucket cur = buckets[best];
        const uint32_t split_p = cur.split_dim >> 2;
        const uint32_t split_c = cur.split_dim & 3u;
        const uint32_t split_val = cur.split_val;
        uint32_t shift = 0u;
        uint32_t mask = 0u;
        detail::pvr16_channel_shift_mask(fmt, split_c, shift, mask);

        uint32_t left = cur.begin;
        uint32_t right = cur.begin + cur.count;
        while (left < right) {
            const uint32_t val =
                (static_cast<uint32_t>(twiddled[(size_t{order_scratch[left]} << 2) | split_p]) >> shift) & mask;
            if (val <= split_val) {
                ++left;
            } else {
                --right;
                const uint16_t tmp = order_scratch[left];
                order_scratch[left] = order_scratch[right];
                order_scratch[right] = tmp;
            }
        }

        const uint32_t left_count = left - cur.begin;
        const uint32_t right_count = (cur.begin + cur.count) - left;
        if (left_count == 0u || right_count == 0u) {
            detail::compute_vq_bucket_stats(twiddled, order_scratch, fmt, buckets[best], true);
            if (buckets[best].split_dim == cur.split_dim && buckets[best].split_val == cur.split_val)
                buckets[best].score = 0u;
            continue;
        }

        buckets[best].begin = cur.begin;
        buckets[best].count = left_count;
        detail::compute_vq_bucket_stats(twiddled, order_scratch, fmt, buckets[best]);

        detail::VqBucket& child = buckets[num_buckets++];
        child.begin = left;
        child.count = right_count;
        detail::compute_vq_bucket_stats(twiddled, order_scratch, fmt, child);
    }

    if (fmt == Pvr16Format::rgb565)
        detail::emit_vq_codebook<Pvr16Format::rgb565>(twiddled, order_scratch, buckets, num_buckets, out);
    else if (fmt == Pvr16Format::argb1555)
        detail::emit_vq_codebook<Pvr16Format::argb1555>(twiddled, order_scratch, buckets, num_buckets, out);
    else
        detail::emit_vq_codebook<Pvr16Format::argb4444>(twiddled, order_scratch, buckets, num_buckets, out);

    if (num_buckets < pvr_vq_codebook_entries) {
        std::memset(out + size_t{num_buckets} * 8u, 0, (pvr_vq_codebook_entries - num_buckets) * 8u);
    }
    return true;
}

// Decodes a PowerVR2 twiddled VQ buffer back into `side * side` twiddled 16-bit texels (for host verification tests).
inline bool decode_pvr_vq_twiddled(const uint8_t* vq, uint32_t side, uint16_t* out_twiddled) {
    if (!vq || !out_twiddled || side < 16u || side > 512u || (side & (side - 1u)) != 0u)
        return false;
    const uint32_t half = side >> 1;
    const uint32_t block_count = half * half;
    const uint8_t* indices = vq + pvr_vq_codebook_bytes;
    for (uint32_t b = 0; b < block_count; ++b) {
        const size_t cb_off = size_t{indices[b]} * 8u;
        uint16_t* dst = out_twiddled + (size_t{b} << 2);
        for (uint32_t p = 0; p < 4u; ++p) {
            dst[p] =
                static_cast<uint16_t>(vq[cb_off + p * 2u] | (static_cast<uint16_t>(vq[cb_off + p * 2u + 1u]) << 8));
        }
    }
    return true;
}

} // namespace sonar::gpu
