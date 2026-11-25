// SPDX-License-Identifier: GPL-3.0-or-later
// SMAA's first pass in the GPU sink's post chain (smaa.hlsli): luma edges of the image, into an RG target cleared
// to 0 beforehand, since pixels without edges are discarded. Fragment texture 0 is the image.
Texture2D colorTex : register(t0, space2);

#include "smaa.hlsli"
#include "../third_party/smaa/SMAA.hlsl"

float4 main(FullscreenVertex input) : SV_Target0 {
    float4 offset[3];
    SMAAEdgeDetectionVS(input.uv, offset);
    return float4(SMAALumaEdgeDetectionPS(input.uv, offset, colorTex), 0.0, 0.0);
}
