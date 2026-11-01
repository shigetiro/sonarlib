// The vertex shader of a mesh draw (rendering.md, GPU sink), one variant per vertex input set: the file that
// includes this defines MESH_COLOR when the mesh has colors, MESH_UV when a textured draw reads its texture
// coordinates, MESH_COMBINER for a combiner draw, which reads every set, and MESH_POINTS for point lists, which must
// write a point size. Vertex uniform buffer 0 holds the transform of each instance; attribute 0 is the position,
// attribute 1 the color and attribute 2 the texture coordinates. A combiner draw's attribute 3 is color 1, and
// attributes 4 to 10 are texture coordinates 1 to 7. MESH_MOTION adds the last present's transforms and the motion
// varyings (motion.hlsli). MESH_BLEND, for a frame mesh, adds attribute 11, the previous frame's position from vertex
// buffer 1, and vertex uniform buffer 1, which blends it toward the current one.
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
};

struct Output {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
#ifdef MESH_UV
    [[vk::location(1)]] float2 uv : TEXCOORD1;
#endif
#ifdef MESH_COMBINER
    [[vk::location(2)]] float4 color1 : TEXCOORD2;
    [[vk::location(3)]] float2 uv1 : TEXCOORD3;
    [[vk::location(4)]] float2 uv2 : TEXCOORD4;
    [[vk::location(5)]] float2 uv3 : TEXCOORD5;
    [[vk::location(6)]] float2 uv4 : TEXCOORD6;
    [[vk::location(7)]] float2 uv5 : TEXCOORD7;
    [[vk::location(8)]] float2 uv6 : TEXCOORD8;
    [[vk::location(9)]] float2 uv7 : TEXCOORD9;
#endif
    MOTION_VARYINGS
#ifdef MESH_POINTS
    [[vk::builtin("PointSize")]] float point_size : PSIZE;
#endif
};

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
#ifdef MESH_UV
    output.uv = input.uv;
#endif
#ifdef MESH_COMBINER
    output.color1 = input.color1;
    output.uv1 = input.uv1;
    output.uv2 = input.uv2;
    output.uv3 = input.uv3;
    output.uv4 = input.uv4;
    output.uv5 = input.uv5;
    output.uv6 = input.uv6;
    output.uv7 = input.uv7;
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
