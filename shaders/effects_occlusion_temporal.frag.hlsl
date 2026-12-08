// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's ambient occlusion kept over presents, drawn with fullscreen.vert into the top-left of a half-size
// texture after the blur: each texel's darkening blended with what the last present kept at the same surface, so what
// changes from present to present as a surface moves across the screen, the estimator's few samples and the half-size
// texels' w snapping to the nearest surface along a crease, averages out instead of crawling and flickering.
//
// A texel's place in the last present's texture is its eye position, from its pixel and its w, seen by the last
// present's camera (reproject). The kept darkening there is read bilinearly from the texels whose w is within 1/20 of
// the w the surface had then, alike, and those beyond 1/10 not at all, or from all four alike where they and that w lie
// on one plane (effects_plane.hlsli), as on ground seen at a steep slant, whose texels lie more than 1/20 apart; it is
// kept between the least and the most darkening of the texel's own surface among its 3 x 3 neighbors this present,
// those within 1/10 of its w or on a plane with it and the neighbor opposite, so a surface whose darkening changed, as
// the ground a character walks off, follows at once, and takes the share `keep`, the rest this present's. A texel the
// last present did not see, behind its eye or past the part it drew, at a w that does not match, or at the far plane
// takes this present's alone, as every texel does with a keep of 0, at a cut of the view. Fragment uniform buffer 0
// holds Temporal (effect_chain.cpp, TemporalUniforms); fragment texture 0 is the blurred occlusion and 1 the last
// present's kept one, both read by their texels. It writes the occlusion and this present's w.
#include "effects_plane.hlsli"
#include "fullscreen.hlsli"

cbuffer Temporal : register(b0, space3) {
    // A texel's pixel, 1 and 1 / w, to the last present's texel x and y, where integers are texel centers, and the
    // surface's w then over its w now, each of x and y times that.
    float4 reproject_x;
    float4 reproject_y;
    float4 reproject_w;
    float2 origin; // a texel q's pixel, origin + (q + 0.5) * ratio, clamped to low and high
    float2 ratio;
    int2 low;
    int2 high;
    int2 half_high;     // this present's half-size part's last texel
    int2 history_high;  // the last present's
    float w_unit;       // w as this present's half-size textures keep it, w * w_unit
    float history_unit; // as the last present's kept it
    float keep;         // the kept darkening's share; 0: none
    float pad;
};

Texture2D<float4> occlusion_texture : register(t0, space2);
SamplerState occlusion_sampler : register(s0, space2);
Texture2D<float4> kept_texture : register(t1, space2);
SamplerState kept_sampler : register(s1, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 q = int2(v.position.xy);
    const float2 c = occlusion_texture.Load(int3(q, 0)).rg;
    if (c.y <= 0.0 || !(keep > 0.0))
        return float4(c, 0.0, 0.0);
    const float2 pixel = clamp(origin + (float2(q) + 0.5) * ratio, float2(low) + 0.5, float2(high) + 0.5);
    const float4 e = float4(pixel, 1.0, w_unit / c.y);
    const float then = dot(reproject_w, e);
    if (!(then > 0.0))
        return float4(c, 0.0, 0.0);
    const float2 t = float2(dot(reproject_x, e), dot(reproject_y, e)) / then;
    const float expected = c.y / w_unit * then * history_unit; // the surface's w then, as the kept texture holds it
    const float2 floor_t = floor(t);
    const int2 first = int2(floor_t);
    const float2 f = t - floor_t;
    float sum = 0.0, total = 0.0;
    float4 r = float4(0.0, 0.0, 0.0, 0.0), a = float4(0.0, 0.0, 0.0, 0.0);
    bool apart = false;
    [unroll] for (int i = 0; i < 4; ++i) {
        const int2 o = int2(i & 1, i >> 1);
        const int2 k = first + o;
        float2 s = float2(0.0, 0.0);
        if (all(k >= int2(0, 0)) && all(k <= history_high)) {
            s = kept_texture.Load(int3(k, 0)).rg;
            const float bilinear = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y);
            const float weight = s.y > 0.0 ? bilinear * (1.0 - smoothstep(0.05, 0.1, abs(s.y - expected) / expected))
                                           : 0.0;
            sum += s.x * weight;
            total += weight;
        }
        r[i] = s.y > 0.0 ? 1.0 / s.y : 0.0;
        a[i] = s.x;
        apart = apart || abs(s.y - expected) > 0.05 * expected;
    }
    if (apart && all(first >= int2(1, 1)) && all(first + int2(1, 1) <= history_high)) {
        const float before_x = kept_texture.Load(int3(first + int2(-1, 0), 0)).g;
        const float before_y = kept_texture.Load(int3(first + int2(0, -1), 0)).g;
        if (on_plane(r, before_x > 0.0 ? 1.0 / before_x : 0.0, before_y > 0.0 ? 1.0 / before_y : 0.0, f,
                     1.0 / expected)) {
            sum = lerp(lerp(a.x, a.y, f.x), lerp(a.z, a.w, f.x), f.y);
            total = 1.0;
        }
    }
    if (total < 0.01)
        return float4(c, 0.0, 0.0);
    // The least and the most among the neighbors of the texel's surface: those within 1/10 of its w, and those on a
    // plane with it and the neighbor opposite.
    float least = c.x, most = c.x;
    [unroll] for (int j = 0; j < 4; ++j) {
        const int2 d = int2(j % 3 - 1, j / 3 - 1);
        const float2 s = occlusion_texture.Load(int3(clamp(q + d, int2(0, 0), half_high), 0)).rg;
        const float2 t = occlusion_texture.Load(int3(clamp(q - d, int2(0, 0), half_high), 0)).rg;
        const bool even = s.y > 0.0 && t.y > 0.0 && runs_evenly(1.0 / s.y, 1.0 / c.y, 1.0 / t.y);
        if (s.y > 0.0 && (even || abs(s.y - c.y) <= 0.1 * c.y)) {
            least = min(least, s.x);
            most = max(most, s.x);
        }
        if (t.y > 0.0 && (even || abs(t.y - c.y) <= 0.1 * c.y)) {
            least = min(least, t.x);
            most = max(most, t.x);
        }
    }
    const float kept = clamp(sum / total, least, most);
    // Read from under half of the bilinear footprint, the kept darkening counts the less.
    return float4(lerp(c.x, kept, keep * saturate(2.0 * total)), c.y, 0.0, 0.0);
}
