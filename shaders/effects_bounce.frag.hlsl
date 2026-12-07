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
static const int steps = 4;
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

// Fast 1-ring plane tangent for emitter front-face testing during SSGI horizon stepping.
float3 side_fast(int2 q, int2 axis, float3 c, float w) {
    const int2 a = clamp(q + axis, int2(0, 0), half_high);
    const int2 b = clamp(q - axis, int2(0, 0), half_high);
    const float wa = w_at(a);
    const float wb = w_at(b);
    const bool use_a = wa > 0.0 && any(a != q) && abs(wa - w) <= 0.08 * w;
    const bool use_b = wb > 0.0 && any(b != q) && abs(wb - w) <= 0.08 * w;
    if (use_a && (!use_b || abs(wa - w) <= abs(wb - w)))
        return view_position(pixel_of(a), wa) - c;
    if (use_b)
        return c - view_position(pixel_of(b), wb);
    return float3(0.0, 0.0, 0.0);
}

// Antiderivative of sin(theta) * cos(theta - tn) for exact cosine-weighted slice solid-angle integration.
float slice_integral(float theta, float tn) { return 0.25 * (-cos(2.0 * theta - tn) + 2.0 * theta * sin(tn)); }

float3 decode_srgb(float3 c) { return pow(max(saturate(c), 0.0), 2.2); }

// Cosine-weighted hemispherical irradiance from the live 6-face probe oriented along the bent normal. Skips back-facing
// probe taps before sampling so all 6 faces contribute smoothly at half the texture fetch cost.
float3 sample_probe_irradiance(float3 bent_nw) {
    static const float pts[4] = {0.14, 0.38, 0.62, 0.86};
    float3 sum = float3(0.0, 0.0, 0.0);
    float total = 0.0;
    [unroll] for (uint face = 0u; face < 6u; ++face) {
        const float fx = float(face % 3u);
        const float fy = float(face / 3u);
        [unroll] for (int y = 0; y < 4; ++y) {
            [unroll] for (int x = 0; x < 4; ++x) {
                const float2 st = float2(pts[x], pts[y]) * 2.0 - 1.0;
                const float3 raw_d = surround_direction(face, st);
                const float inv_r2 = 1.0 / dot(raw_d, raw_d);
                const float inv_r = sqrt(inv_r2);
                const float nd = dot(raw_d, bent_nw) * inv_r;
                if (nd <= 0.0)
                    continue;
                const float2 uv = float2((fx + pts[x]) / 3.0, (fy + pts[y]) * 0.5);
                const float4 s = surroundings.SampleLevel(surroundings_sampler, uv, 0.0);
                if (s.a > 0.0) {
                    const float w_tap = nd * inv_r2 * inv_r;
                    sum += decode_srgb(s.rgb) * w_tap;
                    total += w_tap;
                }
            }
        }
    }
    return total > 1.0e-5 ? sum / total : float3(0.0, 0.0, 0.0);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 q = int2(v.position.xy);
    const float w = w_at(q);
    if (w <= 0.0)
        return float4(0.0, 0.0, 0.0, 0.0);
    const float2 pc = pixel_of(q);
    const float3 c0 = view_position(pc, w);
    const float3 view_dir = normalize(-c0);
    float3 n = cross(side(q, int2(1, 0), c0, w), side(q, int2(0, 1), c0, w));
    const float nn = dot(n, n);
    n = nn > 1.0e-20 ? n * rsqrt(nn) : view_dir;
    if (dot(n, c0) > 0.0)
        n = -n;

    // 1. Horizon-occluded screen-space diffuse bounce (SSGI): march strictly outward along 8 slices x 2 sides, tracking
    // the horizon elevation in each slice plane so intervening walls, pillars, and ledges block indirect light behind
    // them instead of leaking through. The same horizon angles yield hemispherical visibility and a bent normal for the
    // 360-degree probe bounce.
    const float bounce_screen = min(radius * 4.5, float(high.y - low.y + 1) * 0.25);
    const float half_radius = max(bounce_screen / max(ratio.y, 1.0e-4), 4.0);
    const float bounce_world = bounce_screen * w / max(abs(focal.y), 1.0e-4);
    const float min_s = 1.6 / half_radius;

    static const uint order[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const uint2 m = uint2(q) & 3u;
    const float2 noise = frac(0.5 + float(order[m.y * 4u + m.x]) * float2(0.75487766624669276, 0.56984029099805327));

    const float inv_fx = 1.0 / max(abs(focal.x), 1.0e-4);
    const float inv_fy = 1.0 / max(abs(focal.y), 1.0e-4);
    const float n_v = max(dot(n, view_dir), 0.0);

    float3 ssgi_sum = float3(0.0, 0.0, 0.0);
    float vis_sum = 0.0;
    float total_weight = 0.0;
    float3 bent_sum = float3(0.0, 0.0, 0.0);

    [unroll] for (int slice = 0; slice < slices; ++slice) {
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

        [unroll] for (int side_sign = -1; side_sign <= 1; side_sign += 2) {
            const float sign_f = float(side_sign);
            const float2 sdir = dir * sign_f;
            const float3 side_t = slice_t * sign_f;
            const float tn = atan2(n_t * sign_f, n_v);
            const float h_tan = clamp(tn + 0.5 * pi, 0.02, pi - 0.02);
            const float i0 = slice_integral(0.0, tn);
            const float max_arc = max(slice_integral(h_tan, tn) - i0, 0.0);
            float horizon = h_tan;
            float horizon_i = i0 + max_arc;
            // Require emitters to rise slightly above the tangent plane so flat floors do not self-glow.
            const float emit_floor = max(h_tan - 0.07, 0.0);
            const float jitter = frac(noise.y + float(slice) * 0.37 + (side_sign > 0 ? 0.5 : 0.0));

            [unroll] for (int step = 0; step < steps; ++step) {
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
                const float theta_s = acos(clamp(dot(L, view_dir), -1.0, 1.0));
                if (theta_s >= horizon)
                    continue;
                // Radiance per steradian is invariant along a ray; solid angle dw already accounts for 1/r^2 and
                // emitter foreshortening, so only taper gently near the finite screen-space search boundary.
                const float dist_fade = smoothstep(1.0, 0.25, dist / bounce_world);
                const float h_new = lerp(horizon, theta_s, dist_fade);
                const float new_i = slice_integral(h_new, tn);
                const float dw = max(horizon_i - new_i, 0.0) * n_proj;
                horizon = h_new;
                horizon_i = new_i;
                if (theta_s >= emit_floor || dw <= 1.0e-6)
                    continue;
                // Reject back-facing surfaces so light never leaks through the back of a wall, while keeping solid
                // walls as occluders (horizon already advanced above) and keeping full radiance on front faces.
                float3 n_emit = cross(side_fast(sq, int2(1, 0), ps, ws), side_fast(sq, int2(0, 1), ps, ws));
                const float ne2 = dot(n_emit, n_emit);
                float facing = 1.0;
                if (ne2 > 1.0e-20) {
                    n_emit *= rsqrt(ne2);
                    if (dot(n_emit, ps) > 0.0)
                        n_emit = -n_emit;
                    facing = smoothstep(-0.15, 0.10, dot(n_emit, -L));
                }
                if (facing <= 0.0)
                    continue;
                const float3 raw_rad =
                    decode_srgb(color_texture.SampleLevel(color_sampler, (float2(sq) + 0.5) * color_texel, 0.0).rgb);
                // Soft-compress extreme emitters so bright neon strips or highlights give rich colored bounce without
                // blowing out nearby geometry.
                const float luma = dot(raw_rad, float3(0.2126, 0.7152, 0.0722));
                const float3 rad = raw_rad / (1.0 + 0.14 * luma);
                ssgi_sum += rad * (dw * facing);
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
    float3 ssgi = ssgi_sum * (3.2 * inv_total);
    ssgi = ssgi / (1.0 + 0.42 * ssgi);
    const float ssgi_luma = dot(ssgi, float3(0.2126, 0.7152, 0.0722));
    ssgi = max(lerp(float3(ssgi_luma, ssgi_luma, ssgi_luma), ssgi, 1.28), 0.0);

    // 2. Visibility-occluded 360-degree live probe bounce sampled along the bent normal, so crevices and undersides of
    // overhangs stay grounded while open surfaces catch directional color from overhead lights, skies, and rooms.
    float3 env_bounce = float3(0.0, 0.0, 0.0);
    if (probe_side > 0.5 && hemi_vis > 1.0e-4) {
        const float bent2 = dot(bent_sum, bent_sum);
        const float3 bent_n = bent2 > 1.0e-12 ? normalize(lerp(n, bent_sum * rsqrt(bent2), 0.75)) : n;
        const float3 bent_nw =
            normalize(float3(dot(world_x.xyz, bent_n), dot(world_y.xyz, bent_n), dot(world_z.xyz, bent_n)));
        float3 hemi = sample_probe_irradiance(bent_nw);
        const float hemi_luma = dot(hemi, float3(0.2126, 0.7152, 0.0722));
        hemi = hemi / (1.0 + 0.60 * hemi_luma);
        const float comp_luma = dot(hemi, float3(0.2126, 0.7152, 0.0722));
        env_bounce = max(lerp(float3(comp_luma, comp_luma, comp_luma), hemi, 1.22), 0.0) * (0.17 * hemi_vis);
    }

    const float far_fade = far_w > 0.0 ? smoothstep(far_w, fade * far_w, w) : 1.0;
    const float3 total_bounce = (ssgi + env_bounce) * strength * far_fade;
    return float4(total_bounce, min(w * w_unit, 65000.0));
}
