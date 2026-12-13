// SPDX-License-Identifier: GPL-3.0-or-later
// Shared half-res plane-aware view-space normal from the half-res w texture (effects_occlusion_depth.frag), drawn
// with fullscreen.vert into an rgba8_unorm texture (xyz = normal * 0.5 + 0.5, a = 1 on geometry, 0 at the far plane).
// Both ambient occlusion (effects_occlusion.frag) and bounce lighting (effects_bounce.frag) sample this texture and
// its mip chain instead of recomputing plane-aware tangents per pass or per SSGI emitter step.
// Fragment uniform buffer 0 holds Occlusion (effects.hlsli); fragment texture 0 is the half-res w texture.
#include "effects.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float w_at(int2 q) { return source_texture.Load(int3(q, 0)).r; }

float2 pixel_of(int2 q) { return clamp(origin + (float2(q) + 0.5) * ratio, float2(low) + 0.5, float2(high) + 0.5); }

float3 side(int2 q, int2 axis, float3 c, float w) {
    const int2 a = clamp(q + axis, int2(0, 0), half_high);
    const int2 b = clamp(q - axis, int2(0, 0), half_high);
    const float wa = w_at(a);
    const float wb = w_at(b);
    const bool has_a = wa > 0.0 && any(a != q);
    const bool has_b = wb > 0.0 && any(b != q);
    // Prefer smooth centered differences whenever both neighbors lie on the same plane in 1/w space so sloping floors
    // and walls stay rock-steady instead of flipping left/right as |dw|/w crosses 5% during forward movement.
    if (has_a && has_b && abs(w / wa + w / wb - 2.0) <= 0.05)
        return 0.5 * (view_position(pixel_of(a), wa) - view_position(pixel_of(b), wb));
    const bool use_a = has_a && abs(wa - w) <= 0.05 * w;
    const bool use_b = has_b && abs(wb - w) <= 0.05 * w;
    if (use_a && (!use_b || abs(wa - w) <= abs(wb - w)))
        return view_position(pixel_of(a), wa) - c;
    if (use_b)
        return c - view_position(pixel_of(b), wb);
    if (has_a) {
        const int2 a2 = clamp(q + 2 * axis, int2(0, 0), half_high);
        const float wa2 = w_at(a2);
        if (wa2 > 0.0 && any(a2 != a) && abs(w / wa2 - 2.0 * w / wa + 1.0) <= 0.05)
            return view_position(pixel_of(a), wa) - c;
    }
    if (has_b) {
        const int2 b2 = clamp(q - 2 * axis, int2(0, 0), half_high);
        const float wb2 = w_at(b2);
        if (wb2 > 0.0 && any(b2 != b) && abs(w / wb2 - 2.0 * w / wb + 1.0) <= 0.05)
            return c - view_position(pixel_of(b), wb);
    }
    return float3(0.0, 0.0, 0.0);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 q = int2(v.position.xy);
    const float w = w_at(q);
    if (w <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 pc = pixel_of(q);
    const float3 c0 = view_position(pc, w);
    float3 n = cross(side(q, int2(1, 0), c0, w), side(q, int2(0, 1), c0, w));
    const float nn = dot(n, n);
    n = nn > 1.0e-20 ? n * rsqrt(nn) : -normalize(c0);
    if (dot(n, c0) > 0.0)
        n = -n;
    return float4(n * 0.5 + 0.5, 1.0);
}
