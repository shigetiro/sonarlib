// SPDX-License-Identifier: GPL-3.0-or-later
// The fragment shader of a mesh draw: the vertex color times the draw's color, discarded below the material's alpha
// cutoff. The draw's fragment block in fragment storage buffer 0, the present's records (mesh.hlsli), at the row
// location 12 names, holds both, and the target's samples. MESH_MOTION, MESH_DEPTH_COLOR and MESH_COVERAGE also write
// motion, depth and the samples the cutoff covers (targets.hlsli).
#include "targets.hlsli"

ByteAddressBuffer records : register(t0, space2);

// The draw's fragment block (gpu_sink.cpp, DrawUniforms): the color, then the cutoff, two values mesh_textured.frag
// reads, and the samples.
static float4 color;
static float alpha_cutoff; // 0: keeps every fragment
static uint samples;       // the target's samples a pixel

void load_draw(uint row) {
    color = asfloat(records.Load4(row * 16u));
    const uint4 values = records.Load4(row * 16u + 16u);
    alpha_cutoff = asfloat(values.x);
    samples = values.w;
}

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
    MOTION_VARYINGS
    [[vk::location(12)]] nointerpolation uint fragment : TEXCOORD12; // the draw's fragment block's row
};

float4 shade(Input input) {
    const float4 result = input.color * color;
#ifndef MESH_COVERAGE
    if (result.a < alpha_cutoff)
        discard;
#endif
    return result;
}

#ifdef MESH_TARGETS
TargetOutput main(Input input) {
    load_draw(input.fragment);
    TargetOutput output;
    output.color = shade(input);
    WRITE_COVERAGE(output, alpha_cutoff, samples, input.position.xy);
    WRITE_MOTION(output, input);
    WRITE_DEPTH_COLOR(output, input.position.z);
    return output;
}
#else
float4 main(Input input) : SV_Target0 {
    load_draw(input.fragment);
    return shade(input);
}
#endif
