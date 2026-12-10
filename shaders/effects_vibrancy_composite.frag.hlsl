// SPDX-License-Identifier: GPL-3.0-or-later
// Composites the full-res vibrancy finish (effects_vibrancy.frag) onto the main scene target using affine blend
// (dst_out = offset + dst * scale; src_color = ONE, dst_color = SRC_ALPHA, alpha kept) so MSAA edge antialiasing is
// preserved intact while 2D HUD drawn afterward remains untouched.
#include "fullscreen.hlsli"

Texture2D<float4> vibrancy_texture : register(t0, space2);
SamplerState vibrancy_sampler : register(s0, space2);

float4 main(FullscreenVertex v) : SV_Target0 {
    return vibrancy_texture.Load(int3(int2(v.position.xy), 0));
}
