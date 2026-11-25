// SPDX-License-Identifier: GPL-3.0-or-later
// A view's clear: one triangle over the whole target at a chosen depth, which the view's viewport and scissor
// confine. Draw 3 vertices with no vertex buffer, with solid_color.frag for the color. Vertex uniform buffer 0
// holds the depth, 0 (near) to 1 (far).
cbuffer Clear : register(b0, space1) {
    float depth;
};

float4 main(uint vertex_id : SV_VertexID) : SV_Position {
    const float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);
    return float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
}
