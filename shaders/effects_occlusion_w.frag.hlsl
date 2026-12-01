// SPDX-License-Identifier: GPL-3.0-or-later
// The kept scene's w, drawn with fullscreen.vert into the top-left of a half-size r32_float texture: each texel the w
// of the main depth's pixel under its center, which the screen reflections' march reads. Fragment uniform buffer 0
// holds the occlusion (effects.hlsli); fragment texture 0 is the main depth, or its resolved color, read by its
// texels. A pixel at the far plane, 0. The ambient occlusion reads the nearest surface of each texel's footprint
// instead (effects_occlusion_depth.frag).
#include "effects.hlsli"

Texture2D<float4> depth_texture : register(t0, space2);
SamplerState depth_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const int2 p = clamp(int2(floor(origin + v.position.xy * ratio)), low, high);
    return float4(w_of(depth_texture.Load(int3(p, 0)).r), 0.0, 0.0, 0.0);
}
