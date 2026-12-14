// SPDX-License-Identifier: GPL-3.0-or-later
// Pre-convolves the 6-face surroundings atlas (surround.hlsli) into a small 3x2 linear hemispherical irradiance atlas
// (16x16 texels per face, 48x32 total). Run once per surroundings/probe update so effects_bounce.frag reads smooth
// cosine-weighted probe irradiance in a single bilinear lookup instead of integrating 96 taps per half-res pixel.
#include "fullscreen.hlsli"
#include "surround.hlsli"

cbuffer ProbeIrradiance : register(b0, space3) {
    // irradiance_face_side, inv_irradiance_face_side, temporal_blend (1 = snap),
    // sample_mip (>= 0: bounce chroma-boosted irradiance; < 0: unboosted physical irradiance at mip = -w - 1)
    float4 params;
};

Texture2D<float4> surroundings : register(t0, space2);
SamplerState surroundings_sampler : register(s0, space2);
Texture2D<float4> prev_irradiance : register(t1, space2);
SamplerState prev_irradiance_sampler : register(s1, space2);

float3 decode_srgb(float3 c) {
    const float3 x = saturate(c);
    return x * (x * (x * 0.305306011 + 0.682171111) + 0.012522878);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const float side = params.x;
    const float inv_side = params.y;
    const uint col = min(uint(v.position.x * inv_side), 2u);
    const uint row = min(uint(v.position.y * inv_side), 1u);
    const uint out_face = row * 3u + col;
    const float2 local = float2(v.position.x - float(col) * side, v.position.y - float(row) * side) * inv_side;
    const float3 bent_nw = normalize(surround_direction(out_face, local * 2.0 - 1.0));

    // Integrate over an 8x8 grid per face reading mip 4 (16x16 per face) of the face-aligned 6-mip surroundings
    // pyramid: each tap covers a full 32x32 mip-0 block with 100% area coverage, completely eliminating the
    // 51-texel-stride point-aliasing flicker when walking toward lamps and signs.
    static const float pts[8] = {0.0625, 0.1875, 0.3125, 0.4375, 0.5625, 0.6875, 0.8125, 0.9375};
    const bool physical_unboosted = params.w < 0.0;
    const float sample_mip = physical_unboosted ? (-params.w - 1.0) : params.w;
    float3 sum = float3(0.0, 0.0, 0.0);
    float total = 0.0;
    for (uint face = 0u; face < 6u; ++face) {
        const float fx = float(face % 3u);
        const float fy = float(face / 3u);
        for (int y = 0; y < 8; ++y) {
            [unroll] for (int x = 0; x < 8; ++x) {
                const float2 st = float2(pts[x], pts[y]) * 2.0 - 1.0;
                const float3 raw_d = surround_direction(face, st);
                const float inv_r2 = 1.0 / dot(raw_d, raw_d);
                const float inv_r = sqrt(inv_r2);
                const float nd = dot(raw_d, bent_nw) * inv_r;
                if (nd <= 0.0)
                    continue;
                const float2 uv = float2((fx + pts[x]) / 3.0, (fy + pts[y]) * 0.5);
                const float4 s = surroundings.SampleLevel(surroundings_sampler, uv, sample_mip);
                if (s.a > 0.0) {
                    const float w_tap = nd * inv_r2 * inv_r;
                    const float3 raw = decode_srgb(s.rgb);
                    if (physical_unboosted) {
                        sum += raw * w_tap;
                    } else {
                        const float p = max(raw.r, max(raw.g, raw.b));
                        const float l = min(raw.r, min(raw.g, raw.b));
                        const float ch = p > 1.0e-4 ? (p - l) / p : 0.0;
                        const float em = smoothstep(0.35, 0.82, p) * ch * ch;
                        sum += raw * (1.0 + 2.2 * em) * w_tap;
                    }
                    total += w_tap;
                }
            }
        }
    }
    float3 irr = total > 1.0e-5 ? sum / total : float3(0.0, 0.0, 0.0);
    const float blend = saturate(params.z);
    if (blend < 0.999) {
        const float3 prev = prev_irradiance.Load(int3(int2(v.position.xy), 0)).rgb;
        irr = lerp(prev, irr, blend);
    }
    return float4(irr, 1.0);
}
