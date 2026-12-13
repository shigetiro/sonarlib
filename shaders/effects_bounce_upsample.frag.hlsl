// SPDX-License-Identifier: GPL-3.0-or-later
// Full-res depth-plane bilateral upsample and albedo modulation for map bounce lighting: outputs the linear-space
// indirect lighting delta in display sRGB so the main pass adds it directly (ONE + ONE) with exact gamma.
// Fragment uniform buffer 0 holds Occlusion (effects.hlsli); textures: 0 main depth, 1 blurred bounce, 2 cover,
// 3 main scene color.
#include "effects.hlsli"
#include "effects_plane.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);
Texture2D<float4> bounce_texture : register(t1, space2);
SamplerState bounce_sampler : register(s1, space2);
Texture2D<float4> cover_texture : register(t2, space2);
SamplerState cover_sampler : register(s2, space2);
Texture2D<float4> color_texture : register(t3, space2);
SamplerState color_sampler : register(s3, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float w = min(w_of(depth_texture.Load(int3(int2(v.position.xy), 0)).r) * w_unit, 65000.0);
    if (w <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 h = (v.position.xy - origin) * ratio - 0.5;
    const int2 first = int2(floor(h));
    const float2 f = h - float2(first);
    const float inv_w = 1.0 / w;
    float3 sum = float3(0.0, 0.0, 0.0);
    float total = 0.0;
    float4 a = float4(0.0, 0.0, 0.0, 0.0);
    float3 b[4];
    bool apart = false;
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 o = int2(i & 1, i >> 1);
        const float4 s = bounce_texture.Load(int3(clamp(first + o, low, high), 0));
        b[i] = s.rgb;
        a[i] = s.a;
        const float rel = abs(s.a - w) * inv_w;
        if (s.a > 0.0) {
            const float bilinear = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y);
            const float weight = bilinear * (1.001 - smoothstep(0.05, 0.1, rel));
            sum += s.rgb * weight;
            total += weight;
        }
        apart = apart || rel > 0.05;
    }
    float3 irr = total < 1.0e-6 ? float3(0.0, 0.0, 0.0) : sum / total;
    if (apart) {
        const float4 r = float4(a.x > 0.0 ? 1.0 / a.x : 0.0, a.y > 0.0 ? 1.0 / a.y : 0.0, a.z > 0.0 ? 1.0 / a.z : 0.0,
                                a.w > 0.0 ? 1.0 / a.w : 0.0);
        const float before_x = bounce_texture.Load(int3(clamp(first + int2(-1, 0), low, high), 0)).a;
        const float before_y = bounce_texture.Load(int3(clamp(first + int2(0, -1), low, high), 0)).a;
        if (on_plane(r, before_x > 0.0 ? 1.0 / before_x : 0.0, before_y > 0.0 ? 1.0 / before_y : 0.0, f, inv_w))
            irr = lerp(lerp(b[0], b[1], f.x), lerp(b[2], b[3], f.x), f.y);
    }
    if (all(irr <= 1.0e-5))
        return float4(0.0, 0.0, 0.0, 1.0);
    if (mode == 1u) {
        const float2 cover = cover_texture.Load(int3(int2(v.position.xy), 0)).rg;
        if (cover.x > 0.0 && cover.y > 0.0) {
            const float layer = min(w_of(1.0 - cover.x) * w_unit, 65000.0);
            const float reach = 1.457 * radius * w / abs(focal.y);
            irr *= 1.0 - saturate(cover.y) * smoothstep(0.1 * reach, 0.3 * reach, w - layer);
        }
    }
    const float3 srgb = saturate(color_texture.Load(int3(int2(v.position.xy), 0)).rgb);
    const float3 scene_lin = srgb * (srgb * (srgb * 0.305306011 + 0.682171111) + 0.012522878);
    const float scene_luma = dot(scene_lin, float3(0.2126, 0.7152, 0.0722));
    const float scene_peak = max(scene_lin.r, max(scene_lin.g, scene_lin.b));
    // Peak-normalized chromaticity prevents low-luminance saturated blues from amplifying by 1/0.0722.
    const float3 chroma = scene_lin / max(scene_peak, 1.0e-4);
    const float target_refl = clamp(0.16 + 0.62 * sqrt(max(scene_peak, 0.0)), 0.16, 0.78);
    const float3 albedo = min(chroma * target_refl, 0.82) * smoothstep(0.001, 0.015, scene_peak);
    const float highlight_guard = 1.0 / (1.0 + 2.4 * scene_luma);
    const float3 added_lin = max(irr, 0.0) * albedo * highlight_guard;
    const float3 lin_out = max(scene_lin + added_lin, 0.0);
    const float3 s1 = sqrt(lin_out);
    const float3 s2 = sqrt(s1);
    const float3 poly = 0.79914425 * s1 + 0.32770534 * s2 - 0.04363116 * lin_out - 0.08341812;
    const float3 lit_srgb = float3(lin_out.x <= 0.0031308 ? lin_out.x * 12.92 : poly.x,
                                   lin_out.y <= 0.0031308 ? lin_out.y * 12.92 : poly.y,
                                   lin_out.z <= 0.0031308 ? lin_out.z * 12.92 : poly.z);
    const float n1 = frac(52.9829189 * frac(dot(v.position.xy, float2(0.06711056, 0.00583715))));
    const float n2 = frac(52.9829189 * frac(dot(v.position.xy + float2(17.0, 31.0), float2(0.06711056, 0.00583715))));
    const float dither = (n1 + n2 - 1.0) * (0.5 / 255.0);
    const float3 delta = max(lit_srgb - srgb, 0.0);
    const float d_mask = smoothstep(0.001, 0.012, max(delta.r, max(delta.g, delta.b)));
    return float4(saturate(delta + dither * d_mask), 1.0);
}
