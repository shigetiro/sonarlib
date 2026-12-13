// SPDX-License-Identifier: GPL-3.0-or-later
// What the ambient occlusion's shaders share: fragment uniform buffer 0 holds the occlusion (effect_chain.cpp,
// OcclusionUniforms), and how the scene view's depth turns into its w and a position in view space.
#ifndef SONAR_SHADERS_EFFECTS_HLSLI
#define SONAR_SHADERS_EFFECTS_HLSLI

#include "fullscreen.hlsli"

cbuffer Occlusion : register(b0, space3) {
    uint mode;      // effects_upsample.frag: 1, the cover holds the see-through layers' marks
    float strength; // the estimator's
    float fade;     // where the darkening starts to fade, as a share of far_w
    float far_w;    // the far distance's w; 0: no fade
    float2 origin;  // a pixel p of the pass reads its source at origin + p * ratio
    float2 ratio;
    float2 center; // the projection's center, in the target's pixels
    float2 focal;  // the target's pixels for a unit of x / w and of y / w
    float numerator; // w = numerator / (ndc * p32 - p22)
    float p32;
    float p22;
    float min_depth; // ndc = (depth - min_depth) * depth_scale
    float depth_scale;
    float w_unit;  // w as the half-size textures keep it, w * w_unit
    float z_scale; // view space's z for a unit of w
    float radius;  // the estimator's, in the target's pixels
    int2 low;      // the pixels read, clamped to these
    int2 high;
    int2 blur_step; // the blur's: a texel along its axis
    int2 half_high; // the half-size part's last texel
    uint max_mip;       // highest mip level available in the half-size w / normal pyramid
    float world_radius; // world-space AO reach when scene.world_meter > 0; 0 keeps pure screen-space radius
    uint pad2;
    uint pad3;
};

// The w of a depth; 0 at the far plane and past it, where nothing is darkened.
float w_of(float depth) {
    const float ndc = (depth - min_depth) * depth_scale;
    if (!(ndc < 1.0))
        return 0.0;
    const float w = numerator / (ndc * p32 - p22);
    return w > 0.0 && w < 3.0e38 ? w : 0.0;
}

// A pixel's position in view space at w: x right, y up, z away from the eye.
float3 view_position(float2 pixel, float w) {
    return float3((pixel - center) * w / focal * float2(1.0, -1.0), w * z_scale);
}

#endif
