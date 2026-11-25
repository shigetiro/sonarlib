// SPDX-License-Identifier: GPL-3.0-or-later
// What fullscreen.vert passes to the fragment shaders drawn with it.
#ifndef SONAR_SHADERS_FULLSCREEN_HLSLI
#define SONAR_SHADERS_FULLSCREEN_HLSLI

struct FullscreenVertex {
    float4 position : SV_Position;
    // Texture coordinates, (0, 0) at the target's top-left corner and (1, 1) at its bottom-right.
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

#endif
