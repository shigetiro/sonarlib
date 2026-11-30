// SPDX-License-Identifier: GPL-3.0-or-later
// A mesh's morph targets at a draw's weights (sl_mesh_desc.morph_target_count, gpu_sink.cpp's morphs): each thread
// copies one element of the mesh, every word of it, into the frame's morphed vertices, its position moved by each
// target's delta at its weight and, where the targets carry normals, its normal too, made unit length again when the
// mesh asks (SL_MESH_MORPH_NORMALIZE), a target of nonzero weight moves it and it is not zero. The elements are the
// mesh's vertices, or with terms its terms' rows (gpu_sink.cpp's mesh_terms), after its vertices' rows, which each
// thread copies one of as given. The draw then binds the morphed vertices or rows in place of the mesh's. Every sum
// is precise and no dot or mad is written (exact.hlsli), so the morph gives the capture's bits (capture.cpp,
// morph_element).

#include "exact.hlsli"

// The mesh's head words, then its elements, every word as given, then its position deltas, three floats an element
// for each target in turn, then its normal deltas the same way when it has them.
StructuredBuffer<uint> source : register(t0, space0);
// The frame's morphed vertices and rows, each mesh's at its own place.
RWStructuredBuffer<uint> morphed : register(u0, space1);

#define NONE 0xFFFFFFFFu
#define MORPH_NORMALIZE 1u
#define MORPH_MOST_PAIRS 64u

cbuffer Morph : register(b0, space2) {
    uint element_count;
    uint stride_words;    // an element's words
    uint position_word;   // the position's first word in an element
    uint normal_word;     // the normal's, or NONE when the targets carry no normals
    uint out_word;        // the first morphed word
    uint pair_count;      // the weights given, at most MORPH_MOST_PAIRS
    uint flags;           // MORPH_NORMALIZE
    uint normals_from;    // the first normal delta's word in source
    uint head_words;      // words ahead of the elements, copied as given, a multiple of 4
    uint unused0;         // three words up to the pairs' row, as scalars: Vulkan's uniform layout puts a uint3
    uint unused1;         // at a multiple of 16
    uint unused2;
    uint4 pairs[MORPH_MOST_PAIRS / 2]; // (target, weight's bits), two pairs a row
};

float3 delta(uint from, uint2 pair, uint v) {
    const uint at = from + (pair.x * element_count + v) * 3u;
    return asfloat(uint3(source[at], source[at + 1u], source[at + 2u]));
}

uint2 pair_at(uint k) {
    const uint4 row = pairs[k >> 1];
    return (k & 1u) != 0u ? row.zw : row.xy;
}

[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {
    const uint v = id.x;
    if (v < head_words / 4u) {
        for (uint w = v * 4u; w < v * 4u + 4u; ++w)
            morphed[out_word + w] = source[w];
    }
    if (v >= element_count)
        return;
    const uint from = head_words + v * stride_words;
    const uint to = out_word + from;
    for (uint w = 0u; w < stride_words; ++w)
        morphed[to + w] = source[from + w];
    const uint positions_from = head_words + element_count * stride_words;
    precise float3 p = asfloat(uint3(source[from + position_word], source[from + position_word + 1u],
                                     source[from + position_word + 2u]));
    for (uint k = 0u; k < pair_count; ++k) {
        const uint2 pair = pair_at(k);
        precise const float3 moved = asfloat(pair.y) * delta(positions_from, pair, v);
        p = p + moved;
    }
    morphed[to + position_word] = asuint(p.x);
    morphed[to + position_word + 1u] = asuint(p.y);
    morphed[to + position_word + 2u] = asuint(p.z);
    if (normal_word == NONE)
        return;
    precise float3 n = asfloat(uint3(source[from + normal_word], source[from + normal_word + 1u],
                                     source[from + normal_word + 2u]));
    bool moved = false;
    for (uint k = 0u; k < pair_count; ++k) {
        const uint2 pair = pair_at(k);
        const float3 d = delta(normals_from, pair, v);
        moved = moved || (asfloat(pair.y) != 0.0f && any(d != 0.0f));
        precise const float3 turned = asfloat(pair.y) * d;
        n = n + turned;
    }
    if ((flags & MORPH_NORMALIZE) != 0u && moved) {
        const float length_squared = exact_dot(n, n);
        if (length_squared > 0.0f) {
            precise const float length = sqrt(length_squared);
            n = n / length;
        }
    }
    morphed[to + normal_word] = asuint(n.x);
    morphed[to + normal_word + 1u] = asuint(n.y);
    morphed[to + normal_word + 2u] = asuint(n.z);
}
