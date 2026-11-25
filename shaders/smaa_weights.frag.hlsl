// SPDX-License-Identifier: GPL-3.0-or-later
// SMAA's second pass in the GPU sink's post chain (smaa.hlsli): blending weights from the edges, into a target
// cleared to 0. Fragment textures 0 to 2 are the edges and SMAA's area and search textures.
Texture2D edgesTex : register(t0, space2);
Texture2D areaTex : register(t1, space2);
Texture2D searchTex : register(t2, space2);

#include "smaa.hlsli"
#include "../third_party/smaa/SMAA.hlsl"

float4 main(FullscreenVertex input) : SV_Target0 {
    float2 pixcoord;
    float4 offset[3];
    SMAABlendingWeightCalculationVS(input.uv, pixcoord, offset);
    return SMAABlendingWeightCalculationPS(input.uv, pixcoord, offset, edgesTex, areaTex, searchTex, float4(0, 0, 0, 0));
}
