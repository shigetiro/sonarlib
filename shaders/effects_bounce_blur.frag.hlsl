// SPDX-License-Identifier: GPL-3.0-or-later
// Separable joint depth-plane + normal-aware bilateral blur for map bounce lighting (7 Gaussian taps, sigma 2, along
// blur_step). Stopping on surface normal discontinuities prevents distant glowing counters, signs, and neon strips
// from bleeding blurry halos across perpendicular pillars and walls.
// Fragment uniform buffer 0 holds Occlusion (effects.hlsli); fragment texture 0 holds (bounce_r, bounce_g, bounce_b,
// w), texture 1 holds half-res view-space normals (effects_normal_half.frag).
#include "effects.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);
Texture2D<float4> normal_texture : register(t1, space2);
SamplerState normal_sampler : register(s1, space2);

float normal_weight(float3 nc, bool has_nc, int2 q) {
    if (!has_nc)
        return 1.0;
    const float4 ns = normal_texture.Load(int3(q, 0));
    if (ns.a <= 0.5)
        return 1.0;
    const float nd = saturate(dot(nc, normalize(ns.xyz * 2.0 - 1.0)));
    const float nd2 = nd * nd;
    return nd2 * nd2 * nd2;
}

float4 main(FullscreenVertex v) : SV_Target0 {
    static const float gauss[4] = {1.0, 0.8824969, 0.6065307, 0.3246525};
    const int2 p = int2(v.position.xy);
    const float4 c = source_texture.Load(int3(p, 0));
    if (c.a <= 0.0)
        return c;
    const float4 nc_raw = normal_texture.Load(int3(p, 0));
    const bool has_nc = nc_raw.a > 0.5;
    const float3 nc = has_nc ? normalize(nc_raw.xyz * 2.0 - 1.0) : float3(0.0, 0.0, 1.0);
    const int2 pa = clamp(p + blur_step, low, high);
    const int2 pb = clamp(p - blur_step, low, high);
    const float4 sa = source_texture.Load(int3(pa, 0));
    const float4 sb = source_texture.Load(int3(pb, 0));
    const float wa = sa.a;
    const float wb = sb.a;
    float slope = 0.0;
    if (wa > 0.0 && (wb <= 0.0 || abs(wa - c.a) <= abs(wb - c.a)))
        slope = wa - c.a;
    else if (wb > 0.0)
        slope = c.a - wb;
    if (wa > 0.0 && wb > 0.0 && (wa - c.a) * (wb - c.a) > 0.0 && min(abs(wa - c.a), abs(wb - c.a)) > 0.05 * c.a)
        slope = 0.0;
    const float inv_ca = 20.0 / c.a;
    float3 sum = c.rgb;
    float total = 1.0;
    if (wa > 0.0) {
        const float dw = max(0.0, 1.0 - abs(wa - (c.a + slope)) * inv_ca);
        if (dw > 0.0) {
            const float weight = gauss[1] * dw * normal_weight(nc, has_nc, pa);
            sum += sa.rgb * weight;
            total += weight;
        }
    }
    if (wb > 0.0) {
        const float dw = max(0.0, 1.0 - abs(wb - (c.a - slope)) * inv_ca);
        if (dw > 0.0) {
            const float weight = gauss[1] * dw * normal_weight(nc, has_nc, pb);
            sum += sb.rgb * weight;
            total += weight;
        }
    }
    [unroll] for (int k = 2; k <= 3; ++k) {
        const int2 pp = clamp(p + k * blur_step, low, high);
        const float4 sp = source_texture.Load(int3(pp, 0));
        if (sp.a > 0.0) {
            const float dw = max(0.0, 1.0 - abs(sp.a - (c.a + float(k) * slope)) * inv_ca);
            if (dw > 0.0) {
                const float weight = gauss[k] * dw * normal_weight(nc, has_nc, pp);
                sum += sp.rgb * weight;
                total += weight;
            }
        }
        const int2 pm = clamp(p - k * blur_step, low, high);
        const float4 sm = source_texture.Load(int3(pm, 0));
        if (sm.a > 0.0) {
            const float dw = max(0.0, 1.0 - abs(sm.a - (c.a - float(k) * slope)) * inv_ca);
            if (dw > 0.0) {
                const float weight = gauss[k] * dw * normal_weight(nc, has_nc, pm);
                sum += sm.rgb * weight;
                total += weight;
            }
        }
    }
    return float4(total > 1.0e-6 ? sum / total : c.rgb, c.a);
}
