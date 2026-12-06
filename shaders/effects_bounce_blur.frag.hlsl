// SPDX-License-Identifier: GPL-3.0-or-later
// Separable depth-plane bilateral blur for map bounce lighting (7 Gaussian taps, sigma 2, along blur_step).
// Fragment uniform buffer 0 holds Occlusion (effects.hlsli); fragment texture 0 holds (bounce_r, bounce_g, bounce_b,
// w).
#include "effects.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    static const float gauss[4] = {1.0, 0.8824969, 0.6065307, 0.3246525};
    const int2 p = int2(v.position.xy);
    const float4 c = source_texture.Load(int3(p, 0));
    if (c.a <= 0.0)
        return c;
    const float wa = source_texture.Load(int3(clamp(p + blur_step, low, high), 0)).a;
    const float wb = source_texture.Load(int3(clamp(p - blur_step, low, high), 0)).a;
    float slope = 0.0;
    if (wa > 0.0 && (wb <= 0.0 || abs(wa - c.a) <= abs(wb - c.a)))
        slope = wa - c.a;
    else if (wb > 0.0)
        slope = c.a - wb;
    if (wa > 0.0 && wb > 0.0 && (wa - c.a) * (wb - c.a) > 0.0 && min(abs(wa - c.a), abs(wb - c.a)) > 0.05 * c.a)
        slope = 0.0;
    float3 sum = float3(0.0, 0.0, 0.0);
    float total = 0.0;
    [unroll] for (int k = -3; k <= 3; ++k) {
        const float4 s = source_texture.Load(int3(clamp(p + k * blur_step, low, high), 0));
        if (s.a > 0.0) {
            const float weight = gauss[abs(k)] * max(0.0, 1.0 - abs(s.a - (c.a + float(k) * slope)) * 20.0 / c.a);
            sum += s.rgb * weight;
            total += weight;
        }
    }
    return float4(total > 1.0e-6 ? sum / total : c.rgb, c.a);
}
