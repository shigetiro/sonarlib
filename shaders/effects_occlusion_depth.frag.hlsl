// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's ambient occlusion's w, drawn with fullscreen.vert into the top-left of a half-size rg32_float
// texture, which the estimator (effects_occlusion.frag) reads at every tap in place of the depth and its projection:
// each texel the w of the nearest surface in its footprint, the main depth's pixels it covers, and the share of the
// footprint that surface covers. Four gathers of 2 x 2 pixels about the footprint's center read all of a footprint 4
// pixels on a side, the 2 x 2 of one 2 on a side twice over, and 16 spread over a wider one. The texel's w is the mean
// of those within 1/20 of the nearest; 0 when all are at the far plane. A single pixel's w, as the w of the kept scene
// is (effects_kept_w.frag), flips between a cut-out's leaves and what lies behind them as the cut-out moves by
// less than a texel, which the darkening showed as texels flickering where nothing moved; the nearest surface holds
// the texel wherever its leaves lie within it.
//
// Where leaves smaller than a texel lie against the sky or against what is far behind them, as at a canopy's edge,
// the nearest surface still comes and goes from texels as they move. The share says how much of the footprint is of
// it: each pixel counts wholly within the estimator's reach behind the nearest, less out to twice that, and not at all
// at the far plane or past it. The estimator weights each tap's texel by its share and keeps that share of the
// texel's own darkening, so a texel a leaf barely touches darkens and casts barely at all, and one it fills as before.
// Fragment uniform buffer 0 holds the occlusion (effects.hlsli); fragment texture 0 is the main depth, or its
// resolved color.
#include "effects.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);

static const float layer = 0.05;              // a share of the nearest w, within which a pixel is of its surface
static const float radius_multiplier = 1.457; // the estimator's, which its reach is from

// The two pixel corners along one axis that the gathers are centered on, a quarter of the footprint either side of
// its center c, for a footprint r pixels wide: each gather reads the pixels on either side of its corner. They keep
// to the footprint and to the pixels from lo to hi.
int2 corners(float c, float r, int lo, int hi) {
    const int first = max(int(floor(c - 0.5 * r)) + 1, lo + 1);
    const int last = max(min(int(ceil(c + 0.5 * r)) - 1, hi), first);
    const int before = int(floor(c - 0.25 * r + 0.5)), after = int(floor(c + 0.25 * r + 0.5));
    return int2(clamp(before, first, last), clamp(after, first, last));
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 c = origin + v.position.xy * ratio;
    const int2 x = corners(c.x, ratio.x, low.x, high.x);
    const int2 y = corners(c.y, ratio.y, low.y, high.y);
    uint width, height;
    depth_texture.GetDimensions(width, height);
    const float2 pixel = 1.0 / float2(width, height);
    // At <= 2x downscale (all targets up to 2560px wide), the two corners collapse to one 2x2 quad: issue a single
    // GatherRed instead of four redundant gathers over identical pixels.
    if (x.x == x.y && y.x == y.y) {
        const float4 d = depth_texture.GatherRed(depth_sampler, float2(x.x, y.x) * pixel);
        const float w4[4] = {w_of(d.x), w_of(d.y), w_of(d.z), w_of(d.w)};
        float nearest = 3.0e38;
        [unroll] for (int k = 0; k < 4; ++k) nearest = w4[k] > 0.0 ? min(nearest, w4[k]) : nearest;
        if (nearest >= 3.0e38)
            return float4(0.0, 0.0, 0.0, 0.0);
        const float reach = max(radius_multiplier * radius * nearest / abs(focal.y), nearest * layer);
        float sum = 0.0, count = 0.0, cover = 0.0;
        // Smooth layer weight (1.0 within 4% of nearest, fading smoothly to 0 by 12%) eliminates binary depth snapping
        // on angled floors and ramps while walking forward.
        [unroll] for (int j = 0; j < 4; ++j) {
            const float wt = w4[j] > 0.0 ? 1.0 - smoothstep(nearest * 1.04, nearest * 1.12, w4[j]) : 0.0;
            sum += w4[j] * wt;
            count += wt;
            cover += w4[j] > 0.0 ? saturate(2.0 - (w4[j] - nearest) / reach) : 0.0;
        }
        return float4(count > 1.0e-5 ? sum / count : nearest, cover * 0.25, 0.0, 0.0);
    }
    float w[16];
    [unroll] for (int i = 0; i < 4; ++i) {
        const float2 corner = float2((i & 1) != 0 ? x.y : x.x, (i >> 1) != 0 ? y.y : y.x);
        const float4 d = depth_texture.GatherRed(depth_sampler, corner * pixel);
        w[i * 4 + 0] = w_of(d.x);
        w[i * 4 + 1] = w_of(d.y);
        w[i * 4 + 2] = w_of(d.z);
        w[i * 4 + 3] = w_of(d.w);
    }
    float nearest = 3.0e38;
    [unroll] for (int k = 0; k < 16; ++k) nearest = w[k] > 0.0 ? min(nearest, w[k]) : nearest;
    if (nearest >= 3.0e38)
        return float4(0.0, 0.0, 0.0, 0.0);
    // The estimator's reach at the nearest w, and at least the nearest's layer.
    const float reach = max(radius_multiplier * radius * nearest / abs(focal.y), nearest * layer);
    float sum = 0.0, count = 0.0, cover = 0.0;
    [unroll] for (int j = 0; j < 16; ++j) {
        const bool in_layer = w[j] > 0.0 && w[j] <= nearest * (1.0 + layer);
        sum += in_layer ? w[j] : 0.0;
        count += in_layer ? 1.0 : 0.0;
        cover += w[j] > 0.0 ? saturate(2.0 - (w[j] - nearest) / reach) : 0.0;
    }
    return float4(sum / count, cover / 16.0, 0.0, 0.0);
}
