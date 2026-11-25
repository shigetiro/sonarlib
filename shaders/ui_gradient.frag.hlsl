// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's gradients, as RmlUi's GL3 renderer draws them: linear, radial and conic, repeating or not, at the
// geometry's texture coordinates, which RmlUi gives in its pixels, times the vertex color. Fragment uniform buffer 0
// holds the gradient (ui_renderer.cpp, GradientUniforms). Colors are premultiplied.
cbuffer Gradient : register(b0, space3) {
    float4 colors[16];
    float4 positions[4]; // stop i is component i % 4 of positions[i / 4], normalized
    float2 p;            // linear: the start; radial and conic: the center
    float2 v;            // linear: the vector to the end; radial: the inverse radii; conic: the angle's unit vector
    uint kind;           // 0 linear, 1 radial, 2 conic, 3 to 5 the same repeating
    uint count;
    float2 pad;
};

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] float4 color : TEXCOORD1;
};

float stop(uint i) { return positions[i >> 2][i & 3]; }

float4 main(Input input) : SV_Target0 {
    const uint shape = kind % 3;
    const float2 d = input.uv - p;
    float t;
    if (shape == 0) {
        t = dot(v, d) / dot(v, v);
    } else if (shape == 1) {
        t = length(v * d);
    } else {
        const float2 r = float2(v.x * d.x + v.y * d.y, v.x * d.y - v.y * d.x);
        t = 0.5 + atan2(-r.x, r.y) / (2.0 * 3.14159265);
    }
    if (kind >= 3 && count > 0) {
        const float t0 = stop(0), span = stop(count - 1) - t0;
        t = t0 + (t - t0) - span * floor((t - t0) / span);
    }
    float4 color = colors[0];
    for (uint i = 1; i < count; ++i)
        color = lerp(color, colors[i], smoothstep(stop(i - 1), stop(i), t));
    return input.color * color;
}
