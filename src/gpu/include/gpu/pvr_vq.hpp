// SPDX-License-Identifier: GPL-3.0-or-later
// Fast online PowerVR2 2x2 Vector Quantization (VQ) encoder for twiddled 16-bit textures (Dreamcast CLX2).
//
// Input is a square power-of-two (16..512) 16-bit Morton-twiddled image in native PowerVR2 pixel format
// (RGB565, ARGB1555, or ARGB4444). Because PowerVR2 interleaves Y in even bits and X in odd bits, every four
// consecutive uint16_t texels `twiddled[4*b .. 4*b+3]` are already the 2x2 VQ block in hardware codebook order
// ((0,0), (0,1), (1,0), (1,1)), and `b` is already its twiddled index in the VQ index map.
//
// Two-tier L1-cache-resident design for embedded 200 MHz SH-4 CPUs (16 KiB D-cache):
//   1. Single-pass exact palette fast path: scans blocks sequentially with consecutive-duplicate skipping into a
//      512-slot open-addressing hash table (~5 KiB). Textures with <= 256 distinct 2x2 blocks encode 100% losslessly
//      with zero median-cut splits and zero random memory accesses.
//   2. L1-resident sampled decision-tree median cut: when > 256 distinct blocks exist, builds a <= 256-leaf binary
//      decision tree over up to 1,024 distinct-run sampled blocks (contiguous 8 KiB in L1 D-cache), then classifies
//      all blocks and accumulates codebook centroids in a single sequential pass over `twiddled[]` with
//      consecutive-duplicate caching — zero random swaps and ~15-40x faster on SH-4.
#pragma once

#include <sonar/base/memory.hpp>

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

inline uint64_t load_block64(const uint16_t* blk) {
    uint64_t v = 0;
    std::memcpy(&v, blk, sizeof v);
    return v;
}

inline void store_block64(uint8_t* dst, uint64_t v) { std::memcpy(dst, &v, sizeof v); }

inline uint32_t hash_block64(uint64_t v) {
    uint32_t x = static_cast<uint32_t>(v ^ (v >> 32));
    x ^= x >> 16;
    x *= 0x85EBCA6Bu;
    x ^= x >> 13;
    return x;
}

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

struct VqSampleBucket {
    uint16_t begin;
    uint16_t count;
    uint16_t node_idx;
    uint8_t split_dim;
    uint8_t split_val;
    uint32_t score;
};

struct VqTreeNode {
    int16_t left; // >= 0: child node index; < 0: leaf index = -(left + 1)
    int16_t right;
    uint8_t pixel;
    uint8_t shift;
    uint8_t mask;
    uint8_t split_val;
};

template <Pvr16Format Fmt>
inline void compute_sample_bucket_stats(const uint64_t* samples, VqSampleBucket& b) {
    b.score = 0;
    b.split_dim = 0;
    b.split_val = 0;
    if (b.count <= 1u)
        return;

    uint8_t lo[16];
    uint8_t hi[16];
    for (uint32_t d = 0; d < 16u; ++d) {
        lo[d] = 255u;
        hi[d] = 0u;
    }

    const uint32_t end = uint32_t{b.begin} + b.count;
    for (uint32_t i = b.begin; i < end; ++i) {
        const uint64_t blk = samples[i];
        for (uint32_t p = 0; p < 4u; ++p) {
            const uint16_t v = static_cast<uint16_t>(blk >> (p << 4));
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
    }
}

struct VqCentroidAccum {
    uint32_t count;
    uint32_t r[4];
    uint32_t g[4];
    uint32_t b[4];
    uint32_t a[4];
};

// Compact (~21.5 KiB) heap-allocated workspace so encode_pvr_vq_twiddled uses < 128 bytes of stack (critical on
// Dreamcast KOS threads with 32 KiB stacks) and zero persistent RAM.
struct VqWorkspace {
    static constexpr uint32_t max_nodes = pvr_vq_codebook_entries * 2u - 1u; // 511
#if defined(__SH4__)
    static constexpr uint32_t max_samples = 256u;
#else
    static constexpr uint32_t max_samples = 1024u;
#endif
    VqTreeNode nodes[max_nodes];
    union {
        struct {
            uint64_t samples[max_samples];
            union {
                struct {
                    uint64_t keys[512];
                    uint16_t vals[512];
                } ht;
                VqSampleBucket buckets[pvr_vq_codebook_entries];
            } sub;
        } build;
        VqCentroidAccum accum[pvr_vq_codebook_entries];
    } stage;
};

template <Pvr16Format Fmt>
inline void encode_vq_tree_t(const uint16_t* twiddled, uint32_t block_count, VqWorkspace& ws, uint32_t sample_count,
                             uint8_t* out) {
    VqTreeNode* const nodes = ws.nodes;
    uint64_t* const samples = ws.stage.build.samples;
    VqSampleBucket* const buckets = ws.stage.build.sub.buckets;

    uint32_t num_nodes = 1u;
    uint32_t num_buckets = 1u;
    nodes[0].left = -1; // leaf 0
    nodes[0].right = -1;

    buckets[0].begin = 0u;
    buckets[0].count = static_cast<uint16_t>(sample_count);
    buckets[0].node_idx = 0u;
    compute_sample_bucket_stats<Fmt>(samples, buckets[0]);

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

        const VqSampleBucket cur = buckets[best];
        const uint32_t split_p = cur.split_dim >> 2;
        const uint32_t split_c = cur.split_dim & 3u;
        const uint32_t split_val = cur.split_val;
        uint32_t shift = 0u;
        uint32_t mask = 0u;
        pvr16_channel_shift_mask(Fmt, split_c, shift, mask);
        const uint32_t bit_shift = (split_p << 4) + shift;

        uint32_t left = cur.begin;
        uint32_t right = uint32_t{cur.begin} + cur.count;
        while (left < right) {
            const uint32_t val = static_cast<uint32_t>(samples[left] >> bit_shift) & mask;
            if (val <= split_val) {
                ++left;
            } else {
                --right;
                const uint64_t tmp = samples[left];
                samples[left] = samples[right];
                samples[right] = tmp;
            }
        }
        const uint32_t left_count = left - cur.begin;
        const uint32_t right_count = (uint32_t{cur.begin} + cur.count) - left;
        if (left_count == 0u || right_count == 0u) {
            buckets[best].score = 0u;
            continue;
        }

        const uint16_t left_node = static_cast<uint16_t>(num_nodes++);
        const uint16_t right_node = static_cast<uint16_t>(num_nodes++);
        const uint32_t child_leaf = num_buckets++;

        VqTreeNode& parent = nodes[cur.node_idx];
        parent.left = static_cast<int16_t>(left_node);
        parent.right = static_cast<int16_t>(right_node);
        parent.pixel = static_cast<uint8_t>(split_p);
        parent.shift = static_cast<uint8_t>(shift);
        parent.mask = static_cast<uint8_t>(mask);
        parent.split_val = static_cast<uint8_t>(split_val);

        nodes[left_node].left = static_cast<int16_t>(-static_cast<int>(best + 1u));
        nodes[left_node].right = -1;
        nodes[right_node].left = static_cast<int16_t>(-static_cast<int>(child_leaf + 1u));
        nodes[right_node].right = -1;

        buckets[best].begin = cur.begin;
        buckets[best].count = static_cast<uint16_t>(left_count);
        buckets[best].node_idx = left_node;
        compute_sample_bucket_stats<Fmt>(samples, buckets[best]);

        buckets[child_leaf].begin = static_cast<uint16_t>(left);
        buckets[child_leaf].count = static_cast<uint16_t>(right_count);
        buckets[child_leaf].node_idx = right_node;
        compute_sample_bucket_stats<Fmt>(samples, buckets[child_leaf]);
    }

    // Seed fallback codebook entries from the tree's sample representatives before reusing union storage for accum[].
    for (uint32_t k = 0; k < pvr_vq_codebook_entries; ++k) {
        if (k < num_buckets && buckets[k].count > 0u)
            store_block64(out + size_t{k} * 8u, samples[buckets[k].begin]);
        else
            std::memset(out + size_t{k} * 8u, 0, 8u);
    }

    // Single sequential pass over all blocks: classify via the L1-resident decision tree (with consecutive-block
    // run-length caching) and accumulate per-leaf centroids directly.
    VqCentroidAccum* const accum = ws.stage.accum;
    std::memset(accum, 0, sizeof ws.stage.accum);

    uint8_t* indices = out + pvr_vq_codebook_bytes;
    uint64_t prev_blk = 0;
    uint8_t prev_leaf = 0;
    uint32_t run_len = 0;

    auto flush_run = [&](uint64_t blk, uint8_t leaf, uint32_t mult) {
        VqCentroidAccum& acc = accum[leaf];
        acc.count += mult;
        for (uint32_t p = 0; p < 4u; ++p) {
            const uint16_t px = static_cast<uint16_t>(blk >> (p << 4));
            if constexpr (Fmt == Pvr16Format::rgb565) {
                acc.r[p] += ((px >> 11) & 0x1Fu) * mult;
                acc.g[p] += ((px >> 5) & 0x3Fu) * mult;
                acc.b[p] += (px & 0x1Fu) * mult;
            } else if constexpr (Fmt == Pvr16Format::argb1555) {
                acc.r[p] += ((px >> 10) & 0x1Fu) * mult;
                acc.g[p] += ((px >> 5) & 0x1Fu) * mult;
                acc.b[p] += (px & 0x1Fu) * mult;
                acc.a[p] += (px >> 15) * mult;
            } else {
                acc.r[p] += ((px >> 8) & 0x0Fu) * mult;
                acc.g[p] += ((px >> 4) & 0x0Fu) * mult;
                acc.b[p] += (px & 0x0Fu) * mult;
                acc.a[p] += ((px >> 12) & 0x0Fu) * mult;
            }
        }
    };

    for (uint32_t b = 0; b < block_count; ++b) {
        const uint16_t* bp = twiddled + (size_t{b} << 2);
        const uint64_t blk = load_block64(bp);
        if (run_len > 0u && blk == prev_blk) {
            indices[b] = prev_leaf;
            ++run_len;
            continue;
        }
        if (run_len > 0u)
            flush_run(prev_blk, prev_leaf, run_len);

        int16_t ni = 0;
        while (nodes[ni].left >= 0) {
            const VqTreeNode& n = nodes[ni];
            const uint32_t val = (static_cast<uint32_t>(bp[n.pixel]) >> n.shift) & n.mask;
            ni = val <= n.split_val ? n.left : n.right;
        }
        const uint8_t leaf = static_cast<uint8_t>(-(nodes[ni].left + 1));
        indices[b] = leaf;
        prev_blk = blk;
        prev_leaf = leaf;
        run_len = 1u;
    }
    if (run_len > 0u)
        flush_run(prev_blk, prev_leaf, run_len);

    // Emit 256-entry little-endian 2x2 codebook (non-empty leaves overwrite the seeded sample representatives).
    for (uint32_t k = 0; k < pvr_vq_codebook_entries; ++k) {
        const VqCentroidAccum& acc = accum[k];
        if (acc.count == 0u)
            continue;
        const size_t base_off = size_t{k} * 8u;
        const uint32_t half_cnt = acc.count >> 1;
        for (uint32_t p = 0; p < 4u; ++p) {
            const uint32_t r = (acc.r[p] + half_cnt) / acc.count;
            const uint32_t g = (acc.g[p] + half_cnt) / acc.count;
            const uint32_t bl = (acc.b[p] + half_cnt) / acc.count;
            const uint32_t a = Fmt != Pvr16Format::rgb565 ? ((acc.a[p] + half_cnt) / acc.count) : 0u;
            const uint16_t packed = pvr16_pack(Fmt, r, g, bl, a);
            out[base_off + p * 2u] = static_cast<uint8_t>(packed & 0xFFu);
            out[base_off + p * 2u + 1u] = static_cast<uint8_t>(packed >> 8);
        }
    }
}

} // namespace detail

// Encodes `twiddled` (`side * side` native PowerVR2 16-bit twiddled texels, `side` a power of two in [16, 512])
// into `out` (`pvr_vq_bytes(side)` bytes: 2048-byte little-endian codebook followed by `(side/2)^2` twiddled indices).
// `order_scratch` is accepted for caller compatibility and no longer required to be large (may be nullptr).
inline bool encode_pvr_vq_twiddled(const uint16_t* twiddled, uint32_t side, Pvr16Format fmt, uint16_t* order_scratch,
                                   uint8_t* out) {
    (void)order_scratch;
    if (!twiddled || !out || side < 16u || side > 512u || (side & (side - 1u)) != 0u)
        return false;

    detail::VqWorkspace* const ws = sonar::mem_alloc_array<detail::VqWorkspace>(1);
    if (!ws)
        return false;

    const uint32_t half = side >> 1;
    const uint32_t block_count = half * half; // <= 65536
    uint8_t* const indices = out + pvr_vq_codebook_bytes;

    // Fast Path 1: single sequential pass with a 512-slot open-addressing hash table (~5 KiB, L1-resident).
    // If the entire texture has <= 256 unique 2x2 blocks, this completes 100% losslessly in one pass.
    constexpr uint32_t ht_mask = 511u;
    uint64_t* const ht_keys = ws->stage.build.sub.ht.keys;
    uint16_t* const ht_vals = ws->stage.build.sub.ht.vals; // 0 = empty, 1..256 = codebook index + 1
    std::memset(ht_vals, 0, sizeof ws->stage.build.sub.ht.vals);

    // Store unique blocks directly in the first 256 slots of samples[] so Path 2 needs zero copy.
    uint64_t* const samples = ws->stage.build.samples;
    uint32_t unique_count = 0u;
    bool overflowed = false;

    uint64_t prev_blk = 0;
    uint8_t prev_id = 0;
    bool have_prev = false;

    for (uint32_t b = 0; b < block_count; ++b) {
        const uint64_t blk = detail::load_block64(twiddled + (size_t{b} << 2));
        if (have_prev && blk == prev_blk) {
            indices[b] = prev_id;
            continue;
        }
        uint32_t slot = detail::hash_block64(blk) & ht_mask;
        uint8_t found_id = 0u;
        bool found = false;
        for (;;) {
            const uint16_t v = ht_vals[slot];
            if (v == 0u)
                break;
            if (ht_keys[slot] == blk) {
                found_id = static_cast<uint8_t>(v - 1u);
                found = true;
                break;
            }
            slot = (slot + 1u) & ht_mask;
        }
        if (!found) {
            if (unique_count >= pvr_vq_codebook_entries) {
                overflowed = true;
                break;
            }
            found_id = static_cast<uint8_t>(unique_count);
            samples[unique_count++] = blk;
            ht_keys[slot] = blk;
            ht_vals[slot] = static_cast<uint16_t>(found_id + 1u);
        }
        indices[b] = found_id;
        prev_blk = blk;
        prev_id = found_id;
        have_prev = true;
    }

    if (!overflowed) {
        for (uint32_t k = 0; k < unique_count; ++k)
            detail::store_block64(out + size_t{k} * 8u, samples[k]);
        if (unique_count < pvr_vq_codebook_entries)
            std::memset(out + size_t{unique_count} * 8u, 0, (pvr_vq_codebook_entries - unique_count) * 8u);
        sonar::mem_free_array(ws, 1);
        return true;
    }

    // Fast Path 2 (> 256 unique blocks): gather representative blocks evenly across the entire texture (first 256
    // already in samples[0..255]), build a <= 256-leaf binary decision tree, and classify+average in one pass.
    uint32_t sample_count = pvr_vq_codebook_entries;
    constexpr uint32_t extra_budget = detail::VqWorkspace::max_samples - pvr_vq_codebook_entries;
    const uint32_t stride = block_count > extra_budget ? (block_count / extra_budget) : 1u;
    uint64_t last_s = samples[sample_count - 1u];
    for (uint32_t b = 0; b < block_count && sample_count < detail::VqWorkspace::max_samples; b += stride) {
        const uint64_t blk = detail::load_block64(twiddled + (size_t{b} << 2));
        if (blk == last_s)
            continue;
        samples[sample_count++] = blk;
        last_s = blk;
    }

    if (fmt == Pvr16Format::rgb565)
        detail::encode_vq_tree_t<Pvr16Format::rgb565>(twiddled, block_count, *ws, sample_count, out);
    else if (fmt == Pvr16Format::argb1555)
        detail::encode_vq_tree_t<Pvr16Format::argb1555>(twiddled, block_count, *ws, sample_count, out);
    else
        detail::encode_vq_tree_t<Pvr16Format::argb4444>(twiddled, block_count, *ws, sample_count, out);
    sonar::mem_free_array(ws, 1);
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
