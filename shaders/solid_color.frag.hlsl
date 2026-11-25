// SPDX-License-Identifier: GPL-3.0-or-later
// Fills every fragment with one color from fragment uniform buffer 0. MESH_MOTION also writes no motion,
// MESH_DEPTH_COLOR the clear's depth and MESH_COVER no see-through layer (targets.hlsli), for clears of a target that
// has them.
#include "targets.hlsli"

cbuffer SolidColor : register(b0, space3) {
    float4 color;
};

#ifdef MESH_TARGETS
TargetOutput main(float4 position : SV_Position) {
    TargetOutput output;
    output.color = color;
#ifdef MESH_MOTION
    output.motion = float2(0.0, 0.0);
#endif
    WRITE_DEPTH_COLOR(output, position.z);
#ifdef MESH_COVER
    output.cover = float2(0.0, 0.0);
#endif
    return output;
}
#else
float4 main() : SV_Target0 {
    return color;
}
#endif
