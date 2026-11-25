// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
// The sharpen stage of the GPU sink's post chain: AMD FidelityFX Super Resolution 1's RCAS, robust contrast-adaptive
// sharpening, drawn with fullscreen.vert over a window's letterbox from the upscale's result at the letterbox's size.
// It is FsrRcasF, the non-packed 32-bit version, with alpha passed through (FSR_RCAS_PASSTHROUGH_ALPHA) and without the
// optional denoise. Two changes: the limiters' divisors are kept a tiny distance from 0, far below one 8-bit step,
// where the original divides 0 by 0 on black or white and leaves the result to the GPU; and the resolve divides
// exactly, where the original's approximate reciprocal scales even unsharpened pixels by 0.997, white to 254. Fragment
// uniform buffer 0 holds its constants (post_chain.cpp, RcasUniforms); fragment texture 0 is the source.
//
// Adapted from AMD's FidelityFX SDK v2.4.0 (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK): FSR 1,
// Kits/FidelityFX/upscalers/fsr3/include/gpu/fsr1/ffx_fsr1.h, which the SDK's license lists under MIT:
//
// Copyright (C) 2026 Advanced Micro Devices, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.
#include "fullscreen.hlsli"

cbuffer Rcas : register(b0, space3) {
    float sharpness; // FsrRcasCon's con.x: 2 to the power of minus the stops below the most, 0 to 1
    float pad0, pad1, pad2;
    float2 source;   // the source's size, which is the letterbox's, in texels
    float2 pad3;
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

// The limit beyond which sharpening looks unnatural.
static const float rcas_limit = 0.25 - 1.0 / 16.0;

float4 texel(int2 t) { return source_texture.Load(int3(clamp(t, int2(0, 0), int2(source) - 1), 0)); }

float max3(float a, float b, float c) { return max(a, max(b, c)); }
float min3(float a, float b, float c) { return min(a, min(b, c)); }
float3 max3(float3 a, float3 b, float3 c) { return max(a, max(b, c)); }
float3 min3(float3 a, float3 b, float3 c) { return min(a, min(b, c)); }

// Luma times 2.
float luma(float3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }

// How close to 0 the limiters' divisors come.
static const float tiny = 1.0 / 1048576.0;

float4 main(FullscreenVertex input) : SV_Target0 {
    // The cross of 5 taps:
    //    b
    //  d e f
    //    h
    const int2 sp = int2(floor(input.uv * source));
    const float3 b = texel(sp + int2(0, -1)).rgb;
    const float3 d = texel(sp + int2(-1, 0)).rgb;
    const float4 ee = texel(sp);
    const float3 e = ee.rgb;
    const float3 f = texel(sp + int2(1, 0)).rgb;
    const float3 h = texel(sp + int2(0, 1)).rgb;
    const float bl = luma(b), dl = luma(d), el = luma(e), fl = luma(f), hl = luma(h);
    // The ring's minimum and maximum.
    const float3 mn4 = min(min3(b, d, f), h);
    const float3 mx4 = max(max3(b, d, f), h);
    // The lobe that stays clear of clipping, from both sides; these need precise reciprocals.
    const float lower_limiter = saturate(el / max(min(min3(bl, dl, fl), hl), tiny));
    const float3 hit_min = mn4 / max(4.0 * mx4, tiny) * lower_limiter;
    const float3 hit_max = (1.0 - mx4) / min(4.0 * mn4 - 4.0, -tiny);
    const float3 lobe3 = max(-hit_min, hit_max);
    const float lobe = max(-rcas_limit, min(max3(lobe3.r, lobe3.g, lobe3.b), 0.0)) * sharpness;
    // The resolve, divided exactly: the weights sum to 1.
    return float4((lobe * b + lobe * d + lobe * h + lobe * f + e) / (4.0 * lobe + 1.0), ee.a);
}
