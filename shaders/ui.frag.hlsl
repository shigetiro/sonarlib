// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's fragment shader: fragment texture 0 at ui.vert's texture coordinates, times its color.
Texture2D<float4> ui_texture : register(t0, space2);
SamplerState ui_sampler : register(s0, space2);

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

float4 main(Input input) : SV_Target0 {
    return ui_texture.Sample(ui_sampler, input.uv) * input.color;
}
