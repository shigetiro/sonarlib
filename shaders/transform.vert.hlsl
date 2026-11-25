// SPDX-License-Identifier: GPL-3.0-or-later
// Transforms a position and passes a color through: the vertex shader of a basic mesh draw. Vertex uniform
// buffer 0 holds the transform; vertex attribute 0 is the position and attribute 1 the color.
cbuffer Transform : register(b0, space1) {
    // Model space to clip space, stored column by column: element (row r, column c) is float c * 4 + r.
    float4x4 clip_from_model;
};

struct Input {
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

struct Output {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
};

Output main(Input input) {
    Output output;
    output.position = mul(clip_from_model, float4(input.position, 1.0));
    output.color = input.color;
    return output;
}
