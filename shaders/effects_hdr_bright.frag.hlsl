// SPDX-License-Identifier: GPL-3.0-or-later
// First downsample of the energy-conserving effect bloom (Stage 3, Proposal A): 13-tap Jimenez downsample with Karis
// anti-firefly weighting directly on linear HDR effects_hdr_.rgb (no threshold-and-add).
#include "fullscreen.hlsli"

cbuffer Pass : register(b0, space3) {
    float2 origin;
    float2 ratio;
    float2 low;
    float2 high;
    float2 texel;
    float2 pad;
};

Texture2D<float4> effects_hdr : register(t0, space2);
SamplerState effects_sampler : register(s0, space2);

float3 hdr_tap(float2 p) {
    const float2 uv = clamp(p, low, high) * texel;
    return max(effects_hdr.SampleLevel(effects_sampler, uv, 0.0).rgb, float3(0.0, 0.0, 0.0));
}

float karis_weight(float3 box) {
    const float luma = dot(box, float3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + luma);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 s = origin + v.position.xy * ratio;
    const float2 d = ratio * 0.5;
    const float2 h = ratio * 0.25;

    const float3 a = hdr_tap(s + float2(-d.x, -d.y));
    const float3 b = hdr_tap(s + float2(0.0, -d.y));
    const float3 c = hdr_tap(s + float2(d.x, -d.y));
    const float3 l = hdr_tap(s + float2(-d.x, 0.0));
    const float3 e = hdr_tap(s);
    const float3 r = hdr_tap(s + float2(d.x, 0.0));
    const float3 g = hdr_tap(s + float2(-d.x, d.y));
    const float3 o = hdr_tap(s + float2(0.0, d.y));
    const float3 i = hdr_tap(s + float2(d.x, d.y));
    const float3 j = hdr_tap(s + float2(-h.x, -h.y));
    const float3 k = hdr_tap(s + float2(h.x, -h.y));
    const float3 m = hdr_tap(s + float2(-h.x, h.y));
    const float3 n = hdr_tap(s + float2(h.x, h.y));

    const float3 b0 = (j + k + m + n) * 0.25;
    const float3 b1 = (a + b + l + e) * 0.25;
    const float3 b2 = (b + c + e + r) * 0.25;
    const float3 b3 = (l + e + g + o) * 0.25;
    const float3 b4 = (e + r + o + i) * 0.25;

    const float w0 = 0.5 * karis_weight(b0);
    const float w1 = 0.125 * karis_weight(b1);
    const float w2 = 0.125 * karis_weight(b2);
    const float w3 = 0.125 * karis_weight(b3);
    const float w4 = 0.125 * karis_weight(b4);
    const float total = max(w0 + w1 + w2 + w3 + w4, 1.0e-6);

    return float4((b0 * w0 + b1 * w1 + b2 * w2 + b3 * w3 + b4 * w4) / total, 1.0);
}
