// SPDX-License-Identifier: GPL-3.0-or-later
// 3D scene vibrancy and filmic finish (sonar.video.vibrancy), drawn in EffectChain::draw() over the scene region
// before the 2D HUD: reconstructs the post-effect 3D pixel (scene * AO + bounce + bloom), applies subtle filmic
// contrast, saturation-protected adaptive perceptual vibrance, Khronos PBR Neutral hue-preserving highlight roll-off,
// and triangular IGN anti-banding dither, then emits the exact MSAA-preserving affine transform (offset.rgb, scale)
// such that offset + scale * c_eff == c_graded.
// Fragment uniform buffer 0 holds Vibrancy; textures: 0 main scene color, 1 full-res occlusion, 2 full-res bounce,
// 3 bloom level 0.
#include "fullscreen.hlsli"

cbuffer Vibrancy : register(b0, space3) {
    float2 origin;       // scene region top-left in target pixels
    float2 bloom_ratio;  // bloom level 0 texels per target pixel
    float2 bloom_high;   // bloom level 0 max texel center
    float2 bloom_texel;  // 1 / bloom level 0 size
    float bloom_strength;
    uint flags; // bit 0: AO, bit 1: bounce, bit 2: scene bloom, bit 3: effects_hdr, bit 4: eff bloom, bit 5: no_dither
    float eff_bloom_mix;
    float pad1;
};

Texture2D<float4> color_texture : register(t0, space2);
SamplerState color_sampler : register(s0, space2);
Texture2D<float4> occlusion_texture : register(t1, space2);
SamplerState occlusion_sampler : register(s1, space2);
Texture2D<float4> bounce_texture : register(t2, space2);
SamplerState bounce_sampler : register(s2, space2);
Texture2D<float4> bloom_texture : register(t3, space2);
SamplerState bloom_sampler : register(s3, space2);
Texture2D<float4> effects_hdr_texture : register(t4, space2);
SamplerState effects_hdr_sampler : register(s4, space2);
Texture2D<float4> effects_bloom_texture : register(t5, space2);
SamplerState effects_bloom_sampler : register(s5, space2);

float3 decode_srgb(float3 c) {
    const float3 x = saturate(c);
    return x * (x * (x * 0.305306011 + 0.682171111) + 0.012522878);
}

float3 encode_srgb(float3 y) {
    const float3 lin = max(y, 0.0);
    const float3 s1 = sqrt(lin);
    const float3 s2 = sqrt(s1);
    const float3 poly = 0.79914425 * s1 + 0.32770534 * s2 - 0.04363116 * lin - 0.08341812;
    return saturate(float3(lin.x <= 0.0031308 ? lin.x * 12.92 : poly.x,
                           lin.y <= 0.0031308 ? lin.y * 12.92 : poly.y,
                           lin.z <= 0.0031308 ? lin.z * 12.92 : poly.z));
}

// C1 per-channel blackbody-faithful HDR highlight shoulder starting at s (identity <= s):
// preserves exact opaque scene pixels when no effect is present, while rolling stacked HDR fire (R >> G >> B)
// smoothly through golden-orange before desaturating toward white only at extreme multi-layer cores.
float3 effect_hdr_shoulder(float3 color, float s) {
    const float d = max(1.0 - s, 1.0e-4);
    const float3 pos = max(color, 0.0);
    const float3 over = max(pos - s, 0.0);
    const float3 rolled = min(pos, s) + (d * over) / (over + d);
    const float peak = max(pos.r, max(pos.g, pos.b));
    const float hot = max(peak - 3.5, 0.0);
    const float desat = hot / (hot + 16.0);
    const float r_peak = max(rolled.r, max(rolled.g, rolled.b));
    return lerp(rolled, float3(r_peak, r_peak, r_peak), desat);
}

// Khronos PBR Neutral hue-preserving highlight compression (without dark subtraction so shadows keep full detail).
float3 pbr_neutral_rolloff(float3 color) {
    const float start_comp = 0.80;
    const float d = 1.0 - start_comp;
    const float peak = max(color.r, max(color.g, color.b));
    if (peak < start_comp)
        return max(color, 0.0);
    const float new_peak = 1.0 - (d * d) / (peak + d - start_comp);
    const float3 scaled = color * (new_peak / max(peak, 1.0e-5));
    const float desat = 1.0 - 1.0 / (0.15 * (peak - new_peak) + 1.0);
    return lerp(scaled, float3(new_peak, new_peak, new_peak), desat);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 px = int2(v.position.xy);
    const float3 raw_c = saturate(color_texture.Load(int3(px, 0)).rgb);
    float3 c = raw_c;
    if ((flags & 1u) != 0u)
        c *= occlusion_texture.Load(int3(px, 0)).rgb;
    if ((flags & 2u) != 0u)
        c = saturate(c + bounce_texture.Load(int3(px, 0)).rgb);
    // 1. Decode to linear light, apply gentle filmic S-curve contrast, and add linear bloom energy before
    // tone-mapping so bloom falloff stays physically smooth instead of distorting through sRGB screen blending.
    float3 lin = decode_srgb(c);
    lin = pow(max(lin, 0.0), 1.045) * 1.04;
    if ((flags & 4u) != 0u) {
        const float2 at = clamp((v.position.xy - origin) * bloom_ratio, float2(0.5, 0.5), bloom_high) * bloom_texel;
        float3 glow = bloom_texture.SampleLevel(bloom_sampler, at, 0.0).rgb * bloom_strength;
        const float gpeak = max(glow.r, max(glow.g, glow.b));
        if (gpeak > 1.0e-4) {
            glow *= 1.0 / (1.0 + 1.15 * gpeak);
            lin += glow;
        }
    }

    // 2. Saturation-protected adaptive perceptual vibrance on opaque scene only (keeps effect hues exact).
    const float luma = dot(lin, float3(0.2126, 0.7152, 0.0722));
    const float mx = max(lin.r, max(lin.g, lin.b));
    const float mn = min(lin.r, min(lin.g, lin.b));
    const float sat = mx > 1.0e-4 ? (mx - mn) / mx : 0.0;
    const float dark_guard = smoothstep(0.012, 0.10, mx);
    const float vib = 1.0 + 0.22 * (1.0 - sat) * dark_guard;
    lin = max(lerp(float3(luma, luma, luma), lin, vib), 0.0);

    // 3. Hue-preserving highlight roll-off on the opaque scene (unchanged where no effect covers the pixel).
    lin = pbr_neutral_rolloff(lin);

    // 3b. Composite linear HDR effects layer (effects_hdr_ + energy-conserving Proposal A bloom) using a single
    // blackbody-faithful highlight shoulder so stacked fire/lightning keeps vivid golden-orange punch without
    // double-tonemapping or washing out opaque pixels.
    if ((flags & 8u) != 0u) {
        const float4 eff = effects_hdr_texture.Load(int3(px, 0));
        const float3 eff_rgb = max(eff.rgb, float3(0.0, 0.0, 0.0));
        const float trans = saturate(eff.a);
        float3 eff_col = eff_rgb;
        if ((flags & 16u) != 0u && eff_bloom_mix > 0.0) {
            const float2 at = clamp((v.position.xy - origin) * bloom_ratio, float2(0.5, 0.5), bloom_high) * bloom_texel;
            const float3 blur = max(effects_bloom_texture.SampleLevel(effects_bloom_sampler, at, 0.0).rgb,
                                    float3(0.0, 0.0, 0.0));
            eff_col = lerp(eff_rgb, blur, eff_bloom_mix);
        }
        const float eff_peak = max(eff_col.r, max(eff_col.g, eff_col.b));
        if (eff_peak > 1.0e-6 || trans < 0.9999) {
            const float bg_peak = max(lin.r, max(lin.g, lin.b));
            const float start_comp = clamp(max(0.80, bg_peak), 0.80, 0.995);
            lin = effect_hdr_shoulder(lin * trans + eff_col, start_comp);
        }
    }
    float3 graded = encode_srgb(lin);
    if ((flags & 32u) == 0u) {
        const float n1 = frac(52.9829189 * frac(dot(v.position.xy, float2(0.06711056, 0.00583715))));
        const float n2 = frac(52.9829189 * frac(dot(v.position.xy + float2(13.0, 29.0), float2(0.06711056, 0.00583715))));
        const float tri_dither = (n1 + n2 - 1.0) * (0.5 / 255.0);
        const float dither_peak = max(max(c.r, max(c.g, c.b)), max(graded.r, max(graded.g, graded.b)));
        graded = saturate(graded + tri_dither * smoothstep(0.004, 0.025, dither_peak));
    }

    // Fused MSAA-preserving affine blend factors directly from raw scene color (raw_c) to final graded output
    // (AO + bounce + bloom + vibrancy): out = offset + scale * raw_c == graded, letting EffectChain::composite()
    // apply all 4 effects in a SINGLE 4x MSAA fullscreen pass instead of 4 separate MSAA passes!
    const float sr = raw_c.r > 1.0e-4 ? graded.r / raw_c.r : 1.0;
    const float sg = raw_c.g > 1.0e-4 ? graded.g / raw_c.g : 1.0;
    const float sb = raw_c.b > 1.0e-4 ? graded.b / raw_c.b : 1.0;
    const float scale = clamp(min(sr, min(sg, sb)), 0.0, 1.0);
    const float3 offset = saturate(graded - scale * raw_c);
    return float4(offset, scale);
}
