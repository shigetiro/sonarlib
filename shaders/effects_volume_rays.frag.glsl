// SPDX-License-Identifier: GPL-3.0-or-later
// Decoupled 3D froxel ray-traced visibility volume for Stage 3 effects (SL_LIGHTING_IMPROVED_EFFECTS +
// SL_SHADOWS_RAYS): renders a 160x90x32 frustum volume packed as 4x8 tiles into a 640x720 rg16_float 2D atlas.
//
// Each froxel computes:
//   R = V_key: deterministic adaptive 4->8 tap Poisson-cone ray-traced sun visibility against CASTS | OCCLUDES
//   G = V_pt:  deterministic adaptive 2->4 tap area-light ray-traced visibility toward the strongest shadow-casting
//              binned dynamic point light in that froxel's clustered light cell against OCCLUDES
//
// Effect fragments trilinearly sample this volume across their 3 volumetric depth slices (-d_step, 0, +d_step),
// eliminating per-fragment ray traversal and decoupling RT shadow cost completely from effect overdraw.
//
// Set 2: binding 0 soft_depth (opaque 1x scene depth, nearest clamp); binding 1 binned lights buffer; bindings 2..3
// ray cutout records and words (ray_cutouts.hpp); binding 4 TLAS. Set 3: binding 0 VolumeRays uniform block.
#version 460
#extension GL_EXT_ray_query : require

layout(set = 2, binding = 0) uniform sampler2D soft_depth;
layout(set = 2, binding = 1, std430) readonly buffer Lights { uint light_words[]; };
layout(set = 2, binding = 2, std430) readonly buffer CutoutRecords { uint cutout_records[]; };
layout(set = 2, binding = 3, std430) readonly buffer CutoutWords { uint cutout_words[]; };
layout(set = 2, binding = 4) uniform accelerationStructureEXT scene;

layout(set = 3, binding = 0, std140) uniform VolumeRays {
    vec4 eye_map;    // (sx, ox, sy, oy): pixel -> eye xy / w
    vec4 depth_a;    // (inv_target_w, inv_target_h, z_scale, z_bias)
    vec4 depth_b;    // (numerator, p32, p22, min_depth)
    vec4 depth_c;    // (scale, world_meter, target_w, target_h)
    vec4 volume_cfg; // (w_near, has_key, ray_traced_pts, uintBitsToFloat(lights_slot))
    vec4 world_x;    // eye -> world row 0
    vec4 world_y;    // eye -> world row 1
    vec4 world_z;    // eye -> world row 2
    vec4 ray_lift;   // (depth_share, least, reach, 0)
    vec4 ray_toward; // unit direction toward key light in world space
    vec4 ray_across; // tangent across scaled by key angular spread
    vec4 ray_up;     // tangent up scaled by key angular spread
    vec4 disc[4];    // first 8 Poisson disc taps (2 pairs per vec4)
};

layout(location = 0) out vec4 result;

const uint hit_none = 0xFFFFFFFFu;
const uint cutout_record_words = 20u;
const uint hit_vertex_words = 6u;
const uint cutout_vertex_alpha = 16u;
const uint light_header_rows = 8u;
const uint mask_casts_occludes = 0xC0u; // SL_RAY_MASK_CASTS_SHADOWS (0x40) | SL_RAY_MASK_OCCLUDES (0x80)
const uint mask_occludes = 0x80u;       // SL_RAY_MASK_OCCLUDES

const int tile_w = 160;
const int tile_h = 90;
const int tiles_x = 4;

float wrapped_coord(float x, uint wrap) {
    if (wrap == 1u)
        return clamp(x, 0.0, 1.0);
    if (wrap == 2u) {
        const float twice = x - 2.0 * floor(x * 0.5);
        return twice > 1.0 ? 2.0 - twice : twice;
    }
    return x - floor(x);
}

uint alpha_product(uint a, uint b) { return (a * (b + (b >> 7u))) >> 8u; }

// Exact GLSL mirror of material_lowering.cpp cutout_candidate_passes() (ray_cutouts.hpp).
bool cutout_candidate_passes(uint custom_id, uint tri, vec2 bary) {
    const uint rec = (custom_id & 0x3FFFFFu) * cutout_record_words;
    const uint attributes = cutout_records[rec + 0u];
    const uint indices = cutout_records[rec + 1u];
    const uint first = cutout_records[rec + 2u];
    const uint mask = cutout_records[rec + 3u];
    const uint size = cutout_records[rec + 4u];
    const uint flags = cutout_records[rec + 5u];
    const float m00 = uintBitsToFloat(cutout_records[rec + 6u]);
    const float m01 = uintBitsToFloat(cutout_records[rec + 7u]);
    const float m02 = uintBitsToFloat(cutout_records[rec + 8u]);
    const float m10 = uintBitsToFloat(cutout_records[rec + 9u]);
    const float m11 = uintBitsToFloat(cutout_records[rec + 10u]);
    const float m12 = uintBitsToFloat(cutout_records[rec + 11u]);

    const float w[3] = float[3](1.0 - bary.x - bary.y, bary.x, bary.y);
    const bool indexed = indices != hit_none;
    const uint base = first + tri * 3u;
    float s = 0.0, t = 0.0, alpha = 0.0;
    for (uint k = 0u; k < 3u; ++k) {
        const uint elem = base + k;
        const uint vtx = indexed ? cutout_words[indices + elem] : elem;
        const uint at = attributes + vtx * hit_vertex_words;
        s += w[k] * uintBitsToFloat(cutout_words[at + 3u]);
        t += w[k] * uintBitsToFloat(cutout_words[at + 4u]);
        alpha += w[k] * float(cutout_words[at + 5u] >> 24u);
    }

    const float u = wrapped_coord(m00 * s + m01 * t + m02, flags & 3u);
    const float v = wrapped_coord(m10 * s + m11 * t + m12, (flags >> 2u) & 3u);
    const uint width = size & 0xFFFFu;
    const uint height = size >> 16u;
    uint a = 255u;
    if (mask != hit_none && width > 0u && height > 0u) {
        const uint x = min(uint(u * float(width)), width - 1u);
        const uint y = min(uint(v * float(height)), height - 1u);
        const uint texel = y * width + x;
        const uint wd = cutout_words[mask + (texel >> 2u)];
        a = (wd >> ((texel & 3u) << 3u)) & 255u;
    }
    if ((flags & cutout_vertex_alpha) != 0u) {
        const uint va = uint(roundEven(clamp(alpha, 0.0, 255.0)));
        a = alpha_product(a, va);
    }
    a = alpha_product(a, (flags >> 8u) & 255u);
    const uint pass_word = cutout_records[rec + 12u + (a >> 5u)];
    return ((pass_word >> (a & 31u)) & 1u) != 0u;
}

bool trace_any_hit(vec3 orig, vec3 dir, float tmax, uint mask) {
    if (!(tmax > 0.0))
        return false;
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, scene, gl_RayFlagsTerminateOnFirstHitEXT, mask, orig, 0.0, dir, tmax);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            const uint cid = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false));
            const uint tri = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
            const vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
            if (cutout_candidate_passes(cid, tri, bary))
                rayQueryConfirmIntersectionEXT(rq);
        }
    }
    return rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

vec4 light_row(uint word_idx) {
    return vec4(uintBitsToFloat(light_words[word_idx + 0u]), uintBitsToFloat(light_words[word_idx + 1u]),
                uintBitsToFloat(light_words[word_idx + 2u]), uintBitsToFloat(light_words[word_idx + 3u]));
}

float eval_light_falloff(float d2, float reach2, float kind) {
    const float x2 = d2 / max(reach2, 1e-6);
    const float window = max(0.0, 1.0 - x2);
    const float spread = 1.0 + (kind == 0.0 ? 15.0 : 10.0) * x2;
    return (window * window) / spread;
}

float phase_fn(float cos_th) {
    const float g_val = 0.40;
    const float g2 = g_val * g_val;
    const float denom = max(1.0 + g2 - 2.0 * g_val * cos_th, 0.08);
    return 0.75 + 0.25 * (1.0 - g2) / (denom * sqrt(denom));
}

bool sample_scene_w(vec2 uv, out float w_out) {
    const float z = textureLod(soft_depth, clamp(uv, vec2(0.0), vec2(1.0)), 0.0).r;
    const float ndc = (z - depth_b.w) * depth_c.x;
    if (!(ndc < 1.0)) {
        w_out = 0.0;
        return false;
    }
    const float denom = ndc * depth_b.y - depth_b.z;
    const float safe_d = abs(denom) > 1e-6 ? denom : 1e-6;
    const float w = depth_b.x / safe_d;
    if (w > 0.0 && w < 3.0e38) {
        w_out = w;
        return true;
    }
    w_out = 0.0;
    return false;
}

vec2 disc_offset(uint j) {
    const vec4 dr = disc[j >> 1u];
    return ((j & 1u) != 0u) ? dr.zw : dr.xy;
}

void main() {
    const int px = int(floor(gl_FragCoord.x));
    const int py = int(floor(gl_FragCoord.y));
    const int tx = px / tile_w;
    const int ty = py / tile_h;
    const int iz = ty * tiles_x + tx;
    const int ix = px - tx * tile_w;
    const int iy = py - ty * tile_h;

    const float lu = (float(ix) + 0.5) / float(tile_w);
    const float lv = (float(iy) + 0.5) / float(tile_h);
    const float z_scale = max(depth_a.z, 1e-5);
    const float w_near = max(volume_cfg.x, 1e-4);
    const float wm = max(depth_c.y, 1e-4);

    const float w_slice = w_near * exp2(float(iz) / z_scale);
    const float w_prev = iz > 0 ? w_near * exp2(float(iz - 1) / z_scale) : 0.0;

    // Conservative 4-corner opaque depth check so foreground silhouettes never cull background mist behind them.
    const vec2 half_cell = vec2(0.5 / float(tile_w), 0.5 / float(tile_h));
    float max_scene_w = 0.0;
    bool any_sky = false;
    for (int c = 0; c < 4; ++c) {
        const vec2 off = vec2((c & 1) != 0 ? half_cell.x : -half_cell.x, (c & 2) != 0 ? half_cell.y : -half_cell.y);
        float sw = 0.0;
        if (sample_scene_w(vec2(lu, lv) + off, sw))
            max_scene_w = max(max_scene_w, sw);
        else
            any_sky = true;
    }
    // Skip tracing slices strictly behind opaque geometry (prev slice already past max_scene_w); both sun and local
    // point lights are occluded inside solid geometry so back-side trilinear taps never leak light through pillars.
    if (!any_sky && w_prev > max_scene_w + 0.25 * wm) {
        result = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    // Clamp the first slice straddling behind an opaque surface just in front of it so trilinear interpolation
    // of foreground effects never bleeds shadows or bright values from inside a solid wall.
    float w_eval = w_slice;
    if (!any_sky && w_eval > max_scene_w)
        w_eval = max(max_scene_w - 0.12 * wm, w_near);

    const float fx = lu * depth_c.z;
    const float fy = lv * depth_c.w;
    const float ex = (fx * eye_map.x + eye_map.y) * w_eval;
    const float ey = (fy * eye_map.z + eye_map.w) * w_eval;
    const float safe_p32 = abs(depth_b.y) > 1e-6 ? depth_b.y : -1.0;
    const float ez = w_eval / safe_p32;
    const vec3 eye_pos = vec3(ex, ey, ez);
    const float eye_len2 = max(dot(eye_pos, eye_pos), 1e-8);
    const vec3 view_dir = eye_pos * inversesqrt(eye_len2);

    const vec3 world_pos =
        vec3(dot(world_x, vec4(eye_pos, 1.0)), dot(world_y, vec4(eye_pos, 1.0)), dot(world_z, vec4(eye_pos, 1.0)));

    // 1) Adaptive deterministic 4->8 tap Poisson-cone sun visibility V_key with deterministic per-slice rotation.
    float v_key = 0.0;
    if (volume_cfg.y > 0.5) {
        const float origin_lift = max(abs(ez) * 0.004, ray_lift.y * 1.5);
        const vec3 from_w = world_pos + ray_toward.xyz * origin_lift;
        const float reach = ray_lift.z;
        const float spread = 2.0;
        const int sr = iz % 3;
        const float cs = sr == 0 ? 1.0 : (sr == 1 ? 0.70710678 : 0.92387953);
        const float sn = sr == 0 ? 0.0 : (sr == 1 ? 0.70710678 : 0.38268343);
        int hits4 = 0;
        for (uint j = 0u; j < 4u; ++j) {
            const vec2 o = disc_offset(j) * spread;
            const vec2 ro = vec2(o.x * cs - o.y * sn, o.x * sn + o.y * cs);
            const vec3 d = ray_toward.xyz + ray_across.xyz * ro.x + ray_up.xyz * ro.y;
            if (trace_any_hit(from_w, d, reach, mask_casts_occludes))
                ++hits4;
        }
        if (hits4 == 0) {
            v_key = 1.0;
        } else if (hits4 == 4) {
            v_key = 0.0;
        } else {
            int hits = hits4;
            for (uint j = 4u; j < 8u; ++j) {
                const vec2 o = disc_offset(j) * spread;
                const vec2 ro = vec2(o.x * cs - o.y * sn, o.x * sn + o.y * cs);
                const vec3 d = ray_toward.xyz + ray_across.xyz * ro.x + ray_up.xyz * ro.y;
                if (trace_any_hit(from_w, d, reach, mask_casts_occludes))
                    ++hits;
            }
            v_key = clamp(1.0 - float(hits) * 0.125, 0.0, 1.0);
        }
    }

    // 2) Adaptive deterministic 2->4 tap area occlusion V_pt for the strongest binned shadow-casting point light.
    float v_pt = 1.0;
    if (volume_cfg.z > 0.5) {
        const uint view_slot = floatBitsToUint(volume_cfg.w);
        const uint header = light_words[view_slot];
        const uint h4 = header * 4u;
        const vec4 m0 = light_row(h4);
        const vec4 m1 = light_row(h4 + 4u);
        const vec4 m3 = light_row(h4 + 8u);
        const vec4 slices = light_row(h4 + 12u);
        const uint ray_stops = light_words[h4 + 14u];
        const uint l_words = light_words[h4 + (light_header_rows - 1u) * 4u + 0u];
        const uint c_words = light_words[h4 + (light_header_rows - 1u) * 4u + 1u];
        const uint i_words = light_words[h4 + (light_header_rows - 1u) * 4u + 2u];
        const uint dims = light_words[h4 + (light_header_rows - 1u) * 4u + 3u];
        const uint nx = dims & 255u;
        const uint ny = (dims >> 8u) & 255u;
        const uint nz = (dims >> 16u) & 255u;
        if (nx > 0u && ny > 0u && nz > 0u) {
            const vec4 ep4 = vec4(eye_pos, 1.0);
            const float gw = max(dot(m3, ep4), 1e-6);
            const uint cx = min(uint(clamp(dot(m0, ep4) / gw, 0.0, float(nx - 1u))), nx - 1u);
            const uint cy = min(uint(clamp(dot(m1, ep4) / gw, 0.0, float(ny - 1u))), ny - 1u);
            const uint cz = min(uint(clamp(log2(gw) * slices.x + slices.y, 0.0, float(nz - 1u))), nz - 1u);
            const uint cell_word = light_words[c_words + (cz * ny + cy) * nx + cx];
            const uint first = cell_word & ((1u << 23u) - 1u);
            const uint count = cell_word >> 23u;

            float best_score = 0.0;
            vec3 best_d = vec3(0.0);
            float best_reach = 0.0;
            float best_stop = 0.0;
            for (uint li = 0u; li < count; ++li) {
                const uint k = first + li;
                const uint idx_word = light_words[i_words + (k >> 2u)];
                const uint lidx = (idx_word >> ((k & 3u) << 3u)) & 255u;
                const uint l8 = l_words + lidx * 8u;
                const vec4 place = light_row(l8);
                const vec3 d = place.xyz - eye_pos;
                const float d2 = dot(d, d);
                const float reach = place.w;
                const float reach2 = reach * reach;
                if (d2 < reach2) {
                    const float stop = uintBitsToFloat(light_words[ray_stops + lidx]);
                    if (stop >= 0.0) {
                        const vec4 lcol = light_row(l8 + 4u);
                        const float falloff = eval_light_falloff(d2, reach2, lcol.w);
                        const float ph = d2 > 1e-10 ? phase_fn(dot(view_dir, d * inversesqrt(d2))) : 1.0;
                        const vec3 contrib = lcol.rgb * (falloff * ph);
                        const float score = dot(contrib, vec3(0.2126, 0.7152, 0.0722));
                        if (score > best_score) {
                            best_score = score;
                            best_d = d;
                            best_reach = reach;
                            best_stop = stop;
                        }
                    }
                }
            }
            if (best_score > 1e-4) {
                const float radius = max(0.015 * best_reach, best_stop);
                const float dlen = max(length(best_d), 1e-6);
                const float end_f = 1.0 - radius / dlen;
                if (end_f > 0.0) {
                    const vec3 way = vec3(dot(world_x.xyz, best_d), dot(world_y.xyz, best_d), dot(world_z.xyz, best_d));
                    const float wlen2 = max(dot(way, way), 1e-12);
                    const float wlen = sqrt(wlen2);
                    const vec3 wdir = way * inversesqrt(wlen2);
                    const vec3 ref = abs(wdir.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
                    const vec3 t1 = normalize(cross(ref, wdir));
                    const vec3 t2 = cross(wdir, t1);
                    const float src_r = clamp(max(radius * 0.55, wlen * 0.03), 0.0, wlen * 0.14);
                    const vec2 offs[4] = vec2[4](vec2(0.42, 0.18), vec2(-0.42, -0.18), vec2(-0.22, 0.64),
                                                 vec2(0.34, -0.86));
                    const int psr = iz % 3;
                    const float pcs = psr == 0 ? 1.0 : (psr == 1 ? 0.5 : -0.5);
                    const float psn = psr == 0 ? 0.0 : 0.8660254;
                    int hits2 = 0;
                    for (int t = 0; t < 2; ++t) {
                        const vec2 ro =
                            vec2(offs[t].x * pcs - offs[t].y * psn, offs[t].x * psn + offs[t].y * pcs) * src_r;
                        const vec3 tw = way + t1 * ro.x + t2 * ro.y;
                        if (trace_any_hit(world_pos, tw, end_f, mask_occludes))
                            ++hits2;
                    }
                    if (hits2 == 0) {
                        v_pt = 1.0;
                    } else if (hits2 == 2) {
                        v_pt = 0.0;
                    } else {
                        int hits = hits2;
                        for (int t = 2; t < 4; ++t) {
                            const vec2 ro =
                                vec2(offs[t].x * pcs - offs[t].y * psn, offs[t].x * psn + offs[t].y * pcs) * src_r;
                            const vec3 tw = way + t1 * ro.x + t2 * ro.y;
                            if (trace_any_hit(world_pos, tw, end_f, mask_occludes))
                                ++hits;
                        }
                        v_pt = clamp(1.0 - float(hits) * 0.25, 0.0, 1.0);
                    }
                }
            }
        }
    }

    result = vec4(v_key, v_pt, 0.0, 1.0);
}
