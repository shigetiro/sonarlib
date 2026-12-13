// SPDX-License-Identifier: GPL-3.0-or-later
// Final HDR display output pass (sonar.video.hdr): decodes the post-processed SDR sRGB image to linear Rec.709,
// applies smooth, hue-preserving inverse tone expansion to bright highlights and chromatic emissives while keeping
// midtones and 2D HUD at comfortable paper white, and encodes to either scRGB extended linear (mode 1) or
// HDR10 BT.2020 ST.2084 PQ (mode 2).
#include "fullscreen.hlsli"

cbuffer Hdr : register(b0, space3) {
    uint mode;         // 1: extended linear scRGB (1.0 = 80 nits), 2: HDR10 BT.2020 PQ
    float paper_white; // SDR white level in nits (e.g. 220)
    float peak_nits;   // highlight expansion ceiling in nits (e.g. 800)
    float pad0;
    float2 source_size; // input image width, height
    float2 pad1;
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float3 srgb_to_linear(float3 c) {
    const float3 x = saturate(c);
    const float3 lo = x / 12.92;
    const float3 hi = pow((x + 0.055) / 1.055, 2.4);
    return float3(x.r <= 0.04045 ? lo.r : hi.r, x.g <= 0.04045 ? lo.g : hi.g, x.b <= 0.04045 ? lo.b : hi.b);
}

// ITU-R BT.709 linear -> BT.2020 linear matrix.
float3 rec709_to_rec2020(float3 c) {
    return float3(0.6274040 * c.r + 0.3292820 * c.g + 0.0433136 * c.b,
                  0.0690970 * c.r + 0.9195400 * c.g + 0.0113612 * c.b,
                  0.0163916 * c.r + 0.0880132 * c.g + 0.8955950 * c.b);
}

// SMPTE ST.2084 PQ inverse EOTF (linear nits normalized to 10000 nits -> [0, 1] PQ code value).
float3 linear_to_pq(float3 y) {
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    const float3 ym = pow(clamp(y, 0.0, 1.0), m1);
    return pow((c1 + c2 * ym) / (1.0 + c3 * ym), m2);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const float3 srgb = source_texture.SampleLevel(source_sampler, v.uv, 0.0).rgb;
    const float3 lin = srgb_to_linear(srgb);

    // Hue-preserving inverse tone expansion: keeps diffuse world & pure white 2D HUD comfortable near paper white
    // while expanding bright specular highlights, bloom, sabers, and vivid chromatic emissives into HDR headroom.
    const float luma = dot(lin, float3(0.2126, 0.7152, 0.0722));
    const float peak = max(lin.r, max(lin.g, lin.b));
    const float lo = min(lin.r, min(lin.g, lin.b));
    const float chroma = peak > 1.0e-4 ? (peak - lo) / peak : 0.0;
    const float drive = lerp(luma, peak, 0.65 * chroma);
    const float t = smoothstep(0.62, 1.0, drive);
    const float max_ratio = max(peak_nits / max(paper_white, 1.0), 1.0);
    const float boost = 1.0 + (max_ratio - 1.0) * (t * t) * (0.30 + 0.70 * chroma);
    const float3 hdr_lin = lin * boost;

    if (mode == 2u) {
        const float3 bt2020 = max(rec709_to_rec2020(hdr_lin), 0.0) * (paper_white / 10000.0);
        return float4(linear_to_pq(bt2020), 1.0);
    }
    // scRGB extended linear: 1.0 = 80 nits.
    return float4(hdr_lin * (paper_white / 80.0), 1.0);
}
