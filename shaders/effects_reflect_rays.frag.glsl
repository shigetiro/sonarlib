// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's reflections by rays (M6 step 17m.1, SL_REFLECTIONS_RAYS): drawn as effects_reflect.frag is, with
// fullscreen.vert over the surface pass's targets at half the main target's size, against its depth with the test
// GREATER at a depth of 1, so only the texels a reflective surface covers run, writing the same: the color seen times
// its share, then the share. Each texel's surface reflects one ray, from its eye position lifted off its face by 0.004
// of its eye distance as the march starts, taken to the world, through the scene of rays' top level to the closest
// opaque or alpha-tested draw of the world, character, water, unknown or cutout class, out to its reach.
//
// A hit is shaded by its draw's record (render/hit_records.hpp, HitRecord, by the instance's custom index) with
// dynamic key-light shadowing and added-light occlusion when shadows are enabled, so shadowed geometry reflects as
// shadowed and blocked lights never bleed into reflections. A miss reads the kept surroundings (17k.5, surround.hlsli)
// in its direction where they are kept and saw something there; else the kept scene at infinity. A second candidate
// query over [t_min, t_opaque] accumulates blended translucent and additive emissive surfaces (neon signs, holograms,
// searchlights, teleporter rings, glowing panels) strictly in front of the nearest opaque blocker so unblocked overhead
// and emissive surfaces reflect at true intensity while solid geometry cuts them off completely.
//
// Set 2: textures 0 the surfaces' eye positions, w 0 where none was drawn, and 1 their faces' unit normals toward the
// eye, w their roughness, both by their texels; 2 the kept color, read linearly; 3 the small copies, an array read
// trilinearly with repeat; 4 the kept surroundings, read linearly. Storage buffers 5 the records, 6 the attributes
// (the cut-outs' words, render/ray_scene.hpp) and 7 the skinned positions in the world, three floats a vertex. 8 the
// scene. Set 3: the block below (reflections.hpp, RayReflectUniforms).
#version 460
#extension GL_EXT_ray_query : require

layout(set = 2, binding = 0) uniform sampler2D eye_texture;
layout(set = 2, binding = 1) uniform sampler2D face_texture;
layout(set = 2, binding = 2) uniform sampler2D kept_color;
layout(set = 2, binding = 3) uniform sampler2DArray copies;
layout(set = 2, binding = 4) uniform sampler2D surroundings;
layout(set = 2, binding = 5, std430) readonly buffer Records { uint records[]; };
layout(set = 2, binding = 6, std430) readonly buffer Words { uint words[]; };
layout(set = 2, binding = 7, std430) readonly buffer Skinned { float skinned[]; };
layout(set = 2, binding = 8) uniform accelerationStructureEXT scene;

layout(set = 3, binding = 0, std140) uniform Rays {
    vec4 march_x;  // the kept clip's x for a point in the surfaces' eye space, times (x, y, z, 1)
    vec4 march_y;  // and its y
    vec4 march_w;  // and its w
    vec4 screen;   // (sx, ox, sy, oy): u = x / w sx + ox and v = y / w sy + oy
    vec4 limit;    // u and v low, then high, of the kept part drawn
    vec4 trace;    // the march's; unread
    vec4 around_x; // the march's surroundings' rows; unread
    vec4 around_y;
    vec4 around_z;
    vec4 surround;    // how far a ray is followed through them, its steps, both unread; 1 where they are kept; a face's
                      // texels
    vec4 world_x;     // the world's x for a point in the surfaces' eye space, times (x, y, z, 1)
    vec4 world_y;     // and its y
    vec4 world_z;     // and its z
    vec4 key;         // the key light: its world position, w 1; the direction toward it, w 2; none, w 0
    vec4 key_color;   // its color, 0 to 1; w: prelit key shadow share when shadows are active, else 0
    vec4 cone;        // a half-size texel's angle, the rays' reach, the copies' side and their levels
    vec4 light_count; // x: added lights count; y: 1 when sky stand-in is key; z: 1 when shadows are active
    vec4 lights[16];  // each one's place in the world and reach, then its color in linear light and its kind
};

layout(location = 0) out vec4 result;

const uint none = 0xFFFFFFFFu;
const uint record_words = 16u, vertex_words = 6u;
// HitRecord.flags (hit_records.hpp).
const uint hit_rasterized = 1u, hit_lit = 2u, hit_vertex_material = 4u, hit_vertex_ambient = 8u, hit_channel = 64u,
           hit_blended = 128u, hit_additive = 256u, hit_add_one = 512u, hit_alpha_tex = 1024u, hit_alpha_ras = 2048u,
           hit_alpha_const = 4096u, hit_effect_proxy = 8192u;
// Ray masks (include/sonar/dev/render.h):
// WORLD (0x1) | CHARACTER (0x2) | WATER (0x4) | UNKNOWN (0x8) | CUTOUT (0x10)
const uint reflect_opaque_mask = 0x1Fu;
const uint reflect_blended_mask = 0x20u;
const uint shadow_char_mask = 0x02u;
const uint shadow_casts_mask = 0x40u;
const uint shadow_occludes_mask = 0x80u;
const float blocker_margin = 1.0 / 1024.0;

// A coordinate by a wrap (sl_wrap), as the draws sample it: repeated by the sampler, clamped short of the edge's
// filter, or mirrored.
float wrapped(float x, uint wrap, float side) {
    if (wrap == 1u)
        return clamp(x, 0.5 / side, 1.0 - 0.5 / side);
    if (wrap == 2u) {
        const float twice = x - 2.0 * floor(x * 0.5);
        return twice > 1.0 ? 2.0 - twice : twice;
    }
    return x;
}

// The kept surroundings' place for a direction, as surround.hlsli's surround_place: by its largest part's face, held
// half a texel inside it.
vec2 surround_place(vec3 d, float side) {
    const vec3 a = abs(d);
    uint face;
    vec2 st;
    if (a.x >= a.y && a.x >= a.z) {
        face = d.x >= 0.0 ? 0u : 1u;
        st = vec2(d.x >= 0.0 ? -d.z : d.z, -d.y) / max(a.x, 1e-20);
    } else if (a.y >= a.z) {
        face = d.y >= 0.0 ? 2u : 3u;
        st = vec2(d.x, d.y >= 0.0 ? d.z : -d.z) / max(a.y, 1e-20);
    } else {
        face = d.z >= 0.0 ? 4u : 5u;
        st = vec2(d.z >= 0.0 ? d.x : -d.x, -d.y) / max(a.z, 1e-20);
    }
    const float edge = 0.5 / side;
    const vec2 local = clamp(st * 0.5 + 0.5, edge, 1.0 - edge);
    return vec2((float(face % 3u) + local.x) / 3.0, (float(face / 3u) + local.y) * 0.5);
}

// Display levels and light: fast polynomial sRGB <-> linear approximations matching effects_bounce.frag.
vec3 decode(vec3 x) {
    const vec3 c = clamp(x, 0.0, 1.0);
    return c * (c * (c * 0.305306011 + 0.682171111) + 0.012522878);
}
vec3 encode(vec3 y) {
    const vec3 lin = max(y, vec3(0.0));
    const vec3 s1 = sqrt(lin);
    const vec3 s2 = sqrt(s1);
    const vec3 s3 = sqrt(s2);
    return clamp(0.662002687 * s1 + 0.684122060 * s2 - 0.323583601 * s3 - 0.0225411470 * lin, 0.0, 1.0);
}

// A vertex's position in the world: a rigid mesh's from the attributes through the instance's place, a skinned one's
// from the skinned positions, which are the world's.
vec3 world_position(uint at, uint positions, uint vertex, mat4x3 to_world) {
    if (positions != none) {
        const uint p = positions + vertex * 3u;
        return vec3(skinned[p], skinned[p + 1u], skinned[p + 2u]);
    }
    const uint a = at + vertex * vertex_words;
    return to_world *
           vec4(uintBitsToFloat(words[a]), uintBitsToFloat(words[a + 1u]), uintBitsToFloat(words[a + 2u]), 1.0);
}

// Tests whether a non-opaque cutout triangle candidate passes alpha testing (>= 0.5).
bool candidate_cutout_passes(uint crecord, uint ctri, vec2 cbary) {
    const uint cattr = records[crecord], cind = records[crecord + 1u], cfirst = records[crecord + 2u];
    const uint clayer = records[crecord + 4u], csamp = records[crecord + 15u];
    if (cattr == none || clayer == none)
        return true;
    const float cw[3] = float[3](1.0 - cbary.x - cbary.y, cbary.x, cbary.y);
    const vec3 crow_s = vec3(uintBitsToFloat(records[crecord + 5u]), uintBitsToFloat(records[crecord + 6u]),
                             uintBitsToFloat(records[crecord + 7u]));
    const vec3 crow_t = vec3(uintBitsToFloat(records[crecord + 8u]), uintBitsToFloat(records[crecord + 9u]),
                             uintBitsToFloat(records[crecord + 10u]));
    vec2 cuv = vec2(0.0);
    for (uint k = 0u; k < 3u; ++k) {
        const uint ce = cfirst + ctri * 3u + k;
        const uint cv = cind != none ? words[cind + ce] : ce;
        const uint ca = cattr + cv * vertex_words;
        const vec3 cst = vec3(uintBitsToFloat(words[ca + 3u]), uintBitsToFloat(words[ca + 4u]), 1.0);
        cuv += cw[k] * vec2(dot(crow_s, cst), dot(crow_t, cst));
    }
    const vec2 cwrapped = vec2(wrapped(cuv.x, csamp & 3u, cone.z), wrapped(cuv.y, (csamp >> 2) & 3u, cone.z));
    vec4 ctex = textureLod(copies, vec3(cwrapped, float(clayer)), 0.0);
    const uint cswizzle = (csamp >> 4) & 3u;
    if (cswizzle == 1u)
        ctex = ctex.rrrr;
    else if (cswizzle == 2u)
        ctex = ctex.rrrg;
    return ctex.a >= 0.5;
}

// Returns true if any opaque or alpha-passing cutout hit of mask exists along [0, tmax].
bool trace_any_hit(vec3 orig, vec3 dir, float tmax, uint mask) {
    if (!(tmax > 0.0))
        return false;
    rayQueryEXT sq;
    rayQueryInitializeEXT(sq, scene, gl_RayFlagsTerminateOnFirstHitEXT, mask, orig, 0.0, dir, tmax);
    while (rayQueryProceedEXT(sq)) {
        if (rayQueryGetIntersectionTypeEXT(sq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            const uint cr = (uint(rayQueryGetIntersectionInstanceCustomIndexEXT(sq, false)) & 0x3FFFFFu) * record_words;
            const uint ct = uint(rayQueryGetIntersectionPrimitiveIndexEXT(sq, false));
            const vec2 cb = rayQueryGetIntersectionBarycentricsEXT(sq, false);
            if (candidate_cutout_passes(cr, ct, cb))
                rayQueryConfirmIntersectionEXT(sq);
        }
    }
    return rayQueryGetIntersectionTypeEXT(sq, true) != gl_RayQueryCommittedIntersectionNoneEXT;
}

// Returns distance t >= 0 of the nearest opaque or alpha-passing cutout hit of mask along [0, tmax], or -1,
// and writes its full custom index (including bit 23 = CASTS_SHADOWS, bit 22 = CHARACTER) to out_cid.
float trace_nearest_hit(vec3 orig, vec3 dir, float tmax, uint mask, out uint out_cid) {
    out_cid = 0u;
    if (!(tmax > 0.0))
        return -1.0;
    rayQueryEXT sq;
    rayQueryInitializeEXT(sq, scene, gl_RayFlagsNoneEXT, mask, orig, 0.0, dir, tmax);
    while (rayQueryProceedEXT(sq)) {
        if (rayQueryGetIntersectionTypeEXT(sq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            const uint cr = (uint(rayQueryGetIntersectionInstanceCustomIndexEXT(sq, false)) & 0x3FFFFFu) * record_words;
            const uint ct = uint(rayQueryGetIntersectionPrimitiveIndexEXT(sq, false));
            const vec2 cb = rayQueryGetIntersectionBarycentricsEXT(sq, false);
            if (candidate_cutout_passes(cr, ct, cb))
                rayQueryConfirmIntersectionEXT(sq);
        }
    }
    if (rayQueryGetIntersectionTypeEXT(sq, true) == gl_RayQueryCommittedIntersectionNoneEXT)
        return -1.0;
    out_cid = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(sq, true));
    return rayQueryGetIntersectionTEXT(sq, true);
}

// Dynamic key-light visibility [0, 1] at a reflected hit point, matching ray_visibility's blocker and indoor-roof
// rules using packed TLAS customIndex flags (bit 23 = CASTS_SHADOWS, bit 22 = CHARACTER).
float key_visibility_at(vec3 hit, vec3 normal, vec3 L_key, float key_dist, float t_hit) {
    const float lift = max(t_hit * 0.002, 0.02);
    const vec3 s_orig = hit + normal * lift;
    const float max_d = min(key_dist, cone.y);
    if (!trace_any_hit(s_orig, L_key, max_d, shadow_casts_mask))
        return 1.0;
    const uint both_mask = shadow_casts_mask | shadow_occludes_mask;
    const uint cast_bit = 1u << 23u;
    const uint char_bit = 1u << 22u;
    uint occ_cid;
    const float occ_t = trace_nearest_hit(s_orig, L_key, max_d, both_mask, occ_cid);
    if (occ_t < 0.0)
        return 1.0;
    bool is_char = (occ_cid & char_bit) != 0u;
    if ((occ_cid & cast_bit) == 0u) {
        // Nearest hit was a non-caster occluder: check thin coplanar shell for a caster.
        const float margin = max(occ_t * (4.0 * blocker_margin), lift * 1.5);
        const float lo = max(0.0, occ_t - margin);
        const float hi = min(occ_t + margin, max_d);
        if (!trace_any_hit(s_orig + L_key * lo, L_key, hi - lo, shadow_casts_mask))
            return 1.0;
        is_char = trace_any_hit(s_orig + L_key * lo, L_key, hi - lo, shadow_char_mask);
    }
    // Check whether an enclosing non-caster roof blocks the sun from reaching the caster.
    const float step_out = occ_t + max(occ_t * (4.0 * blocker_margin), lift * 0.25);
    const float rem = max_d - step_out;
    if (rem > 0.0) {
        const vec3 sun_orig = s_orig + L_key * max_d;
        uint sun_cid;
        const float sun_t = trace_nearest_hit(sun_orig, -L_key, rem, both_mask, sun_cid);
        if (sun_t >= 0.0 && (sun_cid & cast_bit) == 0u) {
            const float smargin = max(sun_t * (4.0 * blocker_margin), lift * 1.5);
            const float slo = max(0.0, sun_t - smargin);
            const float shi = min(sun_t + smargin, rem);
            if (!trace_any_hit(sun_orig - L_key * slo, -L_key, shi - slo, shadow_casts_mask))
                return is_char ? 0.65 : 1.0;
        }
    }
    return 0.0;
}

// Samples the face-aligned 6-mip probe surroundings (single roughness-prefiltered trilinear lookup) or kept screen
// color for a ray that hits no opaque geometry.
vec3 sample_miss_linear(vec3 direction, vec3 ray, float roughness) {
    if (surround.z > 0.0) {
        const float mip = roughness < 0.08 ? 0.0 : clamp(roughness * roughness * 4.5, 0.0, 4.5);
        const float edge_side = max(surround.w * exp2(-mip), 8.0);
        const vec4 center = textureLod(surroundings, surround_place(direction, edge_side), mip);
        if (center.a > 0.0)
            return decode(center.rgb);
    }
    vec3 c = vec3(dot(march_x.xyz, ray), dot(march_y.xyz, ray), dot(march_w.xyz, ray));
    const float w = max(abs(c.z), 1e-6);
    const vec2 at = clamp(vec2(c.x / w * screen.x + screen.y, c.y / w * screen.z + screen.w), limit.xy, limit.zw);
    return decode(textureLod(kept_color, at, 0.0).rgb);
}

void main() {
    const ivec2 texel = ivec2(gl_FragCoord.xy);
    const vec4 eye = texelFetch(eye_texture, texel, 0);
    const float distance = length(eye.xyz);
    if (!(eye.w > 0.0) || !(distance > 0.0)) {
        result = vec4(0.0);
        return;
    }
    const vec4 faced = texelFetch(face_texture, texel, 0);
    const float face_len = length(faced.xyz);
    const vec3 face = face_len > 1e-6 ? faced.xyz / face_len : vec3(0.0, 0.0, 1.0);
    const vec3 view_dir = eye.xyz / distance;
    const float roughness = clamp(faced.w, 0.0, 1.0);
    // Clamp the view angle against relief-tilted normals so steep bumps at grazing angles never bounce rays into the
    // surface itself. Trace the exact specular direction without un-denoised 1-spp stochastic jitter: distance-scaled
    // texture cone widening plus the joint depth/normal bilateral reflection filter and mip chain produce smooth,
    // noise-free rough reflections while preserving crisp neon signs and contact detail.
    const float ndv = min(dot(view_dir, face), -0.05);
    const vec3 ray = normalize(view_dir - 2.0 * ndv * face);
    const vec4 start = vec4(eye.xyz + face * max(distance * 0.004, 0.02), 1.0);
    const vec3 origin = vec3(dot(world_x, start), dot(world_y, start), dot(world_z, start));
    const vec3 direction = normalize(vec3(dot(world_x.xyz, ray), dot(world_y.xyz, ray), dot(world_z.xyz, ray)));
    const float t_min = max(distance * 0.001, 0.005);

    // 1. Trace nearest opaque or alpha-tested cutout hit.
    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, reflect_opaque_mask, origin, t_min, direction, cone.y);
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            const uint crecord =
                (uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, false)) & 0x3FFFFFu) * record_words;
            const uint ctri = uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, false));
            const vec2 cbary = rayQueryGetIntersectionBarycentricsEXT(q, false);
            if (candidate_cutout_passes(crecord, ctri, cbary))
                rayQueryConfirmIntersectionEXT(q);
        }
    }

    float t_opaque = cone.y;
    vec3 bg_lin = vec3(0.0);
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
        bg_lin = sample_miss_linear(direction, ray, faced.w);
    } else {
        const float t = rayQueryGetIntersectionTEXT(q, true);
        t_opaque = t;
        const uint record = (uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true)) & 0x3FFFFFu) * record_words;
        const uint triangle = uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true));
        const vec2 bary = rayQueryGetIntersectionBarycentricsEXT(q, true);
        const mat4x3 to_world = rayQueryGetIntersectionObjectToWorldEXT(q, true);
        const uint attributes = records[record], indices = records[record + 1u], first = records[record + 2u];
        const uint positions = records[record + 3u], layer = records[record + 4u];
        const vec3 row_s = vec3(uintBitsToFloat(records[record + 5u]), uintBitsToFloat(records[record + 6u]),
                                uintBitsToFloat(records[record + 7u]));
        const vec3 row_t = vec3(uintBitsToFloat(records[record + 8u]), uintBitsToFloat(records[record + 9u]),
                                uintBitsToFloat(records[record + 10u]));
        const uint flags = records[record + 14u], sampling = records[record + 15u];

        const bool held = attributes != none;
        const float weights[3] = float[3](1.0 - bary.x - bary.y, bary.x, bary.y);
        vec3 p[3] = vec3[3](vec3(0.0), vec3(0.0), vec3(0.0));
        vec2 uv[3] = vec2[3](vec2(0.0), vec2(0.0), vec2(0.0));
        vec4 color = held ? vec4(0.0) : vec4(1.0);
        for (uint k = 0u; held && k < 3u; ++k) {
            const uint element = first + triangle * 3u + k;
            const uint vertex = indices != none ? words[indices + element] : element;
            p[k] = world_position(attributes, positions, vertex, to_world);
            const uint a = attributes + vertex * vertex_words;
            const vec3 st = vec3(uintBitsToFloat(words[a + 3u]), uintBitsToFloat(words[a + 4u]), 1.0);
            uv[k] = vec2(dot(row_s, st), dot(row_t, st));
            color += weights[k] * unpackUnorm4x8(words[a + 5u]);
        }
        const vec3 across = cross(p[1] - p[0], p[2] - p[0]);
        const float twice_area = length(across);
        vec3 normal = twice_area > 0.0 ? across / twice_area : -direction;
        if (dot(normal, direction) > 0.0)
            normal = -normal;

        // The copy, at the level of the ray's roughness-widened cone (contact stays crisp; distant hits diffuse by
        // roughness^2).
        vec4 texture_color = vec4(1.0);
        if (held && layer != none) {
            const vec2 at = weights[0] * uv[0] + weights[1] * uv[1] + weights[2] * uv[2];
            const vec2 d1 = uv[1] - uv[0], d2 = uv[2] - uv[0];
            const float texels = abs(d1.x * d2.y - d1.y * d2.x) * cone.z * cone.z;
            const float rough_cone = max(cone.x, roughness * roughness * 0.16);
            const float width = (cone.x * distance + rough_cone * t) / max(abs(dot(normal, direction)), 0.15);
            const float level = 0.5 * log2(max(texels, 1e-20) / max(twice_area, 1e-20)) + log2(max(width, 1e-20));
            const vec2 wrapped_at =
                vec2(wrapped(at.x, sampling & 3u, cone.z), wrapped(at.y, (sampling >> 2) & 3u, cone.z));
            texture_color = textureLod(copies, vec3(wrapped_at, float(layer)), clamp(level, 0.0, cone.w - 1.0));
            const uint swizzle = (sampling >> 4) & 3u;
            if (swizzle == 1u)
                texture_color = texture_color.rrrr;
            else if (swizzle == 2u)
                texture_color = texture_color.rrrg;
        }

        const vec3 hit = origin + direction * t;
        const bool shadows_on = light_count.z > 0.5;
        vec3 L_key = vec3(0.0, 1.0, 0.0);
        float key_dist = cone.y;
        float key_ndl = 0.0;
        float key_vis = 1.0;
        const bool needs_key_shadow =
            shadows_on && ((flags & hit_rasterized) != 0u) && (((flags & hit_lit) != 0u) || key_color.w > 0.0);
        if (key.w > 0.0) {
            const vec3 toward = key.w == 1.0 ? key.xyz - hit : key.xyz;
            const float along = length(toward);
            if (along > 0.0) {
                L_key = toward / along;
                key_dist = key.w == 1.0 ? along : cone.y;
                key_ndl = max(dot(normal, L_key), 0.0);
                if (needs_key_shadow && key_ndl > 0.02)
                    key_vis = key_visibility_at(hit, normal, L_key, key_dist, t);
            }
        }

        // The rasterized color: lit by ambient and shadowed key light where lit, or darkened by key shadow where
        // prelit, then illuminated by unoccluded added lights.
        vec3 rasterized = vec3(1.0);
        if ((flags & hit_rasterized) != 0u) {
            const vec3 material =
                (flags & hit_vertex_material) != 0u ? color.rgb : unpackUnorm4x8(records[record + 12u]).rgb;
            rasterized = material;
            float prelit_keep = 1.0;
            if ((flags & hit_lit) != 0u) {
                const vec3 ambient =
                    (flags & hit_vertex_ambient) != 0u ? color.rgb : unpackUnorm4x8(records[record + 13u]).rgb;
                const float amb_scale = light_count.y > 0.5 ? (1.0 - 0.6 * (1.0 - key_vis)) : 1.0;
                vec3 light = ambient * amb_scale;
                if (key.w > 0.0 && key_ndl > 0.0)
                    light += key_color.rgb * (key_ndl * key_vis);
                rasterized *= clamp(light, 0.0, 1.0);
            } else if (shadows_on && key_vis < 1.0 && key_color.w > 0.0) {
                // Match read_prelit's linear radiosity shadow darkening so cast shadows show in reflections too.
                const float raw_share = clamp(key_color.w, 0.0, 1.0);
                const float k_lin = exp2(log2(max(raw_share, 1e-6)) * 2.2);
                const float a_lin = exp2(log2(max(1.0 - raw_share, 1e-6)) * 2.2);
                const float lin_share = k_lin / max(k_lin + a_lin + 0.24 * k_lin, 1e-4);
                const float key_term = lin_share * key_ndl;
                const float dir_share = key_term / max((1.0 - lin_share) + key_term, 1e-4);
                const float fade = clamp((key_ndl - 0.03) * 6.5, 0.0, 1.0);
                prelit_keep = 1.0 - dir_share * fade * (1.0 - key_vis);
            }
            const uint count = min(uint(light_count.x), 8u);
            if ((flags & hit_channel) != 0u && count != 0u) {
                const float l_lift = max(t * 0.002, 0.02);
                const vec3 l_orig = hit + normal * l_lift;
                vec3 moving = vec3(0.0), steady = vec3(0.0), console = vec3(0.0);
                for (uint i = 0u; i < count; ++i) {
                    const vec4 place = lights[2u * i], given = lights[2u * i + 1u];
                    const vec3 d = place.xyz - hit;
                    const float d2 = dot(d, d);
                    const float x2 = d2 / (place.w * place.w);
                    const float window = max(0.0, 1.0 - x2);
                    const float spread_k = given.w == 0.0 ? 16.0 : 10.0;
                    const float falloff = window * window / (1.0 + spread_k * x2);
                    const float diffuse = d2 > 0.0 ? max(0.0, dot(d, normal) * inversesqrt(d2)) : 1.0;
                    const float contrib = falloff * diffuse;
                    if (shadows_on && contrib > 1e-2 && d2 > 0.0) {
                        const float l_dist = sqrt(d2);
                        const float l_stop = clamp(place.w * 0.03, 0.25, 0.70);
                        if (l_dist > l_stop + l_lift &&
                            trace_any_hit(l_orig, d / l_dist, l_dist - l_stop, shadow_occludes_mask))
                            continue;
                    }
                    const vec3 light = given.rgb * contrib;
                    if (given.w == 1.0)
                        steady += light;
                    else if (given.w == 2.0)
                        console += light;
                    else
                        moving += light;
                }
                vec3 added;
                if ((flags & hit_lit) == 0u) {
                    const float luma = dot(decode(material), vec3(0.2126, 0.7152, 0.0722));
                    const float headroom = 1.0 / (1.0 + 1.50 * luma);
                    const float vis =
                        clamp(luma / 0.02, 0.0, 1.0) * (0.45 + 0.55 * clamp(luma / 0.25, 0.0, 1.0));
                    const float seen = 0.60 * headroom * vis;
                    added = moving * min(seen * 1.45, 0.85) + console + steady * seen;
                } else {
                    added =
                        (flags & hit_vertex_material) != 0u ? moving + steady : decode(material) * (moving + steady);
                }
                const float added_peak = max(added.r, max(added.g, added.b));
                added *= 1.0 / (1.0 + 1.10 * added_peak);
                const vec3 base_lin = decode(rasterized) * prelit_keep;
                const vec3 brighter = encode(base_lin + added);
                const bvec3 moved = prelit_keep < 1.0 ? bvec3(true) : greaterThan(added, vec3(0.0));
                rasterized = mix(rasterized, brighter, moved);
            } else if (prelit_keep < 1.0) {
                rasterized = encode(decode(rasterized) * prelit_keep);
            }
        }
        const vec3 constant = unpackUnorm4x8(records[record + 11u]).rgb;
        bg_lin = decode(texture_color.rgb * rasterized * constant);
    }

    // 2. Radiative transfer through blended/additive emissive surfaces strictly in front of the nearest opaque hit:
    // neon signs, holograms, searchlights, teleporter rings, glowing ceiling strips, and translucent glass reflect
    // dynamically at true intensity while any opaque roof, wall, or character cuts them off at t_opaque.
    vec3 emissive_add = vec3(0.0);
    vec3 trans_rgb = vec3(0.0);
    float trans_a = 0.0;
    float trans_keep = 1.0;
    if (t_opaque > t_min) {
        // Include a small coplanar tolerance past t_opaque so wall-mounted blended/emissive signs and decals sitting
        // flush with opaque geometry are never clipped by floating-point depth ties.
        const float t_blended_max = min(cone.y, t_opaque + max(t_opaque * 0.002, 0.02));
        rayQueryEXT qb;
        rayQueryInitializeEXT(qb, scene, gl_RayFlagsNoneEXT, reflect_blended_mask, origin, t_min, direction,
                              t_blended_max);
        uint visits = 0u;
        while (rayQueryProceedEXT(qb)) {
            if (rayQueryGetIntersectionTypeEXT(qb, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
                if (++visits > 48u)
                    break;
                const uint cr =
                    (uint(rayQueryGetIntersectionInstanceCustomIndexEXT(qb, false)) & 0x3FFFFFu) * record_words;
                const uint cattr = records[cr], cind = records[cr + 1u], cfirst = records[cr + 2u],
                           cpos = records[cr + 3u];
                const uint clayer = records[cr + 4u], cflags = records[cr + 14u], csamp = records[cr + 15u];
                const uint ctri = uint(rayQueryGetIntersectionPrimitiveIndexEXT(qb, false));
                const vec2 cbary = rayQueryGetIntersectionBarycentricsEXT(qb, false);
                const float cw[3] = float[3](1.0 - cbary.x - cbary.y, cbary.x, cbary.y);
                const bool cheld = cattr != none;
                const bool is_proxy = cheld && ((cflags & hit_effect_proxy) != 0u);
                const bool need_tex = cheld && clayer != none;
                const bool need_geom = need_tex || is_proxy;
                const bool need_vcol = cheld && ((cflags & hit_vertex_material) != 0u);
                vec3 cp[3];
                vec2 cuv[3];
                vec4 cvcol = need_vcol ? vec4(0.0) : vec4(1.0);
                if (need_geom || need_vcol) {
                    const mat4x3 cworld = need_geom ? rayQueryGetIntersectionObjectToWorldEXT(qb, false) : mat4x3(1.0);
                    const vec3 crow_s = need_geom ? vec3(uintBitsToFloat(records[cr + 5u]),
                                                         uintBitsToFloat(records[cr + 6u]),
                                                         uintBitsToFloat(records[cr + 7u]))
                                                  : vec3(0.0);
                    const vec3 crow_t = need_geom ? vec3(uintBitsToFloat(records[cr + 8u]),
                                                         uintBitsToFloat(records[cr + 9u]),
                                                         uintBitsToFloat(records[cr + 10u]))
                                                  : vec3(0.0);
                    for (uint k = 0u; k < 3u; ++k) {
                        const uint ce = cfirst + ctri * 3u + k;
                        const uint cv = cind != none ? words[cind + ce] : ce;
                        const uint ca = cattr + cv * vertex_words;
                        if (need_geom) {
                            cp[k] = world_position(cattr, cpos, cv, cworld);
                            const vec3 cst = vec3(uintBitsToFloat(words[ca + 3u]), uintBitsToFloat(words[ca + 4u]), 1.0);
                            cuv[k] = vec2(dot(crow_s, cst), dot(crow_t, cst));
                        }
                        if (need_vcol)
                            cvcol += cw[k] * unpackUnorm4x8(words[ca + 5u]);
                    }
                }
                vec2 cat = vec2(0.5);
                vec3 cnorm = -direction;
                float c_twice_area = 0.0;
                if (need_geom) {
                    cat = cw[0] * cuv[0] + cw[1] * cuv[1] + cw[2] * cuv[2];
                    const vec3 cacross = cross(cp[1] - cp[0], cp[2] - cp[0]);
                    c_twice_area = length(cacross);
                    cnorm = c_twice_area > 0.0 ? cacross / c_twice_area : -direction;
                }
                vec4 ctex = vec4(1.0);
                if (need_tex) {
                    const float ct = rayQueryGetIntersectionTEXT(qb, false);
                    const vec2 cd1 = cuv[1] - cuv[0], cd2 = cuv[2] - cuv[0];
                    const float ctexels = abs(cd1.x * cd2.y - cd1.y * cd2.x) * cone.z * cone.z;
                    const float cwidth = cone.x * (distance + ct) / max(abs(dot(cnorm, direction)), 0.1);
                    const float clevel =
                        0.5 * log2(max(ctexels, 1e-20) / max(c_twice_area, 1e-20)) + log2(max(cwidth, 1e-20));
                    const vec2 cwrap =
                        vec2(wrapped(cat.x, csamp & 3u, cone.z), wrapped(cat.y, (csamp >> 2) & 3u, cone.z));
                    const float clevel_max = is_proxy ? max(cone.w - 3.0, 0.0) : cone.w - 1.0;
                    const float clevel_bias = is_proxy ? -0.5 : 0.0;
                    ctex = textureLod(copies, vec3(cwrap, float(clayer)), clamp(clevel + clevel_bias, 0.0, clevel_max));
                    const uint cswiz = (csamp >> 4) & 3u;
                    if (cswiz == 1u)
                        ctex = ctex.rrrr;
                    else if (cswiz == 2u)
                        ctex = ctex.rrrg;
                }
                float proxy_w = 1.0;
                if (is_proxy) {
                    // 3-plane orthogonal crossed-quad isotropic weighting: dx^2 + dy^2 + dz^2 = 1.0 from every
                    // reflection angle, eliminating edge-on slivers and multi-plane double counting.
                    const float nd = abs(dot(cnorm, direction));
                    const float plane_w = clamp(nd * nd, 0.0, 1.0);
                    float shape_w;
                    if (need_tex) {
                        const float edge_d = max(abs(cat.x * 2.0 - 1.0), abs(cat.y * 2.0 - 1.0));
                        shape_w = 1.0 - smoothstep(0.78, 1.0, edge_d);
                    } else {
                        const vec2 pd = cat * 2.0 - 1.0;
                        const float pr2 = dot(pd, pd);
                        shape_w = pr2 < 1.0 ? (1.0 - pr2) * (1.0 - pr2) : 0.0;
                    }
                    // Scale dynamic emissive proxies into linear HDR radiance (matching stacked emissive spells) so
                    // glossy dielectric and wet metallic floors (F0 ~ 0.04..0.15) reflect fire and lightning vividly.
                    proxy_w = plane_w * shape_w * 2.2;
                    if (proxy_w <= 1e-4)
                        continue;
                }
                const vec4 cmat = (cflags & hit_vertex_material) != 0u ? cvcol : unpackUnorm4x8(records[cr + 12u]);
                const vec3 cras_rgb = (cflags & hit_rasterized) != 0u ? cmat.rgb : vec3(1.0);
                const vec4 cconst = unpackUnorm4x8(records[cr + 11u]);
                const vec3 col_srgb = ctex.rgb * cras_rgb * cconst.rgb;
                const float alpha = clamp(((cflags & hit_alpha_tex) != 0u ? ctex.a : 1.0) *
                                              ((cflags & hit_alpha_ras) != 0u ? cmat.a : 1.0) *
                                              ((cflags & hit_alpha_const) != 0u ? cconst.a : 1.0),
                                          0.0, 1.0);
                const vec3 col_lin = decode(col_srgb) * proxy_w;
                if ((cflags & hit_add_one) != 0u) {
                    emissive_add += col_lin;
                } else if ((cflags & hit_additive) != 0u) {
                    emissive_add += col_lin * alpha;
                } else if (alpha > 1e-3) {
                    trans_rgb += col_lin * alpha;
                    trans_a += alpha;
                    trans_keep *= (1.0 - alpha);
                }
            }
        }
    }
    // Preserve full linear HDR radiance for emissive signs, beams, and dynamic spells while softly rolling off
    // extreme multi-layer stacks above 1.80 so glossy reflections stay vivid without fireflies.
    const float em_peak = max(emissive_add.r, max(emissive_add.g, emissive_add.b));
    if (em_peak > 2.20) {
        const float over = em_peak - 2.20;
        emissive_add *= (2.20 + over / (1.0 + 0.50 * over)) / em_peak;
    }
    const vec3 trans_contrib = trans_a > 1e-4 ? (trans_rgb / trans_a) * (1.0 - trans_keep) : vec3(0.0);
    const vec3 combined = min(max(bg_lin * trans_keep + trans_contrib + emissive_add, vec3(0.0)), vec3(4.0));
    result = vec4(combined, 1.0);
}
