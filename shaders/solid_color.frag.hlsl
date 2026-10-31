// Fills every fragment with one color from fragment uniform buffer 0. MESH_MOTION also writes no motion
// (motion.hlsli), for clears of a target that has it.
#include "motion.hlsli"

cbuffer SolidColor : register(b0, space3) {
    float4 color;
};

#ifdef MESH_MOTION
MotionOutput main() {
    MotionOutput output;
    output.color = color;
    output.motion = float2(0.0, 0.0);
    return output;
}
#else
float4 main() : SV_Target0 {
    return color;
}
#endif
