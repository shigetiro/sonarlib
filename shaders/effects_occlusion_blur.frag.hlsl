// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's ambient occlusion's blur, drawn with fullscreen.vert into the top-left of a half-size texture, once
// across and once down: 7 Gaussian taps (sigma 2) along blur_step, each weighted down as its w strays from the plane
// through the texel along the axis, so edges stay sharp. Fragment uniform buffer 0 holds the occlusion (effects.hlsli);
// fragment texture 0 is the estimator's or the first blur's, read by its texels. A texel at the far plane is kept.
#include "effects.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    static const float gauss[4] = {1.0, 0.8824969, 0.6065307, 0.3246525};
    const int2 p = int2(v.position.xy);
    const float2 c = source_texture.Load(int3(p, 0)).rg;
    if (c.y <= 0.0)
        return float4(c, 0.0, 0.0);
    // The plane's slope along the axis, from the neighbor whose w is nearer. A texel both of whose neighbors lie past a
    // twentieth of its w on the same side, as one of a wall caught between a character's collar and shoulder, keeps its
    // plane flat: sloped to one of them, the plane ran through it, that texel's darkening came in at full weight, and
    // the wall darkened and cleared as the character swayed by a texel.
    const float2 sa = source_texture.Load(int3(clamp(p + blur_step, low, high), 0)).rg;
    const float2 sb = source_texture.Load(int3(clamp(p - blur_step, low, high), 0)).rg;
    const float wa = sa.y;
    const float wb = sb.y;
    float slope = 0.0;
    if (wa > 0.0 && (wb <= 0.0 || abs(wa - c.y) <= abs(wb - c.y)))
        slope = wa - c.y;
    else if (wb > 0.0)
        slope = c.y - wb;
    if (wa > 0.0 && wb > 0.0 && (wa - c.y) * (wb - c.y) > 0.0 && min(abs(wa - c.y), abs(wb - c.y)) > 0.05 * c.y)
        slope = 0.0;
    const float inv_cy = 20.0 / c.y;
    float sum = c.x, total = 1.0;
    if (wa > 0.0) {
        const float weight = gauss[1] * max(0.0, 1.0 - abs(wa - (c.y + slope)) * inv_cy);
        sum += sa.x * weight;
        total += weight;
    }
    if (wb > 0.0) {
        const float weight = gauss[1] * max(0.0, 1.0 - abs(wb - (c.y - slope)) * inv_cy);
        sum += sb.x * weight;
        total += weight;
    }
    [unroll] for (int k = 2; k <= 3; ++k) {
        const float2 sp = source_texture.Load(int3(clamp(p + k * blur_step, low, high), 0)).rg;
        if (sp.y > 0.0) {
            const float weight = gauss[k] * max(0.0, 1.0 - abs(sp.y - (c.y + float(k) * slope)) * inv_cy);
            sum += sp.x * weight;
            total += weight;
        }
        const float2 sm = source_texture.Load(int3(clamp(p - k * blur_step, low, high), 0)).rg;
        if (sm.y > 0.0) {
            const float weight = gauss[k] * max(0.0, 1.0 - abs(sm.y - (c.y - float(k) * slope)) * inv_cy);
            sum += sm.x * weight;
            total += weight;
        }
    }
    return float4(sum / total, c.y, 0.0, 0.0);
}
