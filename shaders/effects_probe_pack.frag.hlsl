// SPDX-License-Identifier: GPL-3.0-or-later
// Packs one rendered face of the live 6-face environment probe (rendered with flipped X so entry.mirrored's reversed
// culling matches) into its tile of the 3x2 surroundings atlas (surround.hlsli): un-flips X, reconstructs world
// distance from the face's depth buffer (keeping skybox/far-plane hits at far so sky always reflects), and writes
// (sRGB color, world distance).
#include "fullscreen.hlsli"

cbuffer ProbePack : register(b0, space3) {
    float4 params; // near, far, most_distance, depth_sampled (> 0.5)
    float4 tile;   // origin_x, origin_y, inv_side, 0
};

Texture2D<float4> probe_color : register(t0, space2);
SamplerState probe_color_sampler : register(s0, space2);
Texture2D<float4> probe_depth : register(t1, space2);
SamplerState probe_depth_sampler : register(s1, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    const float2 local = (v.position.xy - tile.xy) * tile.z;
    const float2 src = float2(1.0 - local.x, local.y);
    const float3 color = probe_color.SampleLevel(probe_color_sampler, src, 0.0).rgb;
    const float near_plane = params.x, far_plane = params.y, most = params.z;
    float dist = min(far_plane, most);
    if (params.w > 0.5) {
        const float z = saturate(probe_depth.SampleLevel(probe_depth_sampler, src, 0.0).r);
        if (z < 0.99999) {
            const float forward = (near_plane * far_plane) / max(far_plane - z * (far_plane - near_plane), 1e-6);
            const float2 st = local * 2.0 - 1.0;
            dist = min(forward * length(float3(st.x, st.y, 1.0)), most);
        }
    }
    return float4(color, max(dist, 1e-4));
}
