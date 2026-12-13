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
    uint max_mip;       // highest mip level available in the half-size w / normal / color pyramids
};

Texture2D<float4> depth_w_texture : register(t0, space2);
SamplerState depth_w_sampler : register(s0, space2);
Texture2D<float4> color_texture : register(t1, space2);
SamplerState color_sampler : register(s1, space2);
Texture2D<float4> surroundings : register(t2, space2);
SamplerState surroundings_sampler : register(s2, space2);
Texture2D<float4> normal_texture : register(t3, space2);
SamplerState normal_sampler : register(s3, space2);

static const int slices = 3;
static const int steps = 4;
static const float pi = 3.14159265;

float2 pixel_of(int2 q) { return clamp(origin + (float2(q) + 0.5) * ratio, float2(low) + 0.5, float2(high) + 0.5); }

float2 pixel_of_mip(int2 q, int mip) {
    const float scale = float(1 << mip);
    return clamp(origin + (float2(q) + 0.5) * (ratio * scale), float2(low) + 0.5, float2(high) + 0.5);
}

float3 view_position(float2 pixel, float w) {
    return float3((pixel - center) * w / focal * float2(1.0, -1.0), w * z_scale);
}

float3 view_position_fast(float2 pixel, float w, float2 inv_focal) {
    return float3((pixel - center) * (w * inv_focal) * float2(1.0, -1.0), w * z_scale);
}

// XeGTAO_FastACos: within 0.0007 radians.
float fast_acos(float x) {
    const float ax = abs(x);
    const float r = (-0.156583 * ax + 1.57079633) * sqrt(max(1.0 - ax, 0.0));
    return x >= 0.0 ? r : pi - r;
}

// Antiderivative of sin(theta) * cos(theta - tn) for exact cosine-weighted slice solid-angle integration.
float slice_integral(float theta, float tn, float sin_tn) {
    return 0.25 * (-cos(2.0 * theta - tn) + 2.0 * theta * sin_tn);
}

float3 decode_srgb(float3 c) {
    const float3 x = saturate(c);
    return x * (x * (x * 0.305306011 + 0.682171111) + 0.012522878);
}

// Reads pre-convolved cosine-weighted linear hemispherical irradiance from the 3x2 irradiance atlas
// (effects_probe_irradiance.frag) in a single bilinear lookup along the bent normal.
float3 sample_probe_irradiance(float3 bent_nw) {
    return surroundings.SampleLevel(surroundings_sampler, surround_place(bent_nw, probe_side), 0.0).rgb;
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 q = int2(v.position.xy);
    const float w = depth_w_texture.Load(int3(q, 0)).r;
    if (w <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 pc = pixel_of(q);
    const float3 c0 = view_position(pc, w);
    const float3 view_dir = normalize(-c0);
    const float4 ns = normal_texture.Load(int3(q, 0));
    const float3 n = ns.a > 0.5 ? normalize(ns.xyz * 2.0 - 1.0) : view_dir;
    const int mip_limit = int(max_mip);
    const float mip_limit_f = float(mip_limit);
    const float2 half_max_uv = float2(half_high) + 0.5;
    const float2 half_min_uv = float2(0.5, 0.5);

    // 1. Horizon-occluded screen-space diffuse bounce (SSGI): anchor the search radius in world space (derived from
    // far_w when available) clamped to screen bounds so walking straight toward an element keeps indirect bounce reach
    // rock-steady instead of shrinking proportionally with w.
    const float max_screen = float(high.y - low.y + 1) * 0.34;
    const float base_screen = min(radius * 5.5, max_screen);
    const float world_target = far_w > 0.0 ? far_w * 0.095 : 0.0; // ~5.2m world-space GI reach (55m * 0.095)
    const float projected_screen = world_target > 0.0 ? world_target * abs(focal.y) / max(w, 1.0e-4) : base_screen;
    const float bounce_screen =
        world_target > 0.0 ? clamp(projected_screen, base_screen * 0.60, max_screen) : base_screen;
    const float half_radius = max(bounce_screen / max(ratio.y, 1.0e-4), 4.0);
    const float bounce_world = bounce_screen * w / max(abs(focal.y), 1.0e-4);
    const float bounce_world2 = bounce_world * bounce_world;
    const float inv_bounce_world = 1.0 / max(bounce_world, 1.0e-5);
    const float min_s = 1.5 / half_radius;
    const float2 half_max_q = float2(half_high);
    const float2 inv_half_max_q = 1.0 / max(half_max_q, float2(1.0, 1.0));
    const float em_mip_cap = min(mip_limit_f, 2.0);

    static const uint order[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const uint2 m = uint2(q) & 3u;
    const float2 noise = frac(0.5 + float(order[m.y * 4u + m.x]) * float2(0.75487766624669276, 0.56984029099805327));

    const float inv_fx = 1.0 / max(abs(focal.x), 1.0e-4);
    const float inv_fy = 1.0 / max(abs(focal.y), 1.0e-4);
    const float2 inv_focal = float2(1.0 / focal.x, 1.0 / focal.y);
    const float n_v = max(dot(n, view_dir), 0.0);

    float3 ssgi_sum = float3(0.0, 0.0, 0.0);
    float3 emit_sum = float3(0.0, 0.0, 0.0);
    float vis_sum = 0.0;
    float total_weight = 0.0;
    float3 bent_sum = float3(0.0, 0.0, 0.0);

    for (int slice = 0; slice < slices; ++slice) {
        const float phi = (float(slice) + noise.x) * (pi / float(slices));
        const float cphi = cos(phi);
        const float sphi = sin(phi);
        const float2 dir = float2(cphi, sphi) * half_radius;
        const float3 raw_t = float3(cphi * inv_fx, -sphi * inv_fy, 0.0);
        const float3 proj_t = raw_t - view_dir * dot(raw_t, view_dir);
        const float t2 = dot(proj_t, proj_t);
        const float3 slice_t = t2 > 1.0e-20 ? proj_t * rsqrt(t2) : float3(1.0, 0.0, 0.0);
        const float n_t = dot(n, slice_t);
        const float n_proj = max(length(float2(n_t, n_v)), 1.0e-4);
        const float inv_n_proj = 1.0 / n_proj;
        const float tn_pos = atan2(n_t, n_v);
        const float sin_tn_pos = n_t * inv_n_proj;
        const float cos_tn_pos = n_v * inv_n_proj;

        [unroll] for (int side_sign = -1; side_sign <= 1; side_sign += 2) {
            const float sign_f = float(side_sign);
            const float2 sdir = dir * sign_f;
            const float3 side_t = slice_t * sign_f;
            const float tn = tn_pos * sign_f;
            const float sin_tn = sin_tn_pos * sign_f;
            const float h_tan = clamp(tn + 0.5 * pi, 0.02, pi - 0.02);
            const float i0 = -0.25 * cos_tn_pos;
            const float max_arc = max(slice_integral(h_tan, tn, sin_tn) - i0, 0.0);
            float horizon = h_tan;
            float horizon_i = i0 + max_arc;
            // Require matte surfaces to rise slightly above the tangent plane so flat floors do not self-glow.
            const float emit_floor = max(h_tan - 0.07, 0.0);
            const float jitter = frac(noise.y + float(slice) * 0.37 + (side_sign > 0 ? 0.5 : 0.0));

            for (int step = 0; step < steps; ++step) {
                float s = (float(step) + jitter) / float(steps);
                s = max(s * s, min_s);
                const float2 step_off = sdir * s;
                const float2 sample_q = float2(q) + step_off;
                // Stop marching once the ray leaves the viewport instead of clamping onto bright edge pixels.
                if (sample_q.x < 0.0 || sample_q.y < 0.0 || sample_q.x > half_max_q.x || sample_q.y > half_max_q.y)
                    break;
                const int2 sq0 = clamp(int2(round(sample_q)), int2(0, 0), half_high);
                const float ws = depth_w_texture.Load(int3(sq0, 0)).r;
                const float step_len = half_radius * s;
                const float footprint = max(step_len * 0.55, 1.0);
                if (ws <= 0.0) {
                    // Sky-backed vivid emissives near a pillar or archway still radiate gentle close-range glow when
                    // unoccluded along this slice.
                    if (step <= 1 && horizon > 0.30 * pi) {
                        const float2 norm_q = sample_q * inv_half_max_q;
                        const float2 edge_d = min(norm_q, 1.0 - norm_q);
                        const float edge_fade = smoothstep(0.0, 0.12, min(edge_d.x, edge_d.y));
                        const float rad_mip_f = min(log2(footprint) + 0.5, em_mip_cap);
                        const float pad = min(0.5 * footprint * 1.414, 2.0);
                        const float2 color_uv =
                            clamp(sample_q + 0.5, min(half_min_uv + pad, half_max_uv), max(half_max_uv - pad, half_min_uv)) *
                            color_texel;
                        const float3 sky_rad =
                            decode_srgb(color_texture.SampleLevel(color_sampler, color_uv, rad_mip_f).rgb);
                        const float spk = max(sky_rad.r, max(sky_rad.g, sky_rad.b));
                        const float slo = min(sky_rad.r, min(sky_rad.g, sky_rad.b));
                        const float sch = spk > 1.0e-4 ? (spk - slo) / spk : 0.0;
                        const float sky_em = smoothstep(0.32, 0.76, spk) * smoothstep(0.35, 0.68, sch);
                        emit_sum += sky_rad * (sky_em * (1.0 - s) * 0.30 * edge_fade);
                    }
                    continue;
                }
                const float2 sp = pixel_of(sq0);
                const float3 ps = view_position_fast(sp, ws, inv_focal);
                const float3 delta = ps - c0;
                const float dist2 = dot(delta, delta);
                if (!(dist2 > 1.0e-6) || dist2 >= bounce_world2)
                    continue;
                const float inv_dist = rsqrt(dist2);
                const float dist = dist2 * inv_dist;
                const float3 L = delta * inv_dist;
                const float theta_s = fast_acos(clamp(dot(L, view_dir), -1.0, 1.0));
                const float prev_horizon = horizon;
                float dw = 0.0;
                if (theta_s < horizon) {
                    const float dist_fade = smoothstep(1.0, 0.25, dist * inv_bounce_world);
                    const float h_new = lerp(horizon, theta_s, dist_fade);
                    const float new_i = slice_integral(h_new, tn, sin_tn);
                    dw = max(horizon_i - new_i, 0.0) * n_proj;
                    horizon = h_new;
                    horizon_i = new_i;
                }
                // Skip samples hidden well behind a closer intervening wall/pillar, AND skip texture fetches completely
                // when the sample is neither above the emit_floor nor above the tangent emitter horizon.
                if (theta_s > prev_horizon + 0.14)
                    continue;
                const float above = smoothstep(h_tan + 0.20, h_tan - 0.05, theta_s);
                const bool want_ssgi = theta_s < emit_floor && dw > 0.005;
                if (!want_ssgi && above <= 0.0)
                    continue;
                const float2 norm_q = sample_q * inv_half_max_q;
                const float2 edge_d = min(norm_q, 1.0 - norm_q);
                const float edge_fade = smoothstep(0.0, 0.12, min(edge_d.x, edge_d.y));
                // Single depth-consistent trilinear radiance fetch (capped at mip 2 so mip-4 emitters never bleed
                // across foreground mip-0 depth edges during motion, saving 50% of color fetches).
                const float mip_f = clamp(log2(footprint), 0.0, mip_limit_f);
                const float rad_mip_f = min(mip_f + 0.5, em_mip_cap);
                const float pad = min(0.5 * footprint * 1.414, 2.0);
                const float2 color_uv =
                    clamp(sample_q + 0.5, min(half_min_uv + pad, half_max_uv), max(half_max_uv - pad, half_min_uv)) *
                    color_texel;
                const float3 raw_rad = decode_srgb(color_texture.SampleLevel(color_sampler, color_uv, rad_mip_f).rgb);
                const float peak = max(raw_rad.r, max(raw_rad.g, raw_rad.b));
                const float lo = min(raw_rad.r, min(raw_rad.g, raw_rad.b));
                const float chroma = peak > 1.0e-4 ? (peak - lo) / peak : 0.0;
                const float emit_core = smoothstep(0.32, 0.78, peak) * smoothstep(0.34, 0.72, chroma);
                if (emit_core > 0.0 && above > 0.0) {
                    const float r_norm = dist * inv_bounce_world;
                    const float att = smoothstep(1.0, 0.12, r_norm) / (1.0 + 4.5 * r_norm * r_norm);
                    emit_sum += raw_rad * (emit_core * att * above * edge_fade * (0.55 + 0.90 * chroma));
                }
                if (!want_ssgi)
                    continue;
                // Reject back-facing surfaces using the trilinearly prefiltered normal pyramid so light never leaks
                // through the back of a wall and never pops discontinuously across mip texels.
                const float4 ne_s = normal_texture.SampleLevel(normal_sampler, color_uv, min(mip_f, em_mip_cap));
                float facing = 1.0;
                if (ne_s.a > 0.25) {
                    const float3 n_emit = ne_s.xyz * 2.0 - 1.0;
                    const float ne2 = dot(n_emit, n_emit);
                    if (ne2 > 1.0e-4)
                        facing = smoothstep(-0.18, 0.12, dot(n_emit * rsqrt(ne2), -L));
                }
                // Vivid non-depth-writing glows borrow the surface normal behind them; let them radiate omnidirectionally.
                facing = lerp(facing, 1.0, emit_core);
                if (facing <= 0.0)
                    continue;
                // Deduplicate emitters already accumulated via emit_sum so vivid lamps don't double-count energy.
                const float chroma_boost = chroma * (0.40 + 0.65 * chroma);
                const float emissive = smoothstep(0.30, 0.78, peak) * (0.10 + 0.85 * chroma_boost);
                const float3 rad = raw_rad * (1.0 + 1.25 * emissive) * (1.0 - 0.65 * emit_core);
                ssgi_sum += rad * (dw * facing * edge_fade);
            }

            const float vis_arc = max(horizon_i - i0, 0.0) * n_proj;
            vis_sum += vis_arc;
            total_weight += max_arc * n_proj;
            const float open_angle = 0.5 * horizon;
            bent_sum += (view_dir * cos(open_angle) + side_t * sin(open_angle)) * vis_arc;
        }
    }

    const float inv_total = 1.0 / max(total_weight, 1.0e-4);
    const float hemi_vis = saturate(vis_sum * inv_total);
    const float3 emit_gi = emit_sum * (2.00 / float(slices * 2 * steps));
    float3 ssgi = ssgi_sum * (3.60 * inv_total) + emit_gi;
    const float ssgi_peak = max(ssgi.r, max(ssgi.g, ssgi.b));
    ssgi = ssgi / (1.0 + 0.90 * ssgi_peak);
    const float ssgi_luma = dot(ssgi, float3(0.2126, 0.7152, 0.0722));
    ssgi = max(lerp(float3(ssgi_luma, ssgi_luma, ssgi_luma), ssgi, 1.32), 0.0);

    // 2. Visibility-occluded 360-degree live probe bounce sampled along the bent normal, illuminating shadowed
    // surfaces and open geometry with true directional color from overhead lights, skies, and surrounding rooms.
    float3 env_bounce = float3(0.0, 0.0, 0.0);
    if (probe_side > 0.5 && hemi_vis > 1.0e-4) {
        const float bent2 = dot(bent_sum, bent_sum);
        const float3 bent_n = bent2 > 1.0e-12 ? normalize(lerp(n, bent_sum * rsqrt(bent2), 0.75)) : n;
        const float3 bent_nw =
            normalize(float3(dot(world_x.xyz, bent_n), dot(world_y.xyz, bent_n), dot(world_z.xyz, bent_n)));
        float3 hemi = sample_probe_irradiance(bent_nw);
        const float hemi_luma = dot(hemi, float3(0.2126, 0.7152, 0.0722));
        hemi = hemi / (1.0 + 0.70 * hemi_luma);
        const float comp_luma = dot(hemi, float3(0.2126, 0.7152, 0.0722));
        env_bounce = max(lerp(float3(comp_luma, comp_luma, comp_luma), hemi, 1.38), 0.0) * (0.27 * hemi_vis);
    }

    const float far_fade = far_w > 0.0 ? smoothstep(far_w, fade * far_w, w) : 1.0;
    const float3 total_bounce = (ssgi + env_bounce) * strength * far_fade;
    return float4(total_bounce, min(w * w_unit, 65000.0));
}
