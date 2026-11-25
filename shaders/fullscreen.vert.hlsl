// SPDX-License-Identifier: GPL-3.0-or-later
// One triangle that covers the whole target, made from the vertex index: draw 3 vertices with no vertex buffer.
// Vertices 0, 1 and 2 land at (-1, 1), (3, 1) and (-1, -3) in clip space.
#include "fullscreen.hlsli"

FullscreenVertex main(uint vertex_id : SV_VertexID) {
    const float2 uv = float2((vertex_id << 1) & 2, vertex_id & 2);
    FullscreenVertex output;
    output.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    output.uv = uv;
    return output;
}
