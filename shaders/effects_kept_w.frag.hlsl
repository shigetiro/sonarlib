// SPDX-License-Identifier: GPL-3.0-or-later
// The kept scene's w, drawn with fullscreen.vert into the top-left of a half-size r32_float texture: each texel the w
// of the main depth's pixel under its center, which the screen reflections' march reads. Fragment uniform buffer 0
// holds the pass (effect_chain.cpp, KeptWUniforms); fragment texture 0 is the main depth, or its resolved color, read
// by its texels. A pixel at the far plane, 0.
#include "fullscreen.hlsli"

cbuffer KeptW : register(b0, space3) {
    float2 origin; // a texel p reads the depth at origin + p * ratio
    float2 ratio;
    int2 low; // the pixels read, clamped to these
    int2 high;
    float numerator; // w = numerator / (ndc * p32 - p22)
    float p32;
    float p22;
    float min_depth; // ndc = (depth - min_depth) * depth_scale
    float depth_scale;
    float pad0; // to whole 16 bytes, as a constant buffer packs
    float pad1;
    float pad2;
};

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);

// The w of a depth; 0 at the far plane and past it.
float w_of(float depth) {
    const float ndc = (depth - min_depth) * depth_scale;
    if (!(ndc < 1.0))
        return 0.0;
    const float w = numerator / (ndc * p32 - p22);
    return w > 0.0 && w < 3.0e38 ? w : 0.0;
}

float4 main(FullscreenVertex v) : SV_Target0 {
    // Center the 2x2 depth sample cleanly on the same footprint history_.color blits from, avoiding a +0.5px shift.
    const float2 c = origin + v.position.xy * ratio - 0.5;
    const int2 p0 = clamp(int2(floor(c)), low, high);
    const int2 p1 = clamp(p0 + int2(1, 0), low, high);
    const int2 p2 = clamp(p0 + int2(0, 1), low, high);
    const int2 p3 = clamp(p0 + int2(1, 1), low, high);
    const float w0 = w_of(depth_texture.Load(int3(p0, 0)).r);
    const float w1 = w_of(depth_texture.Load(int3(p1, 0)).r);
    const float w2 = w_of(depth_texture.Load(int3(p2, 0)).r);
    const float w3 = w_of(depth_texture.Load(int3(p3, 0)).r);
    float nearest = 3.0e38;
    if (w0 > 0.0) nearest = min(nearest, w0);
    if (w1 > 0.0) nearest = min(nearest, w1);
    if (w2 > 0.0) nearest = min(nearest, w2);
    if (w3 > 0.0) nearest = min(nearest, w3);
    if (nearest >= 3.0e38)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float lim = nearest * 1.06;
    float sum = 0.0, cnt = 0.0;
    if (w0 > 0.0 && w0 <= lim) { sum += w0; cnt += 1.0; }
    if (w1 > 0.0 && w1 <= lim) { sum += w1; cnt += 1.0; }
    if (w2 > 0.0 && w2 <= lim) { sum += w2; cnt += 1.0; }
    if (w3 > 0.0 && w3 <= lim) { sum += w3; cnt += 1.0; }
    return float4(cnt > 0.0 ? sum / cnt : nearest, 0.0, 0.0, 0.0);
}
