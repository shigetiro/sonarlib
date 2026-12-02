// SPDX-License-Identifier: GPL-3.0-or-later
// The scene's skinned positions (M6 step 17l.3): each vertex of a skinned draw taken to world space by the transforms
// the present blended, as the mesh's vertex shader takes it (mesh.hlsli, MESH_SKIN), into the build's skinned
// positions, from which the draw's bottom level is built or refit. A mesh's joints, weights or terms are each vertex's
// terms here (render/ray_place.hpp, ray_skin): a joint alone is a term of weight 1, each joint of nonzero weight of a
// weighted vertex a term of that weight. A draw its frame morphed takes its terms' positions from the morphs
// (gpu_sink.cpp, run_morphs), its terms' or its vertices', as its vertex shader reads them. One more vertex past the
// mesh's is written all NaN, which the indices past its vertices name, so their triangles are never hit.
#version 460

layout(local_size_x = 64) in;

// The mesh's skin, in words: vertex_count + 1 starts, each vertex's first term and the next's; then from terms_at the
// terms, five words each: the joint, the weight, and the position the joint's transform takes.
layout(set = 0, binding = 0, std430) readonly buffer Skin {
    uint skin[];
};
// The present's transforms by handle id - 1, world from model: three rows, then its normal matrix's three
// (gpu_sink.cpp, copy_transforms), six rows each.
layout(set = 0, binding = 1, std430) readonly buffer Transforms {
    vec4 transforms[];
};
// Each skinned draw's transforms' handle ids, in its joints' order.
layout(set = 0, binding = 2, std430) readonly buffer Handles {
    uint handles[];
};
// The frame's morphed vertices or terms' rows (morph.comp), read where morph_at is not none.
layout(set = 0, binding = 3, std430) readonly buffer Morphed {
    uint morphed[];
};
layout(set = 1, binding = 0, std430) writeonly buffer Positions {
    float positions[];
};
layout(set = 2, binding = 0, std140) uniform Params {
    uint vertex_count;
    uint terms_at;
    uint handle_first;    // the draw's first handle in handles
    uint handle_count;    // at least 1
    uint out_at;          // the draw's first position's float in positions
    uint transform_count; // the handles past it name no transform
    uint morph_at;        // the draw's first morphed element's word in morphed; 0xFFFFFFFF: not morphed
    uint morph_stride;    // words from an element to the next
    uint morph_position;  // the word of an element's position in it
    uint morph_terms;     // 1: the elements are the terms, one a term; 0: the vertices
    uint unused0;
    uint unused1;
};

void main() {
    const uint v = gl_GlobalInvocationID.x;
    if (v > vertex_count)
        return;
    vec3 sum = vec3(uintBitsToFloat(0x7fc00000u));
    if (v < vertex_count) {
        sum = vec3(0.0);
        for (uint t = skin[v]; t < skin[v + 1u]; ++t) {
            const uint at = terms_at + t * 5u;
            const float weight = uintBitsToFloat(skin[at + 1u]);
            const uint h = handles[handle_first + min(skin[at], handle_count - 1u)];
            if (weight == 0.0 || h == 0u || h > transform_count)
                continue;
            vec4 p = vec4(uintBitsToFloat(skin[at + 2u]), uintBitsToFloat(skin[at + 3u]),
                          uintBitsToFloat(skin[at + 4u]), 1.0);
            if (morph_at != 0xFFFFFFFFu) {
                const uint m = morph_at + (morph_terms != 0u ? t : v) * morph_stride + morph_position;
                p.xyz = vec3(uintBitsToFloat(morphed[m]), uintBitsToFloat(morphed[m + 1u]),
                             uintBitsToFloat(morphed[m + 2u]));
            }
            const uint row = (h - 1u) * 6u;
            sum += weight * vec3(dot(transforms[row], p), dot(transforms[row + 1u], p), dot(transforms[row + 2u], p));
        }
    }
    const uint o = out_at + v * 3u;
    positions[o] = sum.x;
    positions[o + 1u] = sum.y;
    positions[o + 2u] = sum.z;
}
