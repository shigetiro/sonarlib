// SPDX-License-Identifier: GPL-3.0-or-later
// Fused separable depth-plane bilateral blur for both ambient occlusion (SV_Target0, rg16f) and map bounce lighting
// (SV_Target1, rgba16f): shares slope estimation and all 7 bilateral tap weights in a single pass.
// Fragment uniform buffer 0 holds Occlusion (effects.hlsli); textures: 0 occlusion half, 1 bounce half.
#include "effects.hlsli"

Texture2D<float4> occlusion_texture : register(t0, space2);
SamplerState occlusion_sampler : register(s0, space2);
Texture2D<float4> bounce_texture : register(t1, space2);
SamplerState bounce_sampler : register(s1, space2);

struct BlurOut {
    float4 occlusion : SV_Target0;
    float4 bounce : SV_Target1;
};

BlurOut main(FullscreenVertex v) {
    static const float gauss[4] = {1.0, 0.8824969, 0.6065307, 0.3246525};
    BlurOut o;
    const int2 p = int2(v.position.xy);
    const float2 co = occlusion_texture.Load(int3(p, 0)).rg;
    const float4 cb = bounce_texture.Load(int3(p, 0));
    if (co.y <= 0.0) {
        o.occlusion = float4(co, 0.0, 0.0);
        o.bounce = cb;
        return o;
    }
    const int2 pa = clamp(p + blur_step, low, high);
    const int2 pb = clamp(p - blur_step, low, high);
    const float2 sao = occlusion_texture.Load(int3(pa, 0)).rg;
    const float2 sbo = occlusion_texture.Load(int3(pb, 0)).rg;
    const float3 sab = bounce_texture.Load(int3(pa, 0)).rgb;
    const float3 sbb = bounce_texture.Load(int3(pb, 0)).rgb;
    const float wa = sao.y;
    const float wb = sbo.y;
    float slope = 0.0;
    if (wa > 0.0 && (wb <= 0.0 || abs(wa - co.y) <= abs(wb - co.y)))
        slope = wa - co.y;
    else if (wb > 0.0)
        slope = co.y - wb;
    if (wa > 0.0 && wb > 0.0 && (wa - co.y) * (wb - co.y) > 0.0 && min(abs(wa - co.y), abs(wb - co.y)) > 0.05 * co.y)
        slope = 0.0;
    const float inv_cy = 20.0 / co.y;
    float ao_sum = co.x;
    float3 b_sum = cb.rgb;
    float total = 1.0;
    if (wa > 0.0) {
        const float weight = gauss[1] * max(0.0, 1.0 - abs(wa - (co.y + slope)) * inv_cy);
        ao_sum += sao.x * weight;
        b_sum += sab * weight;
        total += weight;
    }
    if (wb > 0.0) {
        const float weight = gauss[1] * max(0.0, 1.0 - abs(wb - (co.y - slope)) * inv_cy);
        ao_sum += sbo.x * weight;
        b_sum += sbb * weight;
        total += weight;
    }
    [unroll] for (int k = 2; k <= 3; ++k) {
        const int2 pp = clamp(p + k * blur_step, low, high);
        const float2 spo = occlusion_texture.Load(int3(pp, 0)).rg;
        if (spo.y > 0.0) {
            const float weight = gauss[k] * max(0.0, 1.0 - abs(spo.y - (co.y + float(k) * slope)) * inv_cy);
            ao_sum += spo.x * weight;
            b_sum += bounce_texture.Load(int3(pp, 0)).rgb * weight;
            total += weight;
        }
        const int2 pm = clamp(p - k * blur_step, low, high);
        const float2 smo = occlusion_texture.Load(int3(pm, 0)).rg;
        if (smo.y > 0.0) {
            const float weight = gauss[k] * max(0.0, 1.0 - abs(smo.y - (co.y - float(k) * slope)) * inv_cy);
            ao_sum += smo.x * weight;
            b_sum += bounce_texture.Load(int3(pm, 0)).rgb * weight;
            total += weight;
        }
    }
    const float inv_total = 1.0 / total;
    o.occlusion = float4(ao_sum * inv_total, co.y, 0.0, 0.0);
    o.bounce = float4(b_sum * inv_total, cb.a);
    return o;
}
