// SPDX-License-Identifier: GPL-3.0-or-later
// SMAA's last pass in the GPU sink's post chain (smaa.hlsli): the image blended with its neighbors by the weights,
// in gamma space, as the image is stored. Fragment textures 0 and 1 are the image and the weights.
Texture2D colorTex : register(t0, space2);
Texture2D blendTex : register(t1, space2);

#include "smaa.hlsli"
#include "../third_party/smaa/SMAA.hlsl"

float4 main(FullscreenVertex input) : SV_Target0 {
    float4 offset;
    SMAANeighborhoodBlendingVS(input.uv, offset);
    return SMAANeighborhoodBlendingPS(input.uv, offset, colorTex, blendTex);
}
