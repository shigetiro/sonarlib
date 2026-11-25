// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's vertex shader (src/core/render/ui_renderer.hpp): positions in the overlay's viewport units, mapped
// to clip space by a scale and an offset in vertex uniform buffer 0. Attribute 0 is the position, 1 the texture
// coordinates and 2 the color.
cbuffer UiTransform : register(b0, space1) {
    // Clip space from viewport units: xy scales, zw adds.
    float4 scale_offset;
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
    output.position = float4(input.position * scale_offset.xy + scale_offset.zw, 0.0, 1.0);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}
