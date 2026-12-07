// SPDX-License-Identifier: GPL-3.0-or-later
// The vertex shader of a mesh draw, one variant per vertex input set: the file that includes this defines MESH_COLOR
// when the mesh has colors, MESH_UV when a textured draw reads its texture coordinates, MESH_COMBINER for a combiner
// draw, which reads every set, and MESH_POINTS for point lists, which must write a point size. Vertex storage buffer 0
// holds the present's records, among them each instance's transform; attribute 0 is the position, attribute 1 the
// color, attribute 2 the texture coordinates and attribute 15 the instance's table entry, from the table's vertex
// buffer after the mesh's. A combiner draw's attribute 3 is color 1, attributes 4 to 10 are texture coordinates 1 to 7
// and 12 to 14 the normal, binormal and tangent; its record names its coordinate generators' block and its lights'
// block, and its coordinates go out as s, t and q. MESH_MOTION adds the last present's transforms and the motion
// varyings (motion.hlsli). MESH_BLEND, for a frame mesh, adds attribute 11, the previous frame's position from vertex
// buffer 1, which the present's blend in records row 0 blends toward the current one; its table is vertex buffer 2.
// MESH_BLEND_COLOR, with MESH_BLEND and MESH_COMBINER for a 2D frame mesh with color 0 and no color 1
// (SL_DRAW_SMOOTH_2D), puts the previous frame's color 0 at attribute 3, from vertex buffer 1, and blends color 0 as
// the position; color 1 is 0. MESH_BLEND_UV, with MESH_BLEND_COLOR for such a mesh with texture coordinates 0 and
// none 1, puts the previous frame's coordinates 0 at attribute 4, from vertex buffer 1, and blends them the same;
// coordinates 1 read the position, as a set the mesh lacks does.
// MESH_SKIN, for a mesh with joints, adds attribute 15, the vertex's joints, moves the table entry to attribute 11, and
// adds the vertex storage buffers of the frame's transforms, the draws' handles to them and, with MESH_MOTION, the last
// present's transforms: the transform x of its joints names takes the vertex to world space, its normal matrix takes
// the normal, binormal and tangent there, and the rest draws it as a rigid draw whose model is the identity.
// MESH_WEIGHTS, with MESH_SKIN for a mesh with joints and weights, adds the vertex storage buffer after those of the
// weights and reads the vertex's index: the vertex is the sum, joint x to w, of each joint of nonzero weight's
// transform of it times the weight. MESH_TERMS, with MESH_SKIN for a mesh with terms (sl_mesh_desc::terms), has no
// attribute 15: it adds the same storage buffer, of each vertex's terms, and reads the vertex's index. The vertex is
// the sum, its terms in order, of each term of nonzero weight's position taken by the transform its joint names times
// its weight; its normal the same of each term's normal by the joint's normal matrix, and its binormal and tangent of
// its own by it. The fragment block's row goes out at location 12.
// Every float operation is exact, so that no driver fuses a multiply and an add: each float local is precise, each
// float a helper computes is assigned to a precise local before it is returned, and a dot product is written as its
// multiplies and adds (exact.hlsli), a matrix times a vector as one for each component, never as OpDot or a matrix
// product, which drivers fuse even when they are marked.
#ifndef SONAR_SHADERS_MESH_HLSLI
#define SONAR_SHADERS_MESH_HLSLI

#include "exact.hlsli"
#include "motion.hlsli"

#ifdef MESH_COMBINER
#define MESH_COLOR
#define MESH_UV
#endif

// The present's records (gpu_sink.cpp, Records), rows of 16 bytes read where the draw reads them. Row 0 is the
// present's blend. The table entry at attribute 15, or 11 with MESH_SKIN, names the instance's record and its
// fragment block. A record's first row holds its generate block's row, its light block's row, where its transforms'
// handles start in refs with MESH_SKIN, and its view's row, whose x and y are the viewport's half size in pixels, y
// negated, as pixels go down; then its clip from model, or with MESH_SKIN from world, four rows, element (row r,
// column c) in row r's component c; with MESH_MOTION the last present's after it; and, lit or embossed, its six eye
// rows (Light).
ByteAddressBuffer records : register(t0, space0);

uint4 record_uint4(uint row) { return records.Load4(row * 16u); }
float4 record_float4(uint row) { return asfloat(records.Load4(row * 16u)); }

// The matrix whose rows are r0 to r2, or the record's four from row, times v: an exact dot a component.
float3 times_rows(float4 r0, float4 r1, float4 r2, float4 v) {
    precise const float3 product = float3(exact_dot(r0, v), exact_dot(r1, v), exact_dot(r2, v));
    return product;
}
float3 times_rows(float3 r0, float3 r1, float3 r2, float3 v) {
    precise const float3 product = float3(exact_dot(r0, v), exact_dot(r1, v), exact_dot(r2, v));
    return product;
}
float4 record_times(uint row, float4 v) {
    precise const float4 product = float4(exact_dot(record_float4(row), v), exact_dot(record_float4(row + 1u), v),
                                          exact_dot(record_float4(row + 2u), v), exact_dot(record_float4(row + 3u), v));
    return product;
}

#ifdef MESH_MOTION
#define MESH_EYE_ROW 9u // after the record's first row and its two matrices
#else
#define MESH_EYE_ROW 5u
#endif

#ifdef MESH_SKIN
// The frame's transforms, by handle id - 1, world from model: each its three rows, then its normal matrix's
// (gpu_sink.cpp, copy_transforms), 96 bytes.
ByteAddressBuffer transforms : register(t1, space0);
ByteAddressBuffer refs : register(t2, space0); // each draw's transforms' handle ids, in order, a uint each
#ifdef MESH_MOTION
ByteAddressBuffer previous_transforms : register(t3, space0); // as the last present had them: their three rows alone
#endif

float4 transform_row(uint h, uint row) { return asfloat(transforms.Load4((h - 1u) * 96u + row * 16u)); }
#endif

#ifdef MESH_TERMS
// Each mesh with terms' rows of 16 bytes (gpu_sink.cpp, mesh_terms): a draw's vertex's is at the word ahead of its
// handles in refs plus the vertex's index (weights_place), and holds the rows from it to its first term's and its term
// count; each term two rows, its joint as a word, its weight and its position's x and y, then its position's z and
// its normal.
#ifdef MESH_MOTION
ByteAddressBuffer terms : register(t4, space0);
#else
ByteAddressBuffer terms : register(t3, space0);
#endif

// The vertex's first term's row and its term count.
uint2 vertex_terms(uint head_z, uint vertex_index) {
    const uint row = refs.Load((head_z - 1u) * 4u) + vertex_index;
    const uint2 entry = terms.Load2(row * 16u);
    return uint2(row + entry.x, entry.y);
}
// Term t's two rows.
float4 term_row(uint2 at, uint t, uint row) { return asfloat(terms.Load4((at.x + t * 2u + row) * 16u)); }
// The handle of the transform term t's joint names, the draw's first for a term of weight 0, which it always has, so
// no handle past its own is read.
uint term_handle(uint head_z, float4 first) {
    const uint joint = first.y != 0.0 ? asuint(first.x) : 0u;
    return refs.Load((head_z + joint) * 4u);
}
// The sum, its terms in order, of each term of nonzero weight's position taken by the transform its joint names times
// its weight, from 0.
float3 terms_point(uint head_z, uint2 at) {
    precise float3 sum = float3(0.0, 0.0, 0.0);
    for (uint t = 0u; t < at.y; ++t) {
        const float4 first = term_row(at, t, 0u);
        if (first.y == 0.0)
            continue;
        const float4 second = term_row(at, t, 1u);
        const uint h = refs.Load((head_z + asuint(first.x)) * 4u);
        precise const float3 taken = times_rows(transform_row(h, 0u), transform_row(h, 1u), transform_row(h, 2u),
                                                float4(first.zw, second.x, 1.0));
        precise const float3 term = taken * first.y;
        sum = sum + term;
    }
    return sum;
}
// The same for a vector by each joint's normal matrix, its rows' first three components: each term's normal, or with
// own v.
float3 terms_vector(uint head_z, uint2 at, bool own, float3 v) {
    precise float3 sum = float3(0.0, 0.0, 0.0);
    for (uint t = 0u; t < at.y; ++t) {
        const float4 first = term_row(at, t, 0u);
        if (first.y == 0.0)
            continue;
        const float4 second = term_row(at, t, 1u);
        const uint h = refs.Load((head_z + asuint(first.x)) * 4u);
        precise const float3 taken = times_rows(transform_row(h, 3u).xyz, transform_row(h, 4u).xyz,
                                                transform_row(h, 5u).xyz, own ? v : second.yzw);
        precise const float3 term = taken * first.y;
        sum = sum + term;
    }
    return sum;
}
#ifdef MESH_MOTION
// Where the last present showed the vertex: terms_point by its joints' transforms as they were then.
float3 terms_shown(uint head_z, uint2 at) {
    precise float3 sum = float3(0.0, 0.0, 0.0);
    for (uint t = 0u; t < at.y; ++t) {
        const float4 first = term_row(at, t, 0u);
        if (first.y == 0.0)
            continue;
        const float4 second = term_row(at, t, 1u);
        const uint shown_at = (refs.Load((head_z + asuint(first.x)) * 4u) - 1u) * 48u;
        precise const float3 taken =
            times_rows(asfloat(previous_transforms.Load4(shown_at)), asfloat(previous_transforms.Load4(shown_at + 16u)),
                       asfloat(previous_transforms.Load4(shown_at + 32u)), float4(first.zw, second.x, 1.0));
        precise const float3 term = taken * first.y;
        sum = sum + term;
    }
    return sum;
}
#endif
#endif

#ifdef MESH_WEIGHTS
// Each weighted mesh's weights, four floats a vertex: a draw's are at the word ahead of its handles in refs plus the
// vertex's index (gpu_sink.cpp, weights_place).
#ifdef MESH_MOTION
ByteAddressBuffer weights : register(t4, space0);
#else
ByteAddressBuffer weights : register(t3, space0);
#endif

// The sum, joint x to w, of the point p taken by the transform of each joint's handle hs[i] times the joint's weight,
// from 0: a joint of weight 0 adds nothing, whatever its transform makes.
float3 blend_point(uint4 hs, float4 w, float3 p) {
    precise float3 sum = float3(0.0, 0.0, 0.0);
    [unroll] for (uint i = 0u; i < 4u; ++i) {
        if (w[i] != 0.0) {
            precise const float3 taken = times_rows(transform_row(hs[i], 0u), transform_row(hs[i], 1u),
                                                    transform_row(hs[i], 2u), float4(p, 1.0));
            precise const float3 term = taken * w[i];
            sum = sum + term;
        }
    }
    return sum;
}
// The same for a vector, by each joint's normal matrix: its rows' first three components.
float3 blend_vector(uint4 hs, float4 w, float3 v) {
    precise float3 sum = float3(0.0, 0.0, 0.0);
    [unroll] for (uint i = 0u; i < 4u; ++i) {
        if (w[i] != 0.0) {
            precise const float3 taken =
                times_rows(transform_row(hs[i], 3u).xyz, transform_row(hs[i], 4u).xyz, transform_row(hs[i], 5u).xyz, v);
            precise const float3 term = taken * w[i];
            sum = sum + term;
        }
    }
    return sum;
}
#endif

#ifdef MESH_BLEND
// The position between the previous frame's and the current one at alpha a, either exactly where a is 0 or 1.
float3 blend_position(float3 previous, float3 current, float a) {
    precise const float3 blended =
        a < 0.5 ? previous + a * (current - previous) : current + (1.0 - a) * (previous - current);
    return blended;
}
#endif

#ifdef MESH_BLEND_COLOR
// Color 0 between the previous frame's and the current one, as blend_position. The input colors read through the
// blend: color 1 is none.
float4 blend_color(float4 previous, float4 current, float a) {
    precise const float4 blended =
        a < 0.5 ? previous + a * (current - previous) : current + (1.0 - a) * (previous - current);
    return blended;
}
#define MESH_INPUT_COLOR blended_color
#define MESH_INPUT_COLOR1 float4(0.0, 0.0, 0.0, 0.0)
#else
#define MESH_INPUT_COLOR input.color
#define MESH_INPUT_COLOR1 input.color1
#endif

#ifdef MESH_BLEND_UV
// Texture coordinates 0 between the previous frame's and the current ones, as blend_position.
float2 blend_uv(float2 previous, float2 current, float a) {
    precise const float2 blended =
        a < 0.5 ? previous + a * (current - previous) : current + (1.0 - a) * (previous - current);
    return blended;
}
#define MESH_INPUT_UV blended_uv
#define MESH_INPUT_UV1 input.position.xy
#else
#define MESH_INPUT_UV input.uv
#define MESH_INPUT_UV1 input.uv1
#endif

#ifdef MESH_COMBINER
// The material's coordinate generators and the draw's matrices for them, packed as the GPU sink packs them
// (gpu_sink.cpp, GenerateUniforms), from the record's generate row: texgen_count, vertex_inputs, channel_count and
// has_lights; then texgens, generator n in component n % 4 of the row n / 4 after it; then the generators' rows.
static uint generate_row;
static uint texgen_count; // 0: the mesh's coordinates, as they are
// Bit n: the mesh has texture coordinates n; bits 8 and 9: colors 0 and 1; bits 10 to 12: the normal, the binormal
// and the tangent.
static uint vertex_inputs;
static uint channel_count; // 0: the mesh's colors, unlit
static uint has_lights;    // 1: the record has a light block and eye rows, as the draw lights or embosses

// Generator n: its type in 2 bits, its source in 4 from bit 2, projected, abc1 and normalize at bits 6 to 8, and an
// emboss generator's light in 3 from bit 9.
uint texgen(uint n) { return records.Load((generate_row + 1u) * 16u + n * 4u); }
// Generator n's texture matrix in rows 6n to 6n + 2 and its post matrix in rows 6n + 3 to 6n + 5.
float4 texgen_row(uint row) { return record_float4(generate_row + 3u + row); }

// A lit or embossed draw's lights, in view space (gpu_sink.cpp, LightUniforms), from the record's light row. Read
// only when the draw lights or embosses, which is when the GPU sink writes it.
static uint light_row;
// COLOR0, COLOR1, ALPHA0 and ALPHA1: lit at bit 0, the material's and the ambient's source (1: the vertex) at bits 1
// and 2, the diffuse function in 2 bits from bit 3, the attenuation in 2 from bit 5 and the lights in 8 from bit 8.
static uint4 channels;
static uint4 light_colors; // ambient 0 and 1, then material 0 and 1, RGBA8 from the low byte
// Light n in rows 5n to 5n + 4: its position (w 0: none), its direction, its color 0 to 255, its angle coefficients
// and its distance coefficients.
float4 light(uint row) { return record_float4(light_row + 2u + row); }
#endif

struct Input {
    [[vk::location(0)]] float3 position : TEXCOORD0;
#ifdef MESH_COLOR
    [[vk::location(1)]] float4 color : TEXCOORD1;
#endif
#ifdef MESH_UV
    [[vk::location(2)]] float2 uv : TEXCOORD2;
#endif
#ifdef MESH_BLEND_COLOR
    [[vk::location(3)]] float4 previous_color : TEXCOORD3;
#elif defined(MESH_COMBINER)
    [[vk::location(3)]] float4 color1 : TEXCOORD3;
#endif
#ifdef MESH_BLEND_UV
    [[vk::location(4)]] float2 previous_uv : TEXCOORD4;
#elif defined(MESH_COMBINER)
    [[vk::location(4)]] float2 uv1 : TEXCOORD4;
#endif
#ifdef MESH_COMBINER
    [[vk::location(5)]] float2 uv2 : TEXCOORD5;
    [[vk::location(6)]] float2 uv3 : TEXCOORD6;
    [[vk::location(7)]] float2 uv4 : TEXCOORD7;
    [[vk::location(8)]] float2 uv5 : TEXCOORD8;
    [[vk::location(9)]] float2 uv6 : TEXCOORD9;
    [[vk::location(10)]] float2 uv7 : TEXCOORD10;
#endif
#ifdef MESH_BLEND
    [[vk::location(11)]] float3 previous_position : TEXCOORD11;
#endif
#ifdef MESH_COMBINER
    [[vk::location(12)]] float3 normal : TEXCOORD12;
    [[vk::location(13)]] float3 binormal : TEXCOORD13;
    [[vk::location(14)]] float3 tangent : TEXCOORD14;
#endif
#ifdef MESH_TERMS
    [[vk::location(11)]] uint2 table : TEXCOORD11; // the instance's record row and fragment row
    uint vertex_index : SV_VertexID;               // from the draw's first vertex, or its base vertex (weights_place)
#elif defined(MESH_WEIGHTS)
    [[vk::location(11)]] uint2 table : TEXCOORD11; // the instance's record row and fragment row
    [[vk::location(15)]] uint4 joints : TEXCOORD15;
    uint vertex_index : SV_VertexID; // from the draw's first vertex, or its base vertex (weights_place)
#elif defined(MESH_SKIN)
    [[vk::location(11)]] uint2 table : TEXCOORD11;  // the instance's record row and fragment row
    [[vk::location(15)]] uint4 joints : TEXCOORD15; // x alone is read
#else
    [[vk::location(15)]] uint2 table : TEXCOORD15; // the instance's record row and fragment row
#endif
};

struct Output {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
#ifdef MESH_COMBINER
    [[vk::location(1)]] float3 uv : TEXCOORD1;
    [[vk::location(2)]] float4 color1 : TEXCOORD2;
    [[vk::location(3)]] float3 uv1 : TEXCOORD3;
    [[vk::location(4)]] float3 uv2 : TEXCOORD4;
    [[vk::location(5)]] float3 uv3 : TEXCOORD5;
    [[vk::location(6)]] float3 uv4 : TEXCOORD6;
    [[vk::location(7)]] float3 uv5 : TEXCOORD7;
    [[vk::location(8)]] float3 uv6 : TEXCOORD8;
    [[vk::location(9)]] float3 uv7 : TEXCOORD9;
#elif defined(MESH_UV)
    [[vk::location(1)]] float2 uv : TEXCOORD1;
#endif
    MOTION_VARYINGS
    [[vk::location(12)]] nointerpolation uint fragment : TEXCOORD12; // the draw's fragment block's row
#ifdef MESH_POINTS
    [[vk::builtin("PointSize")]] float point_size : PSIZE;
#endif
};

#ifdef MESH_COMBINER
// v at unit length, or as it is, with false, when it has none.
bool normalize_nonzero(inout float3 v) {
    precise const float length_squared = exact_dot(v, v);
    if (length_squared <= 0.0)
        return false;
    precise const float3 unit = v * rsqrt(length_squared);
    v = unit;
    return true;
}

float safe_divide(float n, float d) {
    precise const float quotient = d == 0.0 ? (n > 0.0 ? 1.0 : 0.0) : n / d;
    return quotient;
}

float4 unpack_rgba8(uint c) { return float4(c & 255u, (c >> 8) & 255u, (c >> 16) & 255u, c >> 24); }

// How much of light i's color reaches a vertex at view-space position p with unit normal n through a channel with
// control c, as Dolphin's software renderer lights it (Source/Core/VideoBackends/Software/TransformUnit.cpp).
float light_scale(uint i, uint c, float3 p, float3 n) {
    precise const float3 dir = light(i * 5u + 1u).xyz, cos_att = light(i * 5u + 3u).xyz;
    precise float3 dist_att = light(i * 5u + 4u).xyz;
    precise float3 ldir = light(i * 5u).xyz - p;
    const uint diffuse = (c >> 3) & 3u, attenuation = (c >> 5) & 3u;
    precise float attn = 1.0;
    if (attenuation == 1u) { // spot
        precise const float dist2 = exact_dot(ldir, ldir), dist = sqrt(dist2);
        if (dist > 0.0)
            ldir /= dist;
        precise const float angle = max(0.0, exact_dot(dir, ldir));
        attn = safe_divide(max(0.0, cos_att.x + cos_att.y * angle + cos_att.z * angle * angle),
                           dist_att.x + dist_att.y * dist + dist_att.z * dist2);
    } else if (attenuation == 0u) { // specular: dir is the half-angle
        normalize_nonzero(ldir);
        precise const float facing = exact_dot(ldir, n);
        precise const float angle = facing >= 0.0 ? max(0.0, exact_dot(dir, n)) : 0.0;
        if (diffuse != 0u)
            normalize_nonzero(dist_att);
        attn = safe_divide(max(0.0, cos_att.x + cos_att.y * angle + cos_att.z * angle * angle),
                           dist_att.x + dist_att.y * angle + dist_att.z * angle * angle);
    } else if (!normalize_nonzero(ldir)) {
        ldir = n;
    }
    if (diffuse == 0u)
        return attn;
    precise const float d = exact_dot(ldir, n);
    precise const float scale = attn * (diffuse == 1u ? d : max(0.0, d));
    return scale;
}

// Lighting channel j's color and alpha (render.h, sl_combiner_lighting), 0 to 255, for a vertex at view-space
// position p with unit normal n and vertex color vtx, 0 to 255.
float4 channel_color(uint j, float3 p, float3 n, float4 vtx) {
    precise float4 result;
    [unroll] for (uint part = 0u; part < 2u; ++part) {
        const uint c = channels[j + part * 2u];
        precise const float4 material = (c & 2u) != 0u ? vtx : unpack_rgba8(light_colors[2u + j]);
        precise float4 l = float4(255.0, 255.0, 255.0, 255.0);
        if ((c & 1u) != 0u) {
            l = (c & 4u) != 0u ? vtx : unpack_rgba8(light_colors[j]);
            uint mask = (c >> 8u) & 0xFFu;
            while (mask != 0u) {
                const uint i = firstbitlow(mask);
                mask &= mask - 1u;
                l += light(i * 5u + 2u) * light_scale(i, c, p, n);
            }
        }
        // The sum truncated to 0 to 255, then the material scaled by it in 256ths, 255 reading as 256.
        const uint4 li = uint4(clamp(l, 0.0, 255.0));
        precise const float4 lit = float4((uint4(material) * (li + (li >> 7u))) >> 8u);
        if (part == 0u)
            result.rgb = lit.rgb;
        else
            result.a = lit.a;
    }
    return result;
}

// Generator n's s, t and q for a vertex with these sources, as Dolphin's vertex shader generator writes them out
// (Source/Core/VideoCommon/VertexShaderGen.cpp). colors holds colors 0 and 1, uvs the mesh's coordinates, earlier
// the earlier generators' results, and eye the view-space position, tangent and binormal an emboss generator reads.
float3 generate(uint n, float3 position, float4 colors[2], float2 uvs[8], float3 normal, float3 binormal,
                float3 tangent, float3 earlier[8], float3 eye_position, float3 eye_tangent, float3 eye_binormal) {
    const uint g = texgen(n);
    const uint type = g & 3u, source = (g >> 2) & 15u;
    if (type == 1u) {
        // The unit direction to the light, along the unnormalized tangent and binormal; none for a light the draw
        // lacks, or at the vertex.
        const uint light_index = (g >> 9) & 7u;
        precise const float4 position_row = light(light_index * 5u);
        precise float3 ldir = position_row.xyz - eye_position;
        if (position_row.w == 0.0 || !normalize_nonzero(ldir))
            ldir = float3(0.0, 0.0, 0.0);
        precise const float3 embossed =
            earlier[source] + float3(exact_dot(ldir, eye_tangent), exact_dot(ldir, eye_binormal), 0.0);
        return embossed;
    }
    if (type != 0u)
        return float3(colors[type & 1u].xy, 1.0);
    precise float4 coord = float4(0.0, 0.0, 1.0, 1.0);
    if (source == 0u)
        coord.xyz = position;
    else if (source == 1u)
        coord.xyz = normal;
    else if (source == 2u)
        coord = colors[0];
    else if (source == 3u)
        coord.xyz = binormal;
    else if (source == 4u)
        coord.xyz = tangent;
    else if (source < 13u)
        coord.xy = uvs[source - 5u];
    if ((g & 0x80u) == 0u)
        coord.z = 1.0;
    const uint row = n * 6u;
    precise float3 stq = float3(exact_dot(texgen_row(row), coord), exact_dot(texgen_row(row + 1u), coord),
                                (g & 0x40u) != 0u ? exact_dot(texgen_row(row + 2u), coord) : 1.0);
    if ((g & 0x100u) != 0u) {
        precise const float length_squared = exact_dot(stq, stq);
        if (length_squared > 0.0)
            stq *= rsqrt(length_squared);
    }
    precise const float4 post = float4(stq, 1.0);
    precise const float3 generated =
        float3(exact_dot(texgen_row(row + 3u), post), exact_dot(texgen_row(row + 4u), post),
               exact_dot(texgen_row(row + 5u), post));
    return generated;
}
#endif

Output main(Input input) {
    Output output;
    const uint record = input.table.x;
    const uint4 head = record_uint4(record);
#ifdef MESH_TERMS
    // The vertex's terms, summed.
    const uint2 at = vertex_terms(head.z, input.vertex_index);
    precise const float3 position = terms_point(head.z, at);
#elif defined(MESH_WEIGHTS)
    // The vertex's weights, and the handles of the transforms its joints name: a joint of weight 0 reads the draw's
    // first, which it always has, so no handle past its own is read.
    const float4 w = asfloat(weights.Load4((refs.Load((head.z - 1u) * 4u) + input.vertex_index) * 16u));
    const uint4 joints = uint4(w.x != 0.0 ? input.joints.x : 0u, w.y != 0.0 ? input.joints.y : 0u,
                               w.z != 0.0 ? input.joints.z : 0u, w.w != 0.0 ? input.joints.w : 0u);
    const uint4 hs = uint4(refs.Load((head.z + joints.x) * 4u), refs.Load((head.z + joints.y) * 4u),
                           refs.Load((head.z + joints.z) * 4u), refs.Load((head.z + joints.w) * 4u));
    precise const float3 position = blend_point(hs, w, input.position);
#elif defined(MESH_SKIN)
    // The handle of the transform the vertex's joint names, which takes it to world space.
    const uint h = refs.Load((head.z + input.joints.x) * 4u);
    precise const float3 position =
        times_rows(transform_row(h, 0u), transform_row(h, 1u), transform_row(h, 2u), float4(input.position, 1.0));
#elif defined(MESH_BLEND)
    precise const float3 position = blend_position(input.previous_position, input.position, record_float4(0u).x);
#else
    precise const float3 position = input.position;
#endif
#ifdef MESH_BLEND_COLOR
    precise const float4 blended_color = blend_color(input.previous_color, input.color, record_float4(0u).x);
#endif
#ifdef MESH_BLEND_UV
    precise const float2 blended_uv = blend_uv(input.previous_uv, input.uv, record_float4(0u).x);
#endif
    precise const float4 clip = record_times(record + 1u, float4(position, 1.0));
    output.position = clip;
    output.fragment = input.table.y;
#ifdef MESH_COLOR
    output.color = MESH_INPUT_COLOR;
#else
    output.color = float4(1.0, 1.0, 1.0, 1.0);
#endif
#ifdef MESH_COMBINER
    generate_row = head.x;
    const uint4 generate_head = record_uint4(generate_row);
    texgen_count = generate_head.x;
    vertex_inputs = generate_head.y;
    channel_count = generate_head.z;
    has_lights = generate_head.w;
    light_row = head.y;
    if (has_lights != 0u) {
        channels = record_uint4(light_row);
        light_colors = record_uint4(light_row + 1u);
    }
    output.color1 = MESH_INPUT_COLOR1;
    precise float2 uvs[8] = {MESH_INPUT_UV, MESH_INPUT_UV1, input.uv2, input.uv3,
                             input.uv4,     input.uv5,      input.uv6, input.uv7};
    precise float3 stq[8];
    // Colors as the combiner reads them, 0 to 1.
    precise float4 colors[2] = {
        (vertex_inputs & 0x100u) != 0u ? saturate(MESH_INPUT_COLOR) : float4(0.0, 0.0, 0.0, 0.0),
        (vertex_inputs & 0x200u) != 0u ? saturate(MESH_INPUT_COLOR1) : float4(0.0, 0.0, 0.0, 0.0)};
#ifdef MESH_TERMS
    // To world space by each term's joint's normal matrix, its rows' first three components, summed by their weights:
    // each term's own normal, and the vertex's binormal and tangent.
    precise const float3 none = float3(0.0, 0.0, 0.0);
    precise const float3 normal = (vertex_inputs & 0x400u) != 0u ? terms_vector(head.z, at, false, none) : none;
    precise const float3 binormal =
        (vertex_inputs & 0x800u) != 0u ? terms_vector(head.z, at, true, input.binormal) : float3(0.0, 0.0, 0.0);
    precise const float3 tangent =
        (vertex_inputs & 0x1000u) != 0u ? terms_vector(head.z, at, true, input.tangent) : float3(0.0, 0.0, 0.0);
#elif defined(MESH_WEIGHTS)
    // To world space by each joint's normal matrix, its rows' first three components, blended by the weights.
    precise const float3 normal =
        (vertex_inputs & 0x400u) != 0u ? blend_vector(hs, w, input.normal) : float3(0.0, 0.0, 0.0);
    precise const float3 binormal =
        (vertex_inputs & 0x800u) != 0u ? blend_vector(hs, w, input.binormal) : float3(0.0, 0.0, 0.0);
    precise const float3 tangent =
        (vertex_inputs & 0x1000u) != 0u ? blend_vector(hs, w, input.tangent) : float3(0.0, 0.0, 0.0);
#elif defined(MESH_SKIN)
    // To world space by the joint's normal matrix, its rows' first three components.
    precise float3 normal = float3(0.0, 0.0, 0.0), binormal = float3(0.0, 0.0, 0.0), tangent = float3(0.0, 0.0, 0.0);
    if ((vertex_inputs & 0x1C00u) != 0u) {
        const float3 n0 = transform_row(h, 3u).xyz, n1 = transform_row(h, 4u).xyz, n2 = transform_row(h, 5u).xyz;
        if ((vertex_inputs & 0x400u) != 0u)
            normal = times_rows(n0, n1, n2, input.normal);
        if ((vertex_inputs & 0x800u) != 0u)
            binormal = times_rows(n0, n1, n2, input.binormal);
        if ((vertex_inputs & 0x1000u) != 0u)
            tangent = times_rows(n0, n1, n2, input.tangent);
    }
#else
    precise const float3 normal = (vertex_inputs & 0x400u) != 0u ? input.normal : float3(0.0, 0.0, 0.0);
    precise const float3 binormal = (vertex_inputs & 0x800u) != 0u ? input.binormal : float3(0.0, 0.0, 0.0);
    precise const float3 tangent = (vertex_inputs & 0x1000u) != 0u ? input.tangent : float3(0.0, 0.0, 0.0);
#endif
    // View space, for lighting and emboss: the eye matrix's three rows, then the rotation's, their first three
    // components.
    precise float3 eye_position = float3(0.0, 0.0, 0.0), eye_normal = eye_position, eye_tangent = eye_position,
                   eye_binormal = eye_position;
    if (has_lights != 0u) {
        const uint e = record + MESH_EYE_ROW;
        const float3 r0 = record_float4(e + 3u).xyz, r1 = record_float4(e + 4u).xyz, r2 = record_float4(e + 5u).xyz;
        eye_position =
            times_rows(record_float4(e), record_float4(e + 1u), record_float4(e + 2u), float4(position, 1.0));
        if ((vertex_inputs & 0x400u) != 0u) {
            eye_normal = times_rows(r0, r1, r2, normal);
            normalize_nonzero(eye_normal);
        }
        if ((vertex_inputs & 0x1000u) != 0u)
            eye_tangent = times_rows(r0, r1, r2, tangent);
        if ((vertex_inputs & 0x800u) != 0u)
            eye_binormal = times_rows(r0, r1, r2, binormal);
    }
    if (channel_count != 0u) {
        // The vertex colors 0 to 255: color 0's, or color 1's when the mesh has it alone, and color 1's when it has
        // both; white for a channel without one.
        precise const float4 white = float4(255.0, 255.0, 255.0, 255.0);
        const bool has0 = (vertex_inputs & 0x100u) != 0u, has1 = (vertex_inputs & 0x200u) != 0u;
        precise const float4 vtx0 = has0 ? round(colors[0] * 255.0) : has1 ? round(colors[1] * 255.0) : white;
        precise const float4 vtx1 = has0 && has1 ? round(colors[1] * 255.0) : white;
        colors[0] = channel_color(0u, eye_position, eye_normal, vtx0) / 255.0;
        // Past the channel count, a channel is zero.
        colors[1] =
            channel_count > 1u ? channel_color(1u, eye_position, eye_normal, vtx1) / 255.0 : float4(0.0, 0.0, 0.0, 0.0);
        output.color = colors[0];
        output.color1 = colors[1];
    }
    if (texgen_count == 0u) {
        [unroll] for (uint n = 0u; n < 8u; ++n) stq[n] = float3(uvs[n], 1.0);
    } else {
        // A source the mesh lacks reads 0: its attribute reads the position.
        [unroll] for (uint n = 0u; n < 8u; ++n) {
            if ((vertex_inputs & (1u << n)) == 0u)
                uvs[n] = float2(0.0, 0.0);
            stq[n] = float3(0.0, 0.0, 1.0);
        }
        for (uint n = 0u; n < texgen_count; ++n)
            stq[n] = generate(n, position, colors, uvs, normal, binormal, tangent, stq, eye_position, eye_tangent,
                              eye_binormal);
    }
    output.uv = stq[0];
    output.uv1 = stq[1];
    output.uv2 = stq[2];
    output.uv3 = stq[3];
    output.uv4 = stq[4];
    output.uv5 = stq[5];
    output.uv6 = stq[6];
    output.uv7 = stq[7];
#elif defined(MESH_UV)
    output.uv = input.uv;
#endif
#ifdef MESH_MOTION
    precise const float4 pixels = float4(record_float4(head.w).xy, 1.0, 1.0);
    precise const float4 current = clip * pixels;
    output.motion_current = current;
#ifdef MESH_TERMS
    precise const float3 shown = terms_shown(head.z, at);
#elif defined(MESH_WEIGHTS)
    // Where the last present showed the vertex: by its joints' transforms as they were then, blended.
    precise float3 shown = float3(0.0, 0.0, 0.0);
    [unroll] for (uint i = 0u; i < 4u; ++i) {
        if (w[i] != 0.0) {
            const uint at = (hs[i] - 1u) * 48u;
            precise const float3 taken =
                times_rows(asfloat(previous_transforms.Load4(at)), asfloat(previous_transforms.Load4(at + 16u)),
                           asfloat(previous_transforms.Load4(at + 32u)), float4(input.position, 1.0));
            precise const float3 term = taken * w[i];
            shown = shown + term;
        }
    }
#elif defined(MESH_SKIN)
    // Where the last present showed the vertex: by its joint's transform as it was then.
    const uint shown_at = (h - 1u) * 48u;
    precise const float3 shown =
        times_rows(asfloat(previous_transforms.Load4(shown_at)), asfloat(previous_transforms.Load4(shown_at + 16u)),
                   asfloat(previous_transforms.Load4(shown_at + 32u)), float4(input.position, 1.0));
#elif defined(MESH_BLEND)
    precise const float3 shown = blend_position(input.previous_position, input.position, record_float4(0u).y);
#else
    precise const float3 shown = input.position;
#endif
    precise const float4 previous = record_times(record + 5u, float4(shown, 1.0)) * pixels;
    output.motion_previous = previous;
#endif
#ifdef MESH_POINTS
    output.point_size = 1.0;
#endif
    return output;
}

#endif
