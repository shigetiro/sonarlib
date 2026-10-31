// The fragment shader of a mesh draw: the vertex color times the draw's color, discarded below the material's alpha
// cutoff. Fragment uniform buffer 0 holds both. MESH_MOTION also writes motion (motion.hlsli).
#include "motion.hlsli"

cbuffer Draw : register(b0, space3) {
    float4 color;
    float alpha_cutoff; // 0: keeps every fragment
};

struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
    MOTION_VARYINGS
};

float4 shade(Input input) {
    const float4 result = input.color * color;
    if (result.a < alpha_cutoff)
        discard;
    return result;
}

#ifdef MESH_MOTION
MotionOutput main(Input input) {
    MotionOutput output;
    output.color = shade(input);
    output.motion = motion(input.motion_current, input.motion_previous);
    return output;
}
#else
float4 main(Input input) : SV_Target0 {
    return shade(input);
}
#endif
