// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's update of the kept surroundings (17k.5; reflections.hpp, SurroundUniforms; surround.hlsli), drawn
// with fullscreen.vert over every texel of their faces into a texture of their own: each texel's direction from the
// new center, the kept camera's. Where the kept scene shows that direction, what it shows there and its distance, 0
// where it drew nothing; elsewhere, where the surroundings before it are read, the point they held that lies the
// same way from the new center, found by its distance: the point the old surroundings hold in the direction of a
// guess from the old center, then the guess its distance from the new one, three times over, which settles on the
// point while the center moves a small share of its distance; the texel as it was where the center did not move;
// else 0.
// Fragment uniform buffer 0 holds the block. Textures: 0 the kept color, read linearly; 1 the kept w, by its texels,
// 0 where nothing was drawn; 2 the surroundings before it, read linearly.
#include "fullscreen.hlsli"
#include "surround.hlsli"

cbuffer Surround : register(b0, space3) {
    float4 kept_x; // the kept clip's x for a point in the world less the new center: xyz times a direction, w the
                   // center's own
    float4 kept_y; // and its y
    float4 kept_w; // and its w
    float4 screen; // (sx, ox, sy, oy): u = x / w sx + ox and v = y / w sy + oy
    float4 limit;  // u and v low, then high, of the kept part drawn
    float4 moved;  // the new center less the old, then 1 where the surroundings before it are read
    float4 side;   // a face's texels, their inverse, the farthest distance kept, 0
};

Texture2D<float4> kept_color : register(t0, space2);
SamplerState kept_color_sampler : register(s0, space2);
Texture2D<float4> kept_w_texture : register(t1, space2);
SamplerState kept_w_sampler : register(s1, space2);
Texture2D<float4> before : register(t2, space2);
SamplerState before_sampler : register(s2, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 p = v.position.xy;
    const float2 cell = floor(p * side.y);
    const uint face = uint(cell.y) * 3u + uint(cell.x);
    const float2 st = (p * side.y - cell) * 2.0 - 1.0;
    const float3 d = normalize(surround_direction(face, st));
    // The kept view, the center at c0 and the direction's point at t at c0 + t dc in its clip.
    const float3 c0 = float3(kept_x.w, kept_y.w, kept_w.w);
    const float3 dc = float3(dot(kept_x.xyz, d), dot(kept_y.xyz, d), dot(kept_w.xyz, d));
    if (dc.z > 1e-6) {
        const float2 at = float2(dc.x / dc.z * screen.x + screen.y, dc.y / dc.z * screen.z + screen.w);
        if (all(at >= limit.xy) && all(at <= limit.zw)) {
            const float scene = kept_w_texture.SampleLevel(kept_w_sampler, at, 0.0).r;
            const float t = (scene - c0.z) / dc.z;
            if (!(scene > 0.0) || !(t > 0.0))
                return 0.0;
            return float4(kept_color.SampleLevel(kept_color_sampler, at, 0.0).rgb, min(t, side.z));
        }
    }
    if (!(moved.w > 0.0))
        return 0.0;
    if (all(moved.xyz == 0.0))
        return before.Load(int3(int2(p), 0));
    float4 seen = before.SampleLevel(before_sampler, surround_place(d, side.x), 0.0);
    float s = seen.a;
    [unroll] for (uint i = 0; i < 3u; ++i) {
        if (!(s > 0.0))
            return 0.0;
        // The guess from the old center, what the old surroundings hold that way, and its distance from the new.
        const float3 q = normalize(moved.xyz + d * s);
        seen = before.SampleLevel(before_sampler, surround_place(q, side.x), 0.0);
        s = seen.a > 0.0 ? length(q * seen.a - moved.xyz) : 0.0;
    }
    return s > 0.0 ? float4(seen.rgb, min(s, side.z)) : 0.0;
}
