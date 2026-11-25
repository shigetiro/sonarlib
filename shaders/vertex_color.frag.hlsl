// SPDX-License-Identifier: GPL-3.0-or-later
// Outputs the color transform.vert passes on.
struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
};

float4 main(Input input) : SV_Target0 {
    return input.color;
}
