// The vertex shader of a mesh draw (rendering.md, GPU sink), one variant per vertex input set: the file that
// includes this defines MESH_COLOR when the mesh has colors, MESH_UV when a textured draw reads its texture
// coordinates, and MESH_POINTS for point lists, which must write a point size. Vertex uniform buffer 0 holds the
// transform; attribute 0 is the position, attribute 1 the color and attribute 2 the texture coordinates.
#ifndef SONAR_SHADERS_MESH_HLSLI
#define SONAR_SHADERS_MESH_HLSLI

cbuffer Transform : register(b0, space1) {
    // Model space to clip space, stored column by column: element (row r, column c) is float c * 4 + r.
    float4x4 clip_from_model;
};

struct Input {
    [[vk::location(0)]] float3 position : TEXCOORD0;
#ifdef MESH_COLOR
    [[vk::location(1)]] float4 color : TEXCOORD1;
#endif
#ifdef MESH_UV
    [[vk::location(2)]] float2 uv : TEXCOORD2;
#endif
};

struct Output {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
#ifdef MESH_UV
    [[vk::location(1)]] float2 uv : TEXCOORD1;
#endif
#ifdef MESH_POINTS
    [[vk::builtin("PointSize")]] float point_size : PSIZE;
#endif
};

Output main(Input input) {
    Output output;
    output.position = mul(clip_from_model, float4(input.position, 1.0));
#ifdef MESH_COLOR
    output.color = input.color;
#else
    output.color = float4(1.0, 1.0, 1.0, 1.0);
#endif
#ifdef MESH_UV
    output.uv = input.uv;
#endif
#ifdef MESH_POINTS
    output.point_size = 1.0;
#endif
    return output;
}

#endif
