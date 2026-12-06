// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's map bounce lighting estimator, drawn with fullscreen.vert into the top-left of a half-size
// rgba16_float texture (RGB = linear indirect irradiance, A = w * w_unit). Combines screen-space colored diffuse
// bounce (SSGI) from nearby bright/lit surfaces with directional hemispherical irradiance from the live 6-face
// 360-degree probe (surroundings).
#include "fullscreen.hlsli"
#include "surround.hlsli"

cbuffer Bounce : register(b0, space3) {
    float4 world_x;     // world normal row 0 from view_position normal
    float4 world_y;     // row 1
    float4 world_z;     // row 2
    float2 origin;      // target pixel origin of the scene region
    float2 ratio;       // target pixels per half-res texel
    float2 center;      // projection center in target pixels
    float2 focal;       // target pixels per unit x/w and y/w
    float2 color_texel; // 1 / main color target size
    float w_unit;       // half-float depth packing scale
    float z_scale;      // 1 / abs(p32)
    float radius;       // base occlusion radius in target pixels
    float far_w;        // far plane w; 0 = no fade
    float fade;         // fade start share of far_w
    float strength;     // overall bounce scale
    int2 low;           // region min pixel
    int2 high;          // region max pixel
    int2 half_high;     // half-res max texel
    float probe_side;   // probe face texels; 0 when no live probe is ready
    float pad0;
};

Texture2D<float4> depth_w_texture : register(t0, space2);
SamplerState depth_w_sampler : register(s0, space2);
Texture2D<float4> color_texture : register(t1, space2);
SamplerState color_sampler : register(s1, space2);
Texture2D<float4> surroundings : register(t2, space2);
SamplerState surroundings_sampler : register(s2, space2);

static const int slices = 8;
static const int steps = 3;
static const float pi = 3.14159265;

float w_at(int2 q) { return depth_w_texture.Load(int3(q, 0)).r; }

float2 pixel_of(int2 q) { return clamp(origin + (float2(q) + 0.5) * ratio, float2(low) + 0.5, float2(high) + 0.5); }

float3 view_position(float2 pixel, float w) {
    return float3((pixel - center) * w / focal * float2(1.0, -1.0), w * z_scale);
}

// Plane-aware surface tangent along one screen axis, matching effects_occlusion.frag.hlsl so slanted floors and walls
// never facet.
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

float3 decode_srgb(float3 c) { return pow(max(saturate(c), 0.0), 2.2); }

// Smooth hemispherical face average from one tile of the 6-face probe atlas (4x4 uniform interior taps so moving
// lights never flash when crossing probe pixels).
float3 sample_face_irradiance(uint face) {
    static const float pts[4] = {0.14, 0.38, 0.62, 0.86};
    const float fx = float(face % 3u);
    const float fy = float(face / 3u);
    float3 sum = float3(0.0, 0.0, 0.0);
    float total = 0.0;
    [unroll] for (int y = 0; y < 4; ++y) {
        [unroll] for (int x = 0; x < 4; ++x) {
            const float2 uv = float2((fx + pts[x]) / 3.0, (fy + pts[y]) * 0.5);
            const float4 s = surroundings.SampleLevel(surroundings_sampler, uv, 0.0);
            if (s.a > 0.0) {
                sum += decode_srgb(s.rgb);
                total += 1.0;
            }
        }
    }
    return total > 0.0 ? sum / total : float3(0.0, 0.0, 0.0);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 q = int2(v.position.xy);
    const float w = w_at(q);
    if (w <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 pc = pixel_of(q);
    const float3 c0 = view_position(pc, w);
    float3 n = cross(side(q, int2(1, 0), c0, w), side(q, int2(0, 1), c0, w));
    const float nn = dot(n, n);
    n = nn > 1.0e-20 ? n * rsqrt(nn) : -normalize(c0);
    if (dot(n, c0) > 0.0)
        n = -n;

    // 1. Screen-space colored diffuse bounce (SSGI) over a local reach (~4.0x AO radius, capped to 22% viewport height)
    // reading the prefiltered half-res scene color so specular edges do not shimmer or flicker.
    const float bounce_screen = min(radius * 4.0, float(high.y - low.y + 1) * 0.22);
    const float half_radius = max(bounce_screen / max(ratio.y, 1.0e-4), 4.0);
    const float bounce_world = bounce_screen * w / max(abs(focal.y), 1.0e-4);
    const float min_s = 1.6 / half_radius;

    static const uint order[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const uint2 m = uint2(q) & 3u;
    const float2 noise = frac(0.5 + float(order[m.y * 4u + m.x]) * float2(0.75487766624669276, 0.56984029099805327));

    float3 ssgi_sum = float3(0.0, 0.0, 0.0);
    [unroll] for (int slice = 0; slice < slices; ++slice) {
        const float phi = (float(slice) + noise.x) * (pi / float(slices));
        const float2 dir = float2(cos(phi), sin(phi)) * half_radius;
        [unroll] for (int side_sign = -1; side_sign <= 1; side_sign += 2) {
            const float2 sdir = dir * float(side_sign);
            [unroll] for (int step = 0; step < steps; ++step) {
                const float jitter = frac(noise.y + float(slice) * 0.37 + float(side_sign > 0 ? 0.5 : 0.0));
                float s = (float(step) + jitter) / float(steps);
                s = max(s * s, min_s);
                const int2 sq = clamp(int2(round(float2(q) + sdir * s)), int2(0, 0), half_high);
                const float ws = w_at(sq);
                if (ws <= 0.0)
                    continue;
                const float2 sp = pixel_of(sq);
                const float3 ps = view_position(sp, ws);
                const float3 delta = ps - c0;
                const float dist2 = dot(delta, delta);
                if (!(dist2 > 1.0e-6) || dist2 >= bounce_world * bounce_world)
                    continue;
                const float dist = sqrt(dist2);
                const float3 L = delta / dist;
                // Require the emitter to sit clearly in front of the tangent plane so flat floors do not self-glow.
                const float ndotl = saturate((dot(n, L) - 0.08) / 0.92);
                if (ndotl <= 0.0)
                    continue;
                const float fall = pow(saturate(1.0 - dist / bounce_world), 1.25);
                const float3 raw_rad =
                    decode_srgb(color_texture.SampleLevel(color_sampler, (float2(sq) + 0.5) * color_texel, 0.0).rgb);
                // Soft-compress extreme emitters so a single neon strip or highlight cannot flash or blow out nearby
                // geometry, while preserving strong colored bounce from bright surfaces.
                const float luma = dot(raw_rad, float3(0.2126, 0.7152, 0.0722));
                const float3 rad = raw_rad / (1.0 + 0.15 * luma);
                ssgi_sum += rad * (ndotl * fall);
            }
        }
    }
    // Hemisphere normalization with soft compression for grounded, non-overexposed local color bleed.
    float3 ssgi = ssgi_sum * (7.2 / float(slices * steps * 2));
    ssgi = ssgi / (1.0 + 0.45 * ssgi);
    const float ssgi_luma = dot(ssgi, float3(0.2126, 0.7152, 0.0722));
    ssgi = max(lerp(float3(ssgi_luma, ssgi_luma, ssgi_luma), ssgi, 1.30), 0.0);

    // 2. Gentle 360-degree live probe directional environment bounce (cosine-lobe ambient cube across all 6 faces),
    // compressed so bright outdoor/indoor probes subtly tint shadows without washing out already-lit scenes.
    float3 env_bounce = float3(0.0, 0.0, 0.0);
    if (probe_side > 0.5) {
        const float3 nw = normalize(float3(dot(world_x.xyz, n), dot(world_y.xyz, n), dot(world_z.xyz, n)));
        float3 faces[6];
        float3 face_sum = float3(0.0, 0.0, 0.0);
        [unroll] for (uint f = 0u; f < 6u; ++f) {
            faces[f] = sample_face_irradiance(f);
            face_sum += faces[f];
        }
        float3 axis[6];
        [unroll] for (uint f = 0u; f < 6u; ++f) axis[f] = (1.5 * faces[f] + 0.5 * (face_sum - faces[f ^ 1u])) * 0.25;
        const float3 w3 = nw * nw;
        float3 hemi = w3.x * axis[nw.x >= 0.0 ? 0u : 1u] + w3.y * axis[nw.y >= 0.0 ? 2u : 3u] +
                      w3.z * axis[nw.z >= 0.0 ? 4u : 5u];
        const float hemi_luma = dot(hemi, float3(0.2126, 0.7152, 0.0722));
        hemi = hemi / (1.0 + 0.65 * hemi_luma);
        const float comp_luma = dot(hemi, float3(0.2126, 0.7152, 0.0722));
        env_bounce = max(lerp(float3(comp_luma, comp_luma, comp_luma), hemi, 1.22), 0.0) * 0.12;
    }

    const float far_fade = far_w > 0.0 ? smoothstep(far_w, fade * far_w, w) : 1.0;
    const float3 total_bounce = (ssgi + env_bounce) * strength * far_fade;
    return float4(total_bounce, min(w * w_unit, 65000.0));
}
