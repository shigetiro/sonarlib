// SPDX-License-Identifier: GPL-3.0-or-later
// Resolves the dedicated linear HDR effects accumulation target (effects_hdr_, premultiplied RGB + transmittance A)
// over the main scene color when vibrancy is off, during mid-frame flushes (before subtractive draws/copies), or for
// Stage 3 diagnostic views (debug_view 2..10). Emits the MSAA-preserving affine transform (offset.rgb, scale) into
// vibrancy_full_ for single-pass compositing via effects_vibrancy_composite.frag.
#include "fullscreen.hlsli"

cbuffer Resolve : register(b0, space3) {
    float2 origin;       // scene region top-left in target pixels
    float2 bloom_ratio;  // bloom level 0 texels per target pixel
    float2 bloom_high;   // bloom level 0 max texel center
    float2 bloom_texel;  // 1 / bloom level 0 size
    float bloom_strength;
    float eff_bloom_mix; // Proposal A energy-conserving mix [0, 0.25]
    uint flags;          // bit 0: AO, bit 1: bounce, bit 2: scene bloom, bit 3: eff bloom, bit 4: no_dither, bit 5: overlay_debug
    uint debug_view;     // 0: normal, 2..4: isolated HDR layer/E/scatter over black, 5..10: false-color over black
};

Texture2D<float4> color_texture : register(t0, space2);
SamplerState color_sampler : register(s0, space2);
Texture2D<float4> occlusion_texture : register(t1, space2);
SamplerState occlusion_sampler : register(s1, space2);
Texture2D<float4> bounce_texture : register(t2, space2);
SamplerState bounce_sampler : register(s2, space2);
Texture2D<float4> scene_bloom_texture : register(t3, space2);
SamplerState scene_bloom_sampler : register(s3, space2);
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

// C1 per-channel blackbody-faithful HDR highlight shoulder starting at s (identity <= s).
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

float tri_ign(float2 xy) {
    const float n1 = frac(52.9829189 * frac(dot(xy, float2(0.06711056, 0.00583715))));
    const float n2 = frac(52.9829189 * frac(dot(xy + float2(13.0, 29.0), float2(0.06711056, 0.00583715))));
    return (n1 + n2 - 1.0) * (0.5 / 255.0);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 px = int2(v.position.xy);
    const float4 eff = effects_hdr_texture.Load(int3(px, 0));
    const float3 eff_rgb = max(eff.rgb, float3(0.0, 0.0, 0.0));
    const float trans = saturate(eff.a);

    const float eff_raw_peak = max(eff_rgb.r, max(eff_rgb.g, eff_rgb.b));

    // False-color diagnostic views (5..10): display directly over pure black with zero tone-map distortion.
    if (debug_view >= 5u) {
        if ((flags & 32u) != 0u && eff_raw_peak <= 1.0e-4 && trans > 0.999)
            return float4(0.0, 0.0, 0.0, 1.0);
        return float4(saturate(eff_rgb), 0.0);
    }

    float3 eff_col = eff_rgb;
    if ((flags & 8u) != 0u && eff_bloom_mix > 0.0 && (debug_view == 0u || debug_view == 2u)) {
        const float2 at = clamp((v.position.xy - origin) * bloom_ratio, float2(0.5, 0.5), bloom_high) * bloom_texel;
        const float3 blur = max(effects_bloom_texture.SampleLevel(effects_bloom_sampler, at, 0.0).rgb,
                                float3(0.0, 0.0, 0.0));
        eff_col = lerp(eff_rgb, blur, eff_bloom_mix);
    }

    // Isolated linear HDR layer views (2: effects layer, 3: E alone, 4: scattering alone) over pure black.
    if (debug_view >= 2u) {
        if ((flags & 32u) != 0u) {
            const float eff_col_peak = max(eff_col.r, max(eff_col.g, eff_col.b));
            if (eff_col_peak <= 1.0e-6 && trans >= 0.9999)
                return float4(0.0, 0.0, 0.0, 1.0);
            const float3 prev_srgb = saturate(color_texture.Load(int3(px, 0)).rgb);
            const float3 prev_lin = decode_srgb(prev_srgb);
            const float prev_pk = max(prev_lin.r, max(prev_lin.g, prev_lin.b));
            float3 out_m = encode_srgb(effect_hdr_shoulder(prev_lin * trans + eff_col, clamp(max(0.80, prev_pk), 0.80, 0.995)));
            if ((flags & 16u) == 0u) {
                const float peak_s = max(out_m.r, max(out_m.g, out_m.b));
                out_m = saturate(out_m + tri_ign(v.position.xy) * smoothstep(0.004, 0.025, peak_s));
            }
            return float4(out_m, 0.0);
        }
        float3 out_srgb = encode_srgb(effect_hdr_shoulder(eff_col, 0.80));
        if ((flags & 16u) == 0u) {
            const float peak_s = max(out_srgb.r, max(out_srgb.g, out_srgb.b));
            out_srgb = saturate(out_srgb + tri_ign(v.position.xy) * smoothstep(0.004, 0.025, peak_s));
        }
        return float4(out_srgb, 0.0);
    }

    const float3 raw_c = saturate(color_texture.Load(int3(px, 0)).rgb);
    float3 c = raw_c;
    if ((flags & 1u) != 0u)
        c *= occlusion_texture.Load(int3(px, 0)).rgb;
    if ((flags & 2u) != 0u)
        c = saturate(c + bounce_texture.Load(int3(px, 0)).rgb);
    if ((flags & 4u) != 0u) {
        const float2 at = clamp((v.position.xy - origin) * bloom_ratio, float2(0.5, 0.5), bloom_high) * bloom_texel;
        float3 glow = scene_bloom_texture.SampleLevel(scene_bloom_sampler, at, 0.0).rgb * bloom_strength;
        const float gpeak = max(glow.r, max(glow.g, glow.b));
        if (gpeak > 1.0e-4)
            glow *= 1.0 / (1.0 + 0.72 * gpeak);
        c = saturate(c + glow * (1.0 - c));
    }

    const float eff_peak = max(eff_col.r, max(eff_col.g, eff_col.b));
    float3 graded = c;
    if (eff_peak > 1.0e-6 || trans < 0.9999) {
        const float3 bg_lin = decode_srgb(c);
        const float bg_peak = max(bg_lin.r, max(bg_lin.g, bg_lin.b));
        const float start_comp = clamp(max(0.80, bg_peak), 0.80, 0.995);
        const float3 lin = effect_hdr_shoulder(bg_lin * trans + eff_col, start_comp);
        graded = encode_srgb(lin);
        if ((flags & 16u) == 0u)
            graded = saturate(graded + tri_ign(v.position.xy) * smoothstep(0.004, 0.025, max(graded.r, max(graded.g, graded.b))));
    }

    const float sr = raw_c.r > 1.0e-4 ? graded.r / raw_c.r : 1.0;
    const float sg = raw_c.g > 1.0e-4 ? graded.g / raw_c.g : 1.0;
    const float sb = raw_c.b > 1.0e-4 ? graded.b / raw_c.b : 1.0;
    const float scale = clamp(min(sr, min(sg, sb)), 0.0, 1.0);
    const float3 offset = saturate(graded - scale * raw_c);
    return float4(offset, scale);
}
