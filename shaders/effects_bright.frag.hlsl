// SPDX-License-Identifier: GPL-3.0-or-later
// The bright pass of the GPU sink's bloom, drawn with fullscreen.vert into the top-left of the first level: a 13-tap
// Jimenez downsample (five overlapping 2 x 2 boxes) with Karis anti-firefly weighting so sub-pixel speculars and edges
// do not shimmer in motion. Each tap keeps only what its peak has over the threshold (e * e / (e + knee)), with its
// chromaticity decoded to linear light (gamma 2.2) so saturated glows keep rich color instead of washing out toward
// white while ordinary light surfaces below the threshold stay completely out of the bloom. Fragment uniform buffer 0
// holds the pass (effect_chain.cpp, PassUniforms); fragment texture 0 is the main target's color, read linearly.
#include "fullscreen.hlsli"

cbuffer Pass : register(b0, space3) {
    float2 origin; // a texel p reads the target at origin + p * ratio, in its pixels
    float2 ratio;
    float2 low; // the taps kept between these, the scene's outer pixel centers
    float2 high;
    float2 texel; // 1 / the target's size
    float threshold;
    float knee;
    float scene_bloom;  // 1 when scene bloom is active, 0 for standalone HDR effect bloom
    float effect_bloom; // scale for HDR effect radiance in cover.g > 1.0 (0 when off)
    float pad0;
    float pad1;
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);
Texture2D<float4> cover_texture : register(t1, space2);
SamplerState cover_sampler : register(s1, space2);

float3 decode_srgb(float3 c) {
    const float3 x = saturate(c);
    return x * (x * (x * 0.305306011 + 0.682171111) + 0.012522878);
}

float3 bright_tap(float2 p) {
    const float2 uv = clamp(p, low, high) * texel;
    const float3 c = saturate(source_texture.SampleLevel(source_sampler, uv, 0.0).rgb);
    // Decode to linear radiance before extracting bloom so hue ratios stay physically exact (preventing warm gold
    // lights from shifting toward red-orange) and energy scales cleanly across dark and mid-tone backgrounds.
    const float3 lin = decode_srgb(c);
    const float peak_lin = max(lin.r, max(lin.g, lin.b));
    float3 out_rad = float3(0.0, 0.0, 0.0);
    if (scene_bloom > 0.5) {
        const float peak_s = max(c.r, max(c.g, c.b));
        const float lo_s = min(c.r, min(c.g, c.b));
        const float chroma = peak_s > 1.0e-5 ? (peak_s - lo_s) / peak_s : 0.0;
        const float eff_s = max(threshold - 0.10 * chroma, min(threshold, 0.68));
        const float eff_lin = eff_s * (eff_s * (eff_s * 0.305306011 + 0.682171111) + 0.012522878);
        const float e = max(peak_lin - eff_lin, 0.0);
        if (e > 0.0) {
            const float knee_lin = max(knee * 0.85, 1.0e-5);
            const float amount = (e * e / (e + knee_lin)) * (0.90 + 0.45 * chroma);
            out_rad = (lin / max(peak_lin, 1.0e-5)) * amount;
        }
    }
    if (effect_bloom > 0.0) {
        const float cover_g = cover_texture.SampleLevel(cover_sampler, uv, 0.0).g;
        const float hdr = max(cover_g - 1.0, 0.0);
        if (hdr > 0.0 && peak_lin > 1.0e-5) {
            // Add HDR emissive excess smoothly above scene bloom with soft overlap damping so intense spells and
            // tech casts radiate rich colored halos in dark rooms without blowing out into flat white.
            const float3 eff_rad = (lin / peak_lin) * (hdr * effect_bloom);
            const float base_peak = max(out_rad.r, max(out_rad.g, out_rad.b));
            out_rad = out_rad + eff_rad * (1.0 - 0.35 * saturate(base_peak));
        }
    }
    return out_rad;
}

float karis_weight(float3 box) {
    const float luma = dot(box, float3(0.2126, 0.7152, 0.0722));
    return 1.0 / (1.0 + luma);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 s = origin + v.position.xy * ratio;
    const float2 d = ratio * 0.5;
    const float2 h = ratio * 0.25;

    // 13-tap Jimenez pattern: 4 outer corners, 4 outer cardinals, center, and 4 inner diagonals.
    const float3 a = bright_tap(s + float2(-d.x, -d.y));
    const float3 b = bright_tap(s + float2(0.0, -d.y));
    const float3 c = bright_tap(s + float2(d.x, -d.y));
    const float3 l = bright_tap(s + float2(-d.x, 0.0));
    const float3 e = bright_tap(s);
    const float3 r = bright_tap(s + float2(d.x, 0.0));
    const float3 g = bright_tap(s + float2(-d.x, d.y));
    const float3 o = bright_tap(s + float2(0.0, d.y));
    const float3 i = bright_tap(s + float2(d.x, d.y));
    const float3 j = bright_tap(s + float2(-h.x, -h.y));
    const float3 k = bright_tap(s + float2(h.x, -h.y));
    const float3 m = bright_tap(s + float2(-h.x, h.y));
    const float3 n = bright_tap(s + float2(h.x, h.y));

    // Five overlapping 2 x 2 boxes weighted by Jimenez weights (0.5 center, 0.125 quadrants) and Karis inverse luma.
    const float3 b0 = (j + k + m + n) * 0.25;
    const float3 b1 = (a + b + l + e) * 0.25;
    const float3 b2 = (b + c + e + r) * 0.25;
    const float3 b3 = (l + e + g + o) * 0.25;
    const float3 b4 = (e + r + o + i) * 0.25;

    const float w0 = 0.5 * karis_weight(b0);
    const float w1 = 0.125 * karis_weight(b1);
    const float w2 = 0.125 * karis_weight(b2);
    const float w3 = 0.125 * karis_weight(b3);
    const float w4 = 0.125 * karis_weight(b4);
    const float total = max(w0 + w1 + w2 + w3 + w4, 1.0e-6);

    return float4((b0 * w0 + b1 * w1 + b2 * w2 + b3 * w3 + b4 * w4) / total, 1.0);
}
