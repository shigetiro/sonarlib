// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
// The GPU sink's ambient occlusion's estimator, drawn with fullscreen.vert into the top-left of a half-size texture.
// Fragment uniform buffer 0 holds the occlusion (effects.hlsli); fragment texture 0 is the half-size w and the share of
// each texel's footprint its surface covers (effects_occlusion_depth.frag), read by its texels.
//
// Ground-truth ambient occlusion (Jimenez, Wu, Pesce and Jarabo, 2016) as XeGTAO computes it at its medium quality: 2
// slices of the view's hemisphere, turned by an R2 sequence over a 4 x 4 ordered pattern, which the blur's 7 taps
// average out, the same at every present, so a view that holds still holds its darkening still, with 2 steps each way
// out to the radius, squared toward the texel. Each side's horizon is the highest angle of what lies within reach,
// weighted down over the last 61.5% of the radius; the two bound the arc the texel sees, integrated against the cosine
// about the normal projected into the slice. The normal is from the texel's neighbors on each axis whose w is nearer
// its own, of those on its surface: within a twentieth of its w, or, on ground seen at a slant, through which 1/w runs
// evenly, as it does across a plane; where an axis has none, the texel faces the eye.
// Unlike XeGTAO, each horizon is first lowered by an angle bias of 30 degrees, scaled so a right-angle corner keeps all
// its darkening: the creases of low-poly ground, where faces meet at shallow angles, are not drawn as lines. And the
// slices turn evenly about the texel's own ray where XeGTAO turns them evenly across the screen, so open ground off the
// screen's center is not darkened or lightened by the angle it is seen at. The visibility, raised to 2.2 times the
// strength and kept above 0.03, fades out toward the far distance. Each tap's weight is scaled by the share of its
// texel's footprint the texel's surface covers, and the texel keeps its own share of its darkening: where leaves
// smaller than a texel lie against the sky, the darkening follows how much of each texel they fill, which changes
// little as they move, and not whether they touch it. It writes the occlusion and the texel's w; a texel at the far
// plane, (1, 0).
//
// Adapted from XeGTAO (github.com/GameTechDev/XeGTAO, commit a5b1686c), Source/Rendering/Shaders/XeGTAO.hlsli:
// XeGTAO_MainPass and XeGTAO_FastACos, under MIT:
//
// Copyright (C) 2016-2021, Intel Corporation
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.
#include "effects.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

static const int slices = 3;
static const int steps = 3;
static const float pi = 3.14159265;
static const float half_pi = 1.57079633;
static const float angle_bias = 0.52359878; // 30 degrees
static const float radius_multiplier = 1.457;
static const float falloff = 0.615; // the share of the radius over which a sample's weight falls to 0
static const float power = 2.2;

float w_at(int2 q) { return source_texture.Load(int3(q, 0)).r; }

// A texel's w and the share of its footprint its surface covers; a share of 0, from a w drawn without one
// (effects_kept_w.frag), is taken as all of it.
float2 texel_at(int2 q) {
    const float2 s = source_texture.Load(int3(q, 0)).rg;
    return float2(s.x, s.y > 0.0 ? s.y : 1.0);
}

// The center, in the target's pixels, of the footprint a half-size texel holds the w of, within the scene's pixels.
float2 pixel_of(int2 q) { return clamp(origin + (float2(q) + 0.5) * ratio, float2(low) + 0.5, float2(high) + 0.5); }

// The difference along one axis from the texel to the neighbor whose w is nearer its own, of those within a twentieth
// of it; 0 with neither. A neighbor across a step in depth is another surface: taken, it tilts the normal toward the
// step, and a texel of sky between two leaves, or at a leaf's edge, is darkened as if it lay in a crease. Where w
// changes by more than a twentieth from texel to texel, as on ground seen at a slant, neither neighbor is within it,
// and the texel faced the eye, so the ground beyond it rose above it and darkened it: there the difference is across
// both neighbors where 1/w runs evenly through them and the texel, as across a plane, or else to a neighbor through
// which 1/w runs evenly on to the next texel on its side, as at the ground's edge against the sky.
float3 side(int2 q, int2 axis, float3 c, float w) {
    const int2 a = clamp(q + axis, int2(0, 0), half_high);
    const int2 b = clamp(q - axis, int2(0, 0), half_high);
    const float wa = w_at(a);
    const float wb = w_at(b);
    const bool use_a = wa > 0.0 && any(a != q) && abs(wa - w) <= 0.05 * w;
    const bool use_b = wb > 0.0 && any(b != q) && abs(wb - w) <= 0.05 * w;
    if (use_a && (!use_b || abs(wa - w) <= abs(wb - w)))
        return view_position(pixel_of(a), wa) - c;
    if (use_b)
        return c - view_position(pixel_of(b), wb);
    const bool has_a = wa > 0.0 && any(a != q);
    const bool has_b = wb > 0.0 && any(b != q);
    if (has_a && has_b && abs(w / wa + w / wb - 2.0) <= 0.05)
        return 0.5 * (view_position(pixel_of(a), wa) - view_position(pixel_of(b), wb));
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

// XeGTAO_FastACos: within 0.0007 radians.
float fast_acos(float x) {
    const float r = (-0.156583 * abs(x) + half_pi) * sqrt(1.0 - abs(x));
    return x >= 0.0 ? r : pi - r;
}

// An angle e above the tangent plane, from 0 to pi, lowered by the bias and scaled back so pi / 2 stays.
float biased(float e) { return e >= half_pi ? e : max(e - angle_bias, 0.0) * (half_pi / (half_pi - angle_bias)); }

float4 estimate(float2 position) {
    const int2 q = int2(position);
    const float2 texel = texel_at(q);
    const float w = texel.x;
    if (w <= 0.0)
        return float4(1.0, 0.0, 0.0, 0.0);
    const float2 pc = pixel_of(q);
    const float3 c0 = view_position(pc, w);
    float3 n = cross(side(q, int2(1, 0), c0, w), side(q, int2(0, 1), c0, w));
    const float nn = dot(n, n);
    n = nn > 1.0e-20 ? n * rsqrt(nn) : -normalize(c0);
    if (dot(n, c0) > 0.0)
        n = -n;
    // Pulled toward the eye a little, as XeGTAO does, so the texel's own plane does not shade it.
    const float3 c = view_position(pc, w * 0.99999);
    const float3 view = normalize(-c);
    const float screen_radius = radius_multiplier * radius;
    const float half_radius = screen_radius / ratio.y; // in half-size texels
    const float effect_radius = screen_radius * w / abs(focal.y);
    const float inv_effect_radius = 1.0 / max(effect_radius, 1.0e-6);
    const float2 inv_focal = float2(1.0 / focal.x, -1.0 / focal.y);
    const float falloff_mul = -1.0 / (falloff * effect_radius);
    const float falloff_add = (1.0 - falloff) / falloff + 1.0;
    static const uint order[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const uint2 m = uint2(q) & 3u;
    const float2 noise = frac(0.5 + float(order[m.y * 4u + m.x]) * float2(0.75487766624669276, 0.56984029099805327));
    // A radius of under 10 texels is faded out, as in XeGTAO.
    float visibility = saturate((10.0 - half_radius) / 100.0) * 0.5;
    const float min_s = 1.3 / half_radius; // the first step leaves the texel
    // The slices turn evenly about the texel's own ray, from the view's x across it toward its y, where XeGTAO turns
    // them evenly across the screen: off the screen's center its slices crowd, and open ground there came out darker
    // or lighter by the angle it is seen at. Each steps along its direction's line on the screen.
    const float3 across = normalize(float3(1.0, 0.0, 0.0) - view.x * view);
    const float3 up = cross(across, view);
    [unroll] for (int slice = 0; slice < slices; ++slice) {
        const float phi = (float(slice) + noise.x) / float(slices) * pi;
        const float3 ortho = cos(phi) * across + sin(phi) * up;
        const float2 on_screen =
            float2(focal.x * (ortho.x * c.z - c.x * ortho.z), -focal.y * (ortho.y * c.z - c.y * ortho.z));
        const float2 omega = normalize(on_screen) * half_radius;
        const float3 axis = normalize(cross(ortho, view));
        const float3 projected = n - axis * dot(n, axis);
        const float sign_n = sign(dot(ortho, projected));
        float projected_length = length(projected);
        const float cos_n = saturate(dot(projected, view) / projected_length);
        const float an = sign_n * fast_acos(cos_n);
        const float low0 = cos(an + half_pi), low1 = cos(an - half_pi);
        float h0c = low0, h1c = low1;
        [unroll] for (int k = 0; k < steps; ++k) {
            const float step_noise = frac(noise.y + float(slice + k * steps) * 0.6180339887);
            float s = (float(k) + step_noise) / float(steps);
            s = s * s + min_s;
            const int2 offset = int2(round(s * omega));
            const int2 t0 = clamp(q + offset, int2(0, 0), half_high);
            const int2 t1 = clamp(q - offset, int2(0, 0), half_high);
            const float2 s0 = texel_at(t0);
            const float2 s1 = texel_at(t1);
            const float w0 = s0.x, w1 = s1.x;
            const float3 d0 = float3((pixel_of(t0) - center) * (w0 * inv_focal), w0 * z_scale) - c;
            const float3 d1 = float3((pixel_of(t1) - center) * (w1 * inv_focal), w1 * z_scale) - c;
            const float d0_2 = dot(d0, d0), d1_2 = dot(d1, d1);
            const float inv_l0 = rsqrt(max(d0_2, 1.0e-20)), inv_l1 = rsqrt(max(d1_2, 1.0e-20));
            const float l0 = d0_2 * inv_l0, l1 = d1_2 * inv_l1;
            const float c0_view = dot(d0, view) * inv_l0;
            const float c1_view = dot(d1, view) * inv_l1;
            // Thin-occluder compensation: attenuate samples that float well in front of the surface toward the eye
            // (foreground silhouettes against distant walls) while keeping tight contact creases at full strength.
            const float thin0 =
                1.0 - 0.65 * smoothstep(0.55, 0.95, l0 * inv_effect_radius) * smoothstep(0.45, 0.85, c0_view);
            const float thin1 =
                1.0 - 0.65 * smoothstep(0.55, 0.95, l1 * inv_effect_radius) * smoothstep(0.45, 0.85, c1_view);
            const float wt0 = w0 > 0.0 ? saturate(l0 * falloff_mul + falloff_add) * s0.y * thin0 : 0.0;
            const float wt1 = w1 > 0.0 ? saturate(l1 * falloff_mul + falloff_add) * s1.y * thin1 : 0.0;
            h0c = max(h0c, lerp(low0, c0_view, wt0));
            h1c = max(h1c, lerp(low1, c1_view, wt1));
        }
        projected_length = lerp(projected_length, 1.0, 0.05);
        // The horizons as angles from the view, each then measured from the tangent plane and biased.
        const float h0 = an - half_pi + biased(-fast_acos(h1c) - (an - half_pi));
        const float h1 = an + half_pi - biased(an + half_pi - fast_acos(h0c));
        const float sin_an = sin(an);
        const float a0 = (cos_n + 2.0 * h0 * sin_an - cos(2.0 * h0 - an)) * 0.25;
        const float a1 = (cos_n + 2.0 * h1 * sin_an - cos(2.0 * h1 - an)) * 0.25;
        visibility += projected_length * (a0 + a1);
    }
    visibility /= float(slices);
    float ao = 1.0 - (1.0 - max(0.03, pow(max(visibility, 0.0), power * strength))) * texel.y;
    if (far_w > 0.0)
        ao = lerp(ao, 1.0, smoothstep(fade * far_w, far_w, w));
    return float4(ao, min(w * w_unit, 65000.0), 0.0, 0.0);
}

float4 main(FullscreenVertex v) : SV_Target0 { return estimate(v.position.xy); }
