// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's vertex shader for a draw under a transform (src/core/render/ui_renderer.hpp): as ui.vert, with
// positions in the overlay's viewport units mapped to clip space by a matrix in vertex uniform buffer 0, the transform
// and the viewport's mapping in one. Attribute 0 is the position, 1 the texture coordinates and 2 the color. Depth is
// not used: z is 0.
cbuffer UiTransform : register(b0, space1) {
    // Clip space from viewport units, stored column by column: element (row r, column c) is float c * 4 + r.
    float4x4 clip_from_viewport;
};

struct Input {
    [[vk::location(0)]] float2 position : TEXCOORD0;
    [[vk::location(1)]] float2 uv : TEXCOORD1;
    [[vk::location(2)]] float4 color : TEXCOORD2;
};

struct Output {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

Output main(Input input) {
    Output output;
    const float4 p = mul(clip_from_viewport, float4(input.position, 0.0, 1.0));
    output.position = float4(p.xy, 0.0, p.w);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}
