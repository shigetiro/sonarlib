// The fragment shader of a mesh draw: the vertex color times the draw's color, discarded below the material's alpha
// cutoff. Fragment uniform buffer 0 holds both. MESH_MOTION and MESH_DEPTH_COLOR also
// write motion and depth (targets.hlsli).
#include "targets.hlsli"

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

#ifdef MESH_TARGETS
TargetOutput main(Input input) {
    TargetOutput output;
    output.color = shade(input);
    WRITE_MOTION(output, input);
    WRITE_DEPTH_COLOR(output, input.position.z);
    return output;
}
#else
float4 main(Input input) : SV_Target0 {
    return shade(input);
}
#endif
