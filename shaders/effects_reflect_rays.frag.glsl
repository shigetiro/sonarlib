// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's reflections by rays (M6 step 17m.1, SL_REFLECTIONS_RAYS): drawn as effects_reflect.frag is, with
// fullscreen.vert over the surface pass's targets at half the main target's size, against its depth with the test
// GREATER at a depth of 1, so only the texels a reflective surface covers run, writing the same: the color seen times
// its share, then the share. Each texel's surface reflects one ray, from its eye position lifted off its face by 0.004
// of its eye distance as the march starts, taken to the world, through the scene of rays' top level to the closest
// draw of the world or a character, out to its reach.
//
// A hit is shaded by its draw's record (render/hit_records.hpp, HitRecord, by the instance's custom index): its
// triangle's vertices from the attributes (by the record's indices, or three by three), their first coordinates and
// color 0 at the hit's barycentrics (a mesh whose attributes are not held faces the ray, white and untextured); the
// texture's small copy at those coordinates through the record's matrix and wraps, at the level of the ray's cone
// (Akenine-Möller et al. 2019, "Improved Shader and Texture Level of Detail Using Ray Cones"): its width at the hit,
// from a half-size pixel's angle, widened by the surface's roughness, over the eye distance and the hit's, times the
// copy's texels across a unit of the triangle; times the rasterized color, lit by the channel's ambient and the key
// light by the triangle's normal turned toward the ray where the channel is lit, and where a lighting channel gives it,
// the frame's brightest added lights added in linear light as the draws add them (material_lowering.cpp,
// ChannelLighting::added_color); times the constant. A miss reads the kept surroundings (17k.5, surround.hlsli) in its
// direction where they are kept and saw something there; else the kept scene where the ray's direction lies at
// infinity, through the kept clip, clamped into the part drawn, a direction behind the kept eye turned to its front
// first. The share is 1 at both.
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
layout(set = 2, binding = 5, std430) readonly buffer Records {
    uint records[];
};
layout(set = 2, binding = 6, std430) readonly buffer Words {
    uint words[];
};
layout(set = 2, binding = 7, std430) readonly buffer Skinned {
    float skinned[];
};
layout(set = 2, binding = 8) uniform accelerationStructureEXT scene;

layout(set = 3, binding = 0, std140) uniform Rays {
    vec4 march_x;   // the kept clip's x for a point in the surfaces' eye space, times (x, y, z, 1)
    vec4 march_y;   // and its y
    vec4 march_w;   // and its w
    vec4 screen;    // (sx, ox, sy, oy): u = x / w sx + ox and v = y / w sy + oy
    vec4 limit;     // u and v low, then high, of the kept part drawn
    vec4 trace;     // the march's; unread
    vec4 around_x;  // the march's surroundings' rows; unread
    vec4 around_y;
    vec4 around_z;
    vec4 surround;  // how far a ray is followed through them, its steps, both unread; 1 where they are kept; a face's
                    // texels
    vec4 world_x;   // the world's x for a point in the surfaces' eye space, times (x, y, z, 1)
    vec4 world_y;   // and its y
    vec4 world_z;   // and its z
    vec4 key;       // the key light: its world position, w 1; the direction toward it, w 2; none, w 0
    vec4 key_color; // its color, 0 to 1
    vec4 cone;      // a half-size texel's angle, the rays' reach, the copies' side and their levels
    vec4 light_count; // how many of the added lights below a hit takes, in x
    vec4 lights[16];  // each one's place in the world and reach, then its color in linear light and its kind
};

layout(location = 0) out vec4 result;

const uint none = 0xFFFFFFFFu;
const uint record_words = 16u, vertex_words = 6u;
// HitRecord.flags (hit_records.hpp).
const uint hit_rasterized = 1u, hit_lit = 2u, hit_vertex_material = 4u, hit_vertex_ambient = 8u, hit_channel = 64u;
// The scene's classes a reflected ray meets: SL_RAY_MASK_WORLD | SL_RAY_MASK_CHARACTER | SL_RAY_MASK_CUTOUT.
const uint reflect_mask = 0xBu;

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

// Display levels and light: a color part from 0 to 1 decoded to linear light by the power 2.2, and back.
vec3 decode(vec3 x) {
    return exp2(log2(max(x, vec3(1e-6))) * 2.2);
}
vec3 encode(vec3 y) {
    return exp2(log2(max(y, vec3(1e-12))) * (1.0 / 2.2));
}

// A vertex's position in the world: a rigid mesh's from the attributes through the instance's place, a skinned one's
// from the skinned positions, which are the world's.
vec3 world_position(uint at, uint positions, uint vertex, mat4x3 to_world) {
    if (positions != none) {
        const uint p = positions + vertex * 3u;
        return vec3(skinned[p], skinned[p + 1u], skinned[p + 2u]);
    }
    const uint a = at + vertex * vertex_words;
    return to_world * vec4(uintBitsToFloat(words[a]), uintBitsToFloat(words[a + 1u]), uintBitsToFloat(words[a + 2u]),
                           1.0);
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
    const vec3 face = faced.xyz;
    const vec3 view_dir = eye.xyz / distance;
    // Clamp the view angle against relief-tilted normals so steep bumps at grazing angles never bounce rays into the
    // surface itself.
    const float ndv = min(dot(view_dir, face), -0.05);
    const vec3 ray = normalize(view_dir - 2.0 * ndv * face);
    const vec4 start = vec4(eye.xyz + face * max(distance * 0.004, 0.02), 1.0);
    const vec3 origin = vec3(dot(world_x, start), dot(world_y, start), dot(world_z, start));
    const vec3 direction = normalize(vec3(dot(world_x.xyz, ray), dot(world_y.xyz, ray), dot(world_z.xyz, ray)));
    const float t_min = max(distance * 0.001, 0.005);

    rayQueryEXT q;
    rayQueryInitializeEXT(q, scene, gl_RayFlagsNoneEXT, reflect_mask, origin, t_min, direction, cone.y);
    while (rayQueryProceedEXT(q)) {
        if (rayQueryGetIntersectionTypeEXT(q, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            const uint crecord = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, false)) * record_words;
            const uint cattr = records[crecord], cind = records[crecord + 1u], cfirst = records[crecord + 2u];
            const uint clayer = records[crecord + 4u], csamp = records[crecord + 15u];
            if (cattr == none || clayer == none) {
                rayQueryConfirmIntersectionEXT(q);
                continue;
            }
            const uint ctri = uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, false));
            const vec2 cbary = rayQueryGetIntersectionBarycentricsEXT(q, false);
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
            const vec2 cwrapped =
                vec2(wrapped(cuv.x, csamp & 3u, cone.z), wrapped(cuv.y, (csamp >> 2) & 3u, cone.z));
            vec4 ctex = textureLod(copies, vec3(cwrapped, float(clayer)), 0.0);
            const uint cswizzle = (csamp >> 4) & 3u;
            if (cswizzle == 1u)
                ctex = ctex.rrrr;
            else if (cswizzle == 2u)
                ctex = ctex.rrrg;
            if (ctex.a >= 0.5)
                rayQueryConfirmIntersectionEXT(q);
        }
    }
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
        // What the surroundings saw that way: roughness-prefiltered linear radiance in world space.
        if (surround.z > 0.0) {
            const vec4 center = textureLod(surroundings, surround_place(direction, surround.w), 0.0);
            if (center.a > 0.0) {
                const vec3 c_lin = decode(center.rgb);
                if (faced.w < 0.15) {
                    result = vec4(c_lin, 1.0);
                    return;
                }
                const vec3 ref_up = abs(direction.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
                const vec3 t1 = normalize(cross(ref_up, direction));
                const vec3 t2 = cross(direction, t1);
                const float spread = faced.w * faced.w * 0.4;
                vec3 sum = c_lin * 2.0;
                float weight = 2.0;
                const vec4 s0 = textureLod(surroundings, surround_place(direction + t1 * spread, surround.w), 0.0);
                if (s0.a > 0.0) {
                    sum += decode(s0.rgb);
                    weight += 1.0;
                }
                const vec4 s1 = textureLod(surroundings, surround_place(direction - t1 * spread, surround.w), 0.0);
                if (s1.a > 0.0) {
                    sum += decode(s1.rgb);
                    weight += 1.0;
                }
                const vec4 s2 = textureLod(surroundings, surround_place(direction + t2 * spread, surround.w), 0.0);
                if (s2.a > 0.0) {
                    sum += decode(s2.rgb);
                    weight += 1.0;
                }
                const vec4 s3 = textureLod(surroundings, surround_place(direction - t2 * spread, surround.w), 0.0);
                if (s3.a > 0.0) {
                    sum += decode(s3.rgb);
                    weight += 1.0;
                }
                result = vec4(sum / weight, 1.0);
                return;
            }
        }
        // Where the direction lies at infinity in the kept clip, in front of the kept eye.
        vec3 c = vec3(dot(march_x.xyz, ray), dot(march_y.xyz, ray), dot(march_w.xyz, ray));
        const float w = max(abs(c.z), 1e-6);
        const vec2 at = clamp(vec2(c.x / w * screen.x + screen.y, c.y / w * screen.z + screen.w), limit.xy, limit.zw);
        result = vec4(decode(textureLod(kept_color, at, 0.0).rgb), 1.0);
        return;
    }

    const float t = rayQueryGetIntersectionTEXT(q, true);
    const uint record = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(q, true)) * record_words;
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

    // The triangle's corners: their places in the world, coordinates through the matrix, and color 0. A mesh whose
    // attributes are not held (none) faces the ray, white, its texture none.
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

    // The copy, at the level of the ray's cone.
    vec4 texture_color = vec4(1.0);
    if (held && layer != none) {
        const vec2 at = weights[0] * uv[0] + weights[1] * uv[1] + weights[2] * uv[2];
        const vec2 d1 = uv[1] - uv[0], d2 = uv[2] - uv[0];
        const float texels = abs(d1.x * d2.y - d1.y * d2.x) * cone.z * cone.z;
        const float angle = cone.x + 0.5 * faced.w * faced.w;
        const float width = angle * (distance + t) / max(abs(dot(normal, direction)), 0.1);
        const float level = 0.5 * log2(max(texels, 1e-20) / max(twice_area, 1e-20)) + log2(max(width, 1e-20));
        const vec2 wrapped_at = vec2(wrapped(at.x, sampling & 3u, cone.z), wrapped(at.y, (sampling >> 2) & 3u, cone.z));
        texture_color = textureLod(copies, vec3(wrapped_at, float(layer)), clamp(level, 0.0, cone.w - 1.0));
        const uint swizzle = (sampling >> 4) & 3u;
        if (swizzle == 1u)
            texture_color = texture_color.rrrr;
        else if (swizzle == 2u)
            texture_color = texture_color.rrrg;
    }

    // The rasterized color: the channel's material, lit by its ambient and the key light where it is lit.
    vec3 rasterized = vec3(1.0);
    const vec3 hit = origin + direction * t;
    if ((flags & hit_rasterized) != 0u) {
        const vec3 material =
            (flags & hit_vertex_material) != 0u ? color.rgb : unpackUnorm4x8(records[record + 12u]).rgb;
        rasterized = material;
        if ((flags & hit_lit) != 0u) {
            const vec3 ambient =
                (flags & hit_vertex_ambient) != 0u ? color.rgb : unpackUnorm4x8(records[record + 13u]).rgb;
            vec3 light = ambient;
            if (key.w > 0.0) {
                const vec3 toward = key.w == 1.0 ? key.xyz - hit : key.xyz;
                const float along = length(toward);
                if (along > 0.0)
                    light += key_color.rgb * max(dot(normal, toward / along), 0.0);
            }
            rasterized *= clamp(light, 0.0, 1.0);
        }
        // The added lights, where a channel gives the color: each within its reach r, w^2 / (1 + 8 (d/r)^2) where
        // w = 1 - (d/r)^4, times max(0, n·l), times its light, summed by its kind (0 moving, 1 fixed, 2 the
        // console's). A lit channel adds its material times the moving and fixed ones', a painted one (its material
        // the vertex's) adds those as they are, and one that lights nothing adds the moving and the console's and
        // the fixed ones' by half its colors' luminance over 0.3, at most 1, as its maker baked the lamps' in.
        const uint count = min(uint(light_count.x), 8u);
        if ((flags & hit_channel) != 0u && count != 0u) {
            vec3 moving = vec3(0.0), steady = vec3(0.0), console = vec3(0.0);
            for (uint i = 0u; i < count; ++i) {
                const vec4 place = lights[2u * i], given = lights[2u * i + 1u];
                const vec3 d = place.xyz - hit;
                const float d2 = dot(d, d);
                const float x2 = d2 / (place.w * place.w);
                const float window = max(0.0, 1.0 - x2 * x2);
                const float falloff = window * window / (1.0 + 8.0 * x2);
                const float diffuse = d2 > 0.0 ? max(0.0, dot(d, normal) * inversesqrt(d2)) : 1.0;
                const vec3 light = given.rgb * (falloff * diffuse);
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
                added = moving + console + steady * (0.5 * clamp(luma / 0.3, 0.0, 1.0));
            } else {
                added = (flags & hit_vertex_material) != 0u ? moving + steady : decode(material) * (moving + steady);
            }
            const vec3 brighter = encode(decode(rasterized) + added);
            rasterized = mix(rasterized, brighter, greaterThan(added, vec3(0.0)));
        }
    }
    const vec3 constant = unpackUnorm4x8(records[record + 11u]).rgb;
    result = vec4(decode(texture_color.rgb * rasterized * constant), 1.0);
}
