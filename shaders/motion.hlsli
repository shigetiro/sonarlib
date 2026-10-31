// Motion vectors (rendering.md, Motion vectors), in the variants that define MESH_MOTION. A mesh draw's vertex
// shader passes where the vertex is now and where it was at the last present, as clip positions whose x and y
// are scaled to the viewport's pixels; the fragment shader writes to color target 1 how far the surface moved
// back, from where it is to where it was, in pixels.
#ifndef SONAR_SHADERS_MOTION_HLSLI
#define SONAR_SHADERS_MOTION_HLSLI

#ifdef MESH_MOTION
#define MOTION_VARYINGS                                                                                                \
    [[vk::location(10)]] float4 motion_current : TEXCOORD10;                                                           \
    [[vk::location(11)]] float4 motion_previous : TEXCOORD11;

struct MotionOutput {
    float4 color : SV_Target0;
    float2 motion : SV_Target1;
};

float2 motion(float4 current, float4 previous) {
    return previous.xy / previous.w - current.xy / current.w;
}
#else
#define MOTION_VARYINGS
#endif

#endif
