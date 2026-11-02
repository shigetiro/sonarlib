// The vertex shader of a mesh draw (rendering.md, GPU sink), one variant per vertex input set: the file that
// includes this defines MESH_COLOR when the mesh has colors, MESH_UV when a textured draw reads its texture
// coordinates, MESH_COMBINER for a combiner draw, which reads every set, and MESH_POINTS for point lists, which must
// write a point size. Vertex uniform buffer 0 holds the transform of each instance; attribute 0 is the position,
// attribute 1 the color and attribute 2 the texture coordinates. A combiner draw's attribute 3 is color 1,
// attributes 4 to 10 are texture coordinates 1 to 7 and 12 to 14 the normal, binormal and tangent; the next vertex
// uniform buffer holds its coordinate generators, and its coordinates go out as s, t and q. MESH_MOTION adds the last
// present's transforms and the motion varyings (motion.hlsli). MESH_BLEND, for a frame mesh, adds attribute 11, the
// previous frame's position from vertex buffer 1, and vertex uniform buffer 1, which blends it toward the current
// one.
#ifndef SONAR_SHADERS_MESH_HLSLI
#define SONAR_SHADERS_MESH_HLSLI

#include "motion.hlsli"

#ifdef MESH_COMBINER
#define MESH_COLOR
#define MESH_UV
#endif

// Model space to clip space, stored column by column: element (row r, column c) is float c * 4 + r. A batch of
// draws is drawn as instances, as many as the buffer holds within the 4 KiB SDL_GPU binds of it on Vulkan.
#ifdef MESH_MOTION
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
    uint2 generate_unused;
    // Generator n in component n % 4 of texgens[n / 4]: its type in 2 bits, its source in 4 from bit 2, and
    // projected, abc1 and normalize at bits 6 to 8.
    uint4 texgens[2];
    // Generator n's texture matrix in rows 6n to 6n + 2 and its post matrix in rows 6n + 3 to 6n + 5.
    float4 texgen_rows[48];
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
// Generator n's s, t and q for a vertex with these sources, as Dolphin's vertex shader generator writes them out
// (Source/Core/VideoCommon/VertexShaderGen.cpp). colors holds colors 0 and 1, uvs the mesh's coordinates.
float3 generate(uint n, float3 position, float4 colors[2], float2 uvs[8], float3 normal, float3 binormal,
                float3 tangent) {
    const uint g = texgens[n / 4u][n % 4u];
    const uint type = g & 3u, source = (g >> 2) & 15u;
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
#ifdef MESH_BLEND
    const float3 position = blend_position(input.previous_position, input.position, blend_alpha.x);
#else
    const float3 position = input.position;
#endif
#ifdef MESH_MOTION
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
        // Colors as the combiner reads them, 0 to 1.
        float4 colors[2] = {(vertex_inputs & 0x100u) != 0u ? saturate(input.color) : float4(0.0, 0.0, 0.0, 0.0),
                            (vertex_inputs & 0x200u) != 0u ? saturate(input.color1) : float4(0.0, 0.0, 0.0, 0.0)};
        const float3 normal = (vertex_inputs & 0x400u) != 0u ? input.normal : float3(0.0, 0.0, 0.0);
        const float3 binormal = (vertex_inputs & 0x800u) != 0u ? input.binormal : float3(0.0, 0.0, 0.0);
        const float3 tangent = (vertex_inputs & 0x1000u) != 0u ? input.tangent : float3(0.0, 0.0, 0.0);
        [unroll]
        for (uint n = 0u; n < 8u; ++n)
            stq[n] = n < texgen_count ? generate(n, position, colors, uvs, normal, binormal, tangent)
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
#ifdef MESH_BLEND
    const float3 shown = blend_position(input.previous_position, input.position, blend_alpha.y);
#else
    const float3 shown = input.position;
#endif
    output.motion_previous = mul(instances[instance].previous_clip_from_model, float4(shown, 1.0)) * pixels;
#endif
#ifdef MESH_POINTS
    output.point_size = 1.0;
#endif
    return output;
}

#endif
