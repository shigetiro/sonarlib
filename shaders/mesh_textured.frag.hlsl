// The fragment shader of a textured mesh draw: the vertex color times the draw's color times the sample of
// fragment texture 0 at the vertex's texture coordinates, discarded below the material's alpha cutoff. Fragment
// uniform buffer 0 holds the color, the cutoff, the sampler's level bias, which the shader applies because not
// every backend's sampler can, how the texture's channels map to the sample's, and the target's samples.
// MESH_MOTION, MESH_DEPTH_COLOR and MESH_COVERAGE also write motion, depth and the samples the cutoff covers
// (targets.hlsli).
#include "targets.hlsli"

cbuffer Draw : register(b0, space3) {
    float4 color;
    float alpha_cutoff; // 0: keeps every fragment
    float lod_bias;
    uint swizzle; // 0: r, g, b, a; 1: r, r, r, r (one channel); 2: r, r, r, g (two channels)
    uint samples; // the target's samples a pixel
};

Texture2D<float4> texture0 : register(t0, space2);
SamplerState sampler0 : register(s0, space2);

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
    [[vk::location(1)]] float2 uv : TEXCOORD1;
    MOTION_VARYINGS
};

float4 shade(Input input) {
    float4 texel = texture0.SampleBias(sampler0, input.uv, lod_bias);
    if (swizzle == 1u)
        texel = texel.rrrr;
    else if (swizzle == 2u)
        texel = texel.rrrg;
    const float4 result = input.color * color * texel;
#ifndef MESH_COVERAGE
    if (result.a < alpha_cutoff)
        discard;
#endif
    return result;
}

#ifdef MESH_TARGETS
TargetOutput main(Input input) {
    TargetOutput output;
    output.color = shade(input);
    WRITE_COVERAGE(output, alpha_cutoff, samples, input.position.xy);
    WRITE_MOTION(output, input);
    WRITE_DEPTH_COLOR(output, input.position.z);
    return output;
}
#else
float4 main(Input input) : SV_Target0 {
    return shade(input);
}
#endif
