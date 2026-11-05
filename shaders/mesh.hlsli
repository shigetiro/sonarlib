// The vertex shader of a mesh draw (rendering.md, GPU sink), one variant per vertex input set: the file that
// includes this defines MESH_COLOR when the mesh has colors, MESH_UV when a textured draw reads its texture
// coordinates, MESH_COMBINER for a combiner draw, which reads every set, and MESH_POINTS for point lists, which must
// write a point size. Vertex uniform buffer 0 holds the transform of each instance; attribute 0 is the position,
// attribute 1 the color and attribute 2 the texture coordinates. A combiner draw's attribute 3 is color 1,
// attributes 4 to 10 are texture coordinates 1 to 7 and 12 to 14 the normal, binormal and tangent; the next vertex
// uniform buffer holds its coordinate generators and the one after it its lights, and its coordinates go out as s, t
// and q. MESH_MOTION adds the last present's transforms and the motion varyings (motion.hlsli). MESH_BLEND, for a
// frame mesh, adds attribute 11, the previous frame's position from vertex buffer 1, and vertex uniform buffer 1,
// which blends it toward the current one. MESH_SKIN, for a mesh with joints, adds attribute 15, the vertex's joints,
// and the vertex storage buffers of the frame's transforms, the draws' handles to them and, with MESH_MOTION, the
// last present's transforms: the transform x of its joints names takes the vertex to world space, its normal matrix
// takes the normal, binormal and tangent there, and the rest draws it as a rigid draw whose model is the identity.
#ifndef SONAR_SHADERS_MESH_HLSLI
#define SONAR_SHADERS_MESH_HLSLI

#include "motion.hlsli"

#ifdef MESH_COMBINER
#define MESH_COLOR
#define MESH_UV
#endif

// Model space to clip space, stored column by column: element (row r, column c) is float c * 4 + r. A batch of
// draws is drawn as instances, as many as the buffer holds within the 4 KiB SDL_GPU binds of it on Vulkan.
#ifdef MESH_SKIN
// A draw of a mesh with joints: world space to clip space, as a rigid draw's model space, and in joints.x where its
// transforms' handles start in refs.
struct SkinInstance {
    float4x4 clip_from_world;
#ifdef MESH_MOTION
    float4x4 previous_clip_from_world; // as the last present had it
#endif
    uint4 joints;
};
cbuffer Transform : register(b0, space1) {
#ifdef MESH_MOTION
    float4 pixels_per_clip; // x and y: the viewport's half size in pixels, y negated, as pixels go down
    SkinInstance instances[28];
#else
    SkinInstance instances[51];
#endif
};

// A transform, world from model: its three rows, then its normal matrix's (gpu_sink.cpp, copy_transforms).
struct JointTransform {
    float4 rows[3];
    float4 normal_rows[3];
};
// A transform as the last present had it: its three rows alone.
struct ShownTransform {
    float4 rows[3];
};
StructuredBuffer<JointTransform> transforms : register(t0, space0); // the frame's, by handle id - 1
StructuredBuffer<uint> refs : register(t1, space0);                 // each draw's transforms' handle ids, in order
#ifdef MESH_MOTION
StructuredBuffer<ShownTransform> previous_transforms : register(t2, space0); // as the last present had them
#endif
#elif defined(MESH_MOTION)
struct Instance {
    float4x4 clip_from_model;
    float4x4 previous_clip_from_model; // as the last present had it
};
cbuffer Transform : register(b0, space1) {
    float4 pixels_per_clip; // x and y: the viewport's half size in pixels, y negated, as pixels go down
    Instance instances[31];
};
#else
cbuffer Transform : register(b0, space1) {
    float4x4 clip_from_model[64];
};
#endif

#ifdef MESH_BLEND
// x: the present's alpha; y: the alpha that stands for what the last present showed, for motion vectors.
cbuffer Blend : register(b1, space1) {
    float4 blend_alpha;
};

// The position between the previous frame's and the current one at alpha a, either exactly where a is 0 or 1.
float3 blend_position(float3 previous, float3 current, float a) {
    return a < 0.5 ? previous + a * (current - previous) : current + (1.0 - a) * (previous - current);
}
#endif

#ifdef MESH_COMBINER
// The material's coordinate generators and the draw's matrices for them, packed as the GPU sink packs them
// (gpu_sink.cpp, GenerateUniforms), in the buffer after the blend's.
#ifdef MESH_BLEND
cbuffer Generate : register(b2, space1) {
#else
cbuffer Generate : register(b1, space1) {
#endif
    uint texgen_count; // 0: the mesh's coordinates, as they are
    // Bit n: the mesh has texture coordinates n; bits 8 and 9: colors 0 and 1; bits 10 to 12: the normal, the
    // binormal and the tangent.
    uint vertex_inputs;
    uint channel_count; // 0: the mesh's colors, unlit
    uint has_lights;    // 1: Light is pushed, as the draw lights or embosses
    // Generator n in component n % 4 of texgens[n / 4]: its type in 2 bits, its source in 4 from bit 2, projected,
    // abc1 and normalize at bits 6 to 8, and an emboss generator's light in 3 from bit 9.
    uint4 texgens[2];
    // Generator n's texture matrix in rows 6n to 6n + 2 and its post matrix in rows 6n + 3 to 6n + 5.
    float4 texgen_rows[48];
};

// A lit or embossed draw's lights, in view space (gpu_sink.cpp, LightUniforms), in the buffer after Generate. Read
// only when the draw lights or embosses, which is when the GPU sink pushes it.
#ifdef MESH_BLEND
cbuffer Light : register(b3, space1) {
#else
cbuffer Light : register(b2, space1) {
#endif
    // COLOR0, COLOR1, ALPHA0 and ALPHA1: lit at bit 0, the material's and the ambient's source (1: the vertex) at
    // bits 1 and 2, the diffuse function in 2 bits from bit 3, the attenuation in 2 from bit 5 and the lights in 8
    // from bit 8.
    uint4 channels;
    uint4 light_colors; // ambient 0 and 1, then material 0 and 1, RGBA8 from the low byte
    // Light n in rows 5n to 5n + 4: its position (w 0: none), its direction, its color 0 to 255, its angle
    // coefficients and its distance coefficients.
    float4 lights[40];
    // Instance i's view from model in rows 6i to 6i + 2, and in rows 6i + 3 to 6i + 5 the rows whose 3x3 takes its
    // normal, binormal and tangent to view space: the view's rotation times its normal matrix. Both are the view
    // from world with MESH_SKIN. 32 instances.
    float4 eye_rows[192];
};
#endif

struct Input {
    [[vk::location(0)]] float3 position : TEXCOORD0;
#ifdef MESH_COLOR
    [[vk::location(1)]] float4 color : TEXCOORD1;
#endif
#ifdef MESH_UV
    [[vk::location(2)]] float2 uv : TEXCOORD2;
#endif
#ifdef MESH_COMBINER
    [[vk::location(3)]] float4 color1 : TEXCOORD3;
    [[vk::location(4)]] float2 uv1 : TEXCOORD4;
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
#ifdef MESH_SKIN
    [[vk::location(15)]] uint4 joints : TEXCOORD15; // x alone is read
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
#ifdef MESH_POINTS
    [[vk::builtin("PointSize")]] float point_size : PSIZE;
#endif
};

#ifdef MESH_COMBINER
// v at unit length, or as it is, with false, when it has none.
bool normalize_nonzero(inout float3 v) {
    const float length_squared = dot(v, v);
    if (length_squared <= 0.0)
        return false;
    v *= rsqrt(length_squared);
    return true;
}

float safe_divide(float n, float d) { return d == 0.0 ? (n > 0.0 ? 1.0 : 0.0) : n / d; }

float4 unpack_rgba8(uint c) { return float4(c & 255u, (c >> 8) & 255u, (c >> 16) & 255u, c >> 24); }

// How much of light i's color reaches a vertex at view-space position p with unit normal n through a channel with
// control c, as Dolphin's software renderer lights it (Source/Core/VideoBackends/Software/TransformUnit.cpp).
float light_scale(uint i, uint c, float3 p, float3 n) {
    const float3 dir = lights[i * 5u + 1u].xyz, cos_att = lights[i * 5u + 3u].xyz;
    float3 dist_att = lights[i * 5u + 4u].xyz;
    float3 ldir = lights[i * 5u].xyz - p;
    const uint diffuse = (c >> 3) & 3u, attenuation = (c >> 5) & 3u;
    float attn = 1.0;
    if (attenuation == 1u) { // spot
        const float dist2 = dot(ldir, ldir), dist = sqrt(dist2);
        if (dist > 0.0)
            ldir /= dist;
        const float angle = max(0.0, dot(dir, ldir));
        attn = safe_divide(max(0.0, cos_att.x + cos_att.y * angle + cos_att.z * angle * angle),
                           dist_att.x + dist_att.y * dist + dist_att.z * dist2);
    } else if (attenuation == 0u) { // specular: dir is the half-angle
        normalize_nonzero(ldir);
        const float angle = dot(ldir, n) >= 0.0 ? max(0.0, dot(dir, n)) : 0.0;
        if (diffuse != 0u)
            normalize_nonzero(dist_att);
        attn = safe_divide(max(0.0, cos_att.x + cos_att.y * angle + cos_att.z * angle * angle),
                           dist_att.x + dist_att.y * angle + dist_att.z * angle * angle);
    } else if (!normalize_nonzero(ldir)) {
        ldir = n;
    }
    if (diffuse == 0u)
        return attn;
    const float d = dot(ldir, n);
    return attn * (diffuse == 1u ? d : max(0.0, d));
}

// Lighting channel j's color and alpha (render.h, sl_combiner_lighting), 0 to 255, for a vertex at view-space
// position p with unit normal n and vertex color vtx, 0 to 255.
float4 channel_color(uint j, float3 p, float3 n, float4 vtx) {
    float4 result;
    [unroll]
    for (uint part = 0u; part < 2u; ++part) {
        const uint c = channels[j + part * 2u];
        const float4 material = (c & 2u) != 0u ? vtx : unpack_rgba8(light_colors[2u + j]);
        float4 l = float4(255.0, 255.0, 255.0, 255.0);
        if ((c & 1u) != 0u) {
            l = (c & 4u) != 0u ? vtx : unpack_rgba8(light_colors[j]);
            for (uint i = 0u; i < 8u; ++i)
                if ((c >> (8u + i) & 1u) != 0u)
                    l += lights[i * 5u + 2u] * light_scale(i, c, p, n);
        }
        // The sum truncated to 0 to 255, then the material scaled by it in 256ths, 255 reading as 256.
        const uint4 li = uint4(clamp(l, 0.0, 255.0));
        const float4 lit = float4((uint4(material) * (li + (li >> 7u))) >> 8u);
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
    const uint g = texgens[n / 4u][n % 4u];
    const uint type = g & 3u, source = (g >> 2) & 15u;
    if (type == 1u) {
        // The unit direction to the light, along the unnormalized tangent and binormal; none for a light the draw
        // lacks, or at the vertex.
        const uint light = (g >> 9) & 7u;
        float3 ldir = lights[light * 5u].xyz - eye_position;
        if (lights[light * 5u].w == 0.0 || !normalize_nonzero(ldir))
            ldir = float3(0.0, 0.0, 0.0);
        return earlier[source] + float3(dot(ldir, eye_tangent), dot(ldir, eye_binormal), 0.0);
    }
    if (type != 0u)
        return float3(colors[type & 1u].xy, 1.0);
    float4 coord = float4(0.0, 0.0, 1.0, 1.0);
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
    float3 stq = float3(dot(texgen_rows[row], coord), dot(texgen_rows[row + 1u], coord),
                        (g & 0x40u) != 0u ? dot(texgen_rows[row + 2u], coord) : 1.0);
    if ((g & 0x100u) != 0u) {
        const float length_squared = dot(stq, stq);
        if (length_squared > 0.0)
            stq *= rsqrt(length_squared);
    }
    const float4 post = float4(stq, 1.0);
    return float3(dot(texgen_rows[row + 3u], post), dot(texgen_rows[row + 4u], post),
                  dot(texgen_rows[row + 5u], post));
}
#endif

Output main(Input input, uint instance : SV_InstanceID) {
    Output output;
#ifdef MESH_SKIN
    // The handle of the transform the vertex's joint names, which takes it to world space.
    const uint h = refs[instances[instance].joints.x + input.joints.x];
    const JointTransform joint = transforms[h - 1u];
    const float3x4 world_from_model = float3x4(joint.rows[0], joint.rows[1], joint.rows[2]);
    const float3 position = mul(world_from_model, float4(input.position, 1.0));
#elif defined(MESH_BLEND)
    const float3 position = blend_position(input.previous_position, input.position, blend_alpha.x);
#else
    const float3 position = input.position;
#endif
#ifdef MESH_SKIN
    output.position = mul(instances[instance].clip_from_world, float4(position, 1.0));
#elif defined(MESH_MOTION)
    output.position = mul(instances[instance].clip_from_model, float4(position, 1.0));
#else
    output.position = mul(clip_from_model[instance], float4(position, 1.0));
#endif
#ifdef MESH_COLOR
    output.color = input.color;
#else
    output.color = float4(1.0, 1.0, 1.0, 1.0);
#endif
#ifdef MESH_COMBINER
    output.color1 = input.color1;
    float2 uvs[8] = {input.uv, input.uv1, input.uv2, input.uv3, input.uv4, input.uv5, input.uv6, input.uv7};
    float3 stq[8];
    // Colors as the combiner reads them, 0 to 1.
    float4 colors[2] = {(vertex_inputs & 0x100u) != 0u ? saturate(input.color) : float4(0.0, 0.0, 0.0, 0.0),
                        (vertex_inputs & 0x200u) != 0u ? saturate(input.color1) : float4(0.0, 0.0, 0.0, 0.0)};
#ifdef MESH_SKIN
    // To world space by the joint's normal matrix.
    const float3x3 world_from_normal =
        (float3x3)float3x4(joint.normal_rows[0], joint.normal_rows[1], joint.normal_rows[2]);
    const float3 normal = (vertex_inputs & 0x400u) != 0u ? mul(world_from_normal, input.normal) : float3(0.0, 0.0, 0.0);
    const float3 binormal =
        (vertex_inputs & 0x800u) != 0u ? mul(world_from_normal, input.binormal) : float3(0.0, 0.0, 0.0);
    const float3 tangent =
        (vertex_inputs & 0x1000u) != 0u ? mul(world_from_normal, input.tangent) : float3(0.0, 0.0, 0.0);
#else
    const float3 normal = (vertex_inputs & 0x400u) != 0u ? input.normal : float3(0.0, 0.0, 0.0);
    const float3 binormal = (vertex_inputs & 0x800u) != 0u ? input.binormal : float3(0.0, 0.0, 0.0);
    const float3 tangent = (vertex_inputs & 0x1000u) != 0u ? input.tangent : float3(0.0, 0.0, 0.0);
#endif
    // View space, for lighting and emboss.
    float3 eye_position = float3(0.0, 0.0, 0.0), eye_normal = eye_position, eye_tangent = eye_position,
           eye_binormal = eye_position;
    if (has_lights != 0u) {
        const uint e = instance * 6u;
        const float3x4 eye = float3x4(eye_rows[e], eye_rows[e + 1u], eye_rows[e + 2u]);
        const float3x3 rotation = (float3x3)float3x4(eye_rows[e + 3u], eye_rows[e + 4u], eye_rows[e + 5u]);
        eye_position = mul(eye, float4(position, 1.0));
        eye_normal = mul(rotation, normal);
        normalize_nonzero(eye_normal);
        eye_tangent = mul(rotation, tangent);
        eye_binormal = mul(rotation, binormal);
    }
    if (channel_count != 0u) {
        // The vertex colors 0 to 255: color 0's, or color 1's when the mesh has it alone, and color 1's when it has
        // both; white for a channel without one.
        const float4 white = float4(255.0, 255.0, 255.0, 255.0);
        const bool has0 = (vertex_inputs & 0x100u) != 0u, has1 = (vertex_inputs & 0x200u) != 0u;
        const float4 vtx0 = has0 ? round(colors[0] * 255.0) : has1 ? round(colors[1] * 255.0) : white;
        const float4 vtx1 = has0 && has1 ? round(colors[1] * 255.0) : white;
        colors[0] = channel_color(0u, eye_position, eye_normal, vtx0) / 255.0;
        // Past the channel count, a channel is zero.
        colors[1] = channel_count > 1u ? channel_color(1u, eye_position, eye_normal, vtx1) / 255.0
                                       : float4(0.0, 0.0, 0.0, 0.0);
        output.color = colors[0];
        output.color1 = colors[1];
    }
    if (texgen_count == 0u) {
        [unroll]
        for (uint n = 0u; n < 8u; ++n)
            stq[n] = float3(uvs[n], 1.0);
    } else {
        // A source the mesh lacks reads 0: its attribute reads the position.
        [unroll]
        for (uint n = 0u; n < 8u; ++n)
            if ((vertex_inputs & (1u << n)) == 0u)
                uvs[n] = float2(0.0, 0.0);
        [unroll]
        for (uint n = 0u; n < 8u; ++n)
            stq[n] = n < texgen_count ? generate(n, position, colors, uvs, normal, binormal, tangent, stq, eye_position,
                                                 eye_tangent, eye_binormal)
                                      : float3(0.0, 0.0, 1.0);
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
    const float4 pixels = float4(pixels_per_clip.xy, 1.0, 1.0);
    output.motion_current = output.position * pixels;
#ifdef MESH_SKIN
    // Where the last present showed the vertex: by its joint's transform as it was then.
    const ShownTransform previous = previous_transforms[h - 1u];
    const float3 shown =
        mul(float3x4(previous.rows[0], previous.rows[1], previous.rows[2]), float4(input.position, 1.0));
    output.motion_previous = mul(instances[instance].previous_clip_from_world, float4(shown, 1.0)) * pixels;
#else
#ifdef MESH_BLEND
    const float3 shown = blend_position(input.previous_position, input.position, blend_alpha.y);
#else
    const float3 shown = input.position;
#endif
    output.motion_previous = mul(instances[instance].previous_clip_from_model, float4(shown, 1.0)) * pixels;
#endif
#endif
#ifdef MESH_POINTS
    output.point_size = 1.0;
#endif
    return output;
}

#endif
