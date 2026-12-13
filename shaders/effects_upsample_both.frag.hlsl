// SPDX-License-Identifier: GPL-3.0-or-later
// Fused full-res depth-plane bilateral upsample for both ambient occlusion (SV_Target0) and map bounce lighting
// (SV_Target1): reads main depth, cover, and scene color once and shares the 4-tap bilateral weights and plane test.
// Fragment uniform buffer 0 holds Occlusion (effects.hlsli); textures: 0 main depth, 1 blurred occlusion,
// 2 blurred bounce, 3 cover, 4 main scene color.
#include "effects.hlsli"
#include "effects_plane.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);
Texture2D<float4> occlusion_texture : register(t1, space2);
SamplerState occlusion_sampler : register(s1, space2);
Texture2D<float4> bounce_texture : register(t2, space2);
SamplerState bounce_sampler : register(s2, space2);
Texture2D<float4> cover_texture : register(t3, space2);
SamplerState cover_sampler : register(s3, space2);
Texture2D<float4> color_texture : register(t4, space2);
SamplerState color_sampler : register(s4, space2);

struct UpsampleOut {
    float4 occlusion : SV_Target0;
    float4 bounce : SV_Target1;
};

float3 decode_srgb(float3 c) {
    const float3 x = saturate(c);
    return x * (x * (x * 0.305306011 + 0.682171111) + 0.012522878);
}

float3 multi_bounce_ao(float ao, float3 srgb_color) {
    const float a0 = saturate(ao);
    // Exact non-negative sRGB decode avoids black-crush below 0.041.
    const float vis = a0 * (a0 * (a0 * 0.305306011 + 0.682171111) + 0.012522878);
    const float3 albedo = decode_srgb(srgb_color);
    const float3 a = 2.0404 * albedo - 0.3324;
    const float3 b = -4.7951 * albedo + 0.6417;
    const float3 c = 2.7552 * albedo + 0.6903;
    const float3 mb = saturate(max(vis.xxx, ((vis * a + b) * vis + c) * vis));
    const float3 s1 = sqrt(mb);
    const float3 s2 = sqrt(s1);
    return saturate(0.9550 * s1 + 0.0955 * s2 - 0.0505 * mb);
}

UpsampleOut main(FullscreenVertex v) {
    UpsampleOut o;
    const int2 px = int2(v.position.xy);
    const float w = min(w_of(depth_texture.Load(int3(px, 0)).r) * w_unit, 65000.0);
    if (w <= 0.0) {
        o.occlusion = float4(1.0, 1.0, 1.0, 1.0);
        o.bounce = float4(0.0, 0.0, 0.0, 0.0);
        return o;
    }
    const float inv_w = 1.0 / w;
    const float2 h = (v.position.xy - origin) * ratio - 0.5;
    const int2 first = int2(floor(h));
    const float2 f = h - float2(first);
    float ao_sum = 0.0, total = 0.0;
    float3 b_sum = float3(0.0, 0.0, 0.0);
    float4 wy = float4(0.0, 0.0, 0.0, 0.0);
    float4 a = float4(1.0, 1.0, 1.0, 1.0);
    float3 b[4];
    bool apart = false;
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 off = int2(i & 1, i >> 1);
        const int2 tc = clamp(first + off, low, high);
        const float2 so = occlusion_texture.Load(int3(tc, 0)).rg;
        const float3 sb = bounce_texture.Load(int3(tc, 0)).rgb;
        wy[i] = so.y;
        b[i] = sb;
        const float rel = abs(so.y - w) * inv_w;
        if (so.y > 0.0) {
            const float bilinear = (off.x != 0 ? f.x : 1.0 - f.x) * (off.y != 0 ? f.y : 1.0 - f.y);
            const float weight = bilinear * (1.001 - smoothstep(0.05, 0.1, rel));
            ao_sum += lerp(so.x, 1.0, smoothstep(0.05, 0.1, (w - so.y) * inv_w)) * weight;
            b_sum += sb * weight;
            total += weight;
            a[i] = so.x;
        }
        apart = apart || rel > 0.05;
    }
    float ao = total < 1.0e-6 ? 1.0 : ao_sum / total;
    float3 irr = total < 1.0e-6 ? float3(0.0, 0.0, 0.0) : b_sum / total;
    if (apart) {
        const float4 r = float4(wy.x > 0.0 ? 1.0 / wy.x : 0.0, wy.y > 0.0 ? 1.0 / wy.y : 0.0,
                                wy.z > 0.0 ? 1.0 / wy.z : 0.0, wy.w > 0.0 ? 1.0 / wy.w : 0.0);
        const float before_x = occlusion_texture.Load(int3(clamp(first + int2(-1, 0), low, high), 0)).g;
        const float before_y = occlusion_texture.Load(int3(clamp(first + int2(0, -1), low, high), 0)).g;
        if (on_plane(r, before_x > 0.0 ? 1.0 / before_x : 0.0, before_y > 0.0 ? 1.0 / before_y : 0.0, f, inv_w)) {
            ao = lerp(lerp(a.x, a.y, f.x), lerp(a.z, a.w, f.x), f.y);
            irr = lerp(lerp(b[0], b[1], f.x), lerp(b[2], b[3], f.x), f.y);
        }
    }
    bool need_ao = ao < 1.0;
    bool need_bounce = !all(irr <= 1.0e-5);
    if (mode == 1u && (need_ao || need_bounce)) {
        const float2 cover = cover_texture.Load(int3(px, 0)).rg;
        if (cover.x > 0.0) {
            const float layer = min(w_of(1.0 - cover.x) * w_unit, 65000.0);
            const float reach = 1.457 * radius * w / abs(focal.y);
            const float fade_c = saturate(cover.y) * smoothstep(0.1 * reach, 0.3 * reach, w - layer);
            if (need_ao) {
                if (cover.y <= 0.0 && abs(layer - w) <= 0.01 * w)
                    ao = 1.0;
                else
                    ao = lerp(ao, 1.0, fade_c);
            }
            if (need_bounce && cover.y > 0.0)
                irr *= 1.0 - fade_c;
        }
    }
    need_ao = ao < 0.9999;
    need_bounce = !all(irr <= 1.0e-5);
    if (!need_ao && !need_bounce) {
        o.occlusion = float4(1.0, 1.0, 1.0, 1.0);
        o.bounce = float4(0.0, 0.0, 0.0, 1.0);
        return o;
    }
    const float3 raw_srgb = color_texture.Load(int3(px, 0)).rgb;
    const float3 ao_rgb = need_ao ? multi_bounce_ao(ao, raw_srgb) : float3(1.0, 1.0, 1.0);
    o.occlusion = float4(ao_rgb, 1.0);
    if (need_bounce) {
        // Compute the sRGB bounce delta against the post-AO surface color (matching composite order: AO multiply, then
        // bounce add) so dark crevices receive true linear indirect fill instead of losing 2-3x energy.
        const float3 srgb = saturate(raw_srgb * ao_rgb);
        const float3 scene_lin = decode_srgb(srgb);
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
        o.bounce = float4(saturate(delta + dither * d_mask), 1.0);
    } else {
        o.bounce = float4(0.0, 0.0, 0.0, 1.0);
    }
    return o;
}
