// SPDX-License-Identifier: GPL-3.0-or-later
// Samples fragment texture 0 at fullscreen.vert's texture coordinates.
#include "fullscreen.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

float4 main(FullscreenVertex input) : SV_Target0 {
    return source_texture.Sample(source_sampler, input.uv);
}
