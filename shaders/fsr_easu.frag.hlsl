// SPDX-License-Identifier: GPL-3.0-or-later AND MIT
// The FSR 1 upscale of the GPU sink's post chain: AMD FidelityFX Super Resolution 1's EASU, edge-adaptive spatial
// upsampling, drawn with fullscreen.vert over a window's letterbox. It is ffxFsrEasuFloat, the non-packed 32-bit
// version, with its approximations kept, reading the 12 texels by Load where the original gathers them. Fragment
// uniform buffer 0 holds its constants (post_chain.cpp, EasuUniforms); fragment texture 0 is the source. Alpha, which
// EASU leaves out, is filtered bilinearly from the four nearest texels.
//
// Adapted from AMD's FidelityFX SDK v2.4.0 (github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK): FSR 1,
// Kits/FidelityFX/upscalers/fsr3/include/gpu/fsr1/ffx_fsr1.h, and the approximations of
// Kits/FidelityFX/api/internal/gpu/ffx_core_gpu_common.h, both of which the SDK's license lists under MIT:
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

cbuffer Easu : register(b0, space3) {
    // ffxFsrPopulateEasuConstants's con0: an output pixel to a position in the source, in texels from the first's center.
    float2 scale;
    float2 offset;
    float2 source; // the source's size in texels
    float2 output; // the letterbox's size in pixels
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

// ffx_core_gpu_common.h's approximations, which EASU's results depend on.
float rcp_low(float a) { return asfloat(0x7ef07ebbu - asuint(a)); }
float rsqrt_low(float a) { return asfloat(0x5f347d74u - (asuint(a) >> 1u)); }

float4 texel(int2 t) { return source_texture.Load(int3(clamp(t, int2(0, 0), int2(source) - 1), 0)); }

// Luma times 2.
float luma(float3 c) { return c.b * 0.5 + (c.r * 0.5 + c.g); }

// One tap's weight, added to the accumulated color and weight.
void tap(inout float3 color, inout float weight, float2 off, float2 dir, float2 len, float lob, float clp, float3 c) {
    // Rotate the offset by the direction, then stretch it.
    float2 v = float2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len;
    // Limit to the window, as at the corners 2 taps can easily be outside.
    const float d2 = min(v.x * v.x + v.y * v.y, clp);
    // An approximation of Lanczos 2 without sin(), rcp() or sqrt():
    // (25/16 * (2/5 * x^2 - 1)^2 - (25/16 - 1)) * (1/4 * x^2 - 1)^2, its lobe moved by lob.
    float wb = 2.0 / 5.0 * d2 - 1.0;
    float wa = lob * d2 - 1.0;
    wb *= wb;
    wa *= wa;
    wb = 25.0 / 16.0 * wb - (25.0 / 16.0 - 1.0);
    const float w = wb * wa;
    color += c * w;
    weight += w;
}

// The direction and length from one corner of the bilinear 2 x 2, weighted by w: the '+' around c,
//    a
//  b c d
//    e
void set(inout float2 dir, inout float len, float w, float la, float lb, float lc, float ld, float le) {
    const float dc = ld - lc, cb = lc - lb;
    const float dir_x = ld - lb;
    float len_x = saturate(abs(dir_x) * rcp_low(max(abs(dc), abs(cb))));
    dir.x += dir_x * w;
    len_x *= len_x;
    len += len_x * w;
    const float ec = le - lc, ca = lc - la;
    const float dir_y = le - la;
    float len_y = saturate(abs(dir_y) * rcp_low(max(abs(ec), abs(ca))));
    dir.y += dir_y * w;
    len_y *= len_y;
    len += len_y * w;
}

float4 main(FullscreenVertex input) : SV_Target0 {
    const float2 ip = floor(input.uv * output);
    float2 pp = ip * scale + offset;
    const float2 fp = floor(pp);
    pp -= fp;
    const int2 f0 = int2(fp);
    // The 12 taps around f:
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    const float4 b = texel(f0 + int2(0, -1)), c = texel(f0 + int2(1, -1));
    const float4 e = texel(f0 + int2(-1, 0)), f = texel(f0), g = texel(f0 + int2(1, 0)), h = texel(f0 + int2(2, 0));
    const float4 i = texel(f0 + int2(-1, 1)), j = texel(f0 + int2(0, 1)), k = texel(f0 + int2(1, 1));
    const float4 l = texel(f0 + int2(2, 1));
    const float4 n = texel(f0 + int2(0, 2)), o = texel(f0 + int2(1, 2));
    const float bl = luma(b.rgb), cl = luma(c.rgb), el = luma(e.rgb), fl = luma(f.rgb), gl = luma(g.rgb);
    const float hl = luma(h.rgb), il = luma(i.rgb), jl = luma(j.rgb), kl = luma(k.rgb), ll = luma(l.rgb);
    const float nl = luma(n.rgb), ol = luma(o.rgb);

    // Direction and length, interpolated bilinearly over f, g, j and k.
    float2 dir = float2(0.0, 0.0);
    float len = 0.0;
    set(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bl, el, fl, gl, jl);
    set(dir, len, pp.x * (1.0 - pp.y), cl, fl, gl, hl, kl);
    set(dir, len, (1.0 - pp.x) * pp.y, fl, il, jl, kl, nl);
    set(dir, len, pp.x * pp.y, gl, jl, kl, ll, ol);

    // Normalize with the approximation, and clean up close to zero.
    const float2 dir2 = dir * dir;
    float dir_r = dir2.x + dir2.y;
    const bool zero = dir_r < 1.0 / 32768.0;
    dir_r = zero ? 1.0 : rsqrt_low(dir_r);
    dir.x = zero ? 1.0 : dir.x;
    dir *= dir_r;
    // From 0 to 2 into 0 to 1, shaped with a square.
    len = len * 0.5;
    len *= len;
    // Stretch the kernel from 1 horizontally or vertically to sqrt(2) on a diagonal.
    const float stretch = (dir.x * dir.x + dir.y * dir.y) * rcp_low(max(abs(dir.x), abs(dir.y)));
    // The anisotropic length after rotation: x from 1 to stretch on edges, y from 1 to 2 times on edges.
    const float2 len2 = float2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    // The window moves from +/- sqrt(2) to slightly beyond 2 with the amount of edge.
    const float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    // The clipping point of distance squared, at the end of the window.
    const float clp = rcp_low(lob);

    // Clamp to the 4 nearest, to remove ringing.
    const float3 min4 = min(min(f.rgb, g.rgb), min(j.rgb, k.rgb));
    const float3 max4 = max(max(f.rgb, g.rgb), max(j.rgb, k.rgb));
    float3 color = float3(0.0, 0.0, 0.0);
    float weight = 0.0;
    tap(color, weight, float2(0.0, -1.0) - pp, dir, len2, lob, clp, b.rgb);
    tap(color, weight, float2(1.0, -1.0) - pp, dir, len2, lob, clp, c.rgb);
    tap(color, weight, float2(-1.0, 1.0) - pp, dir, len2, lob, clp, i.rgb);
    tap(color, weight, float2(0.0, 1.0) - pp, dir, len2, lob, clp, j.rgb);
    tap(color, weight, float2(0.0, 0.0) - pp, dir, len2, lob, clp, f.rgb);
    tap(color, weight, float2(-1.0, 0.0) - pp, dir, len2, lob, clp, e.rgb);
    tap(color, weight, float2(1.0, 1.0) - pp, dir, len2, lob, clp, k.rgb);
    tap(color, weight, float2(2.0, 1.0) - pp, dir, len2, lob, clp, l.rgb);
    tap(color, weight, float2(2.0, 0.0) - pp, dir, len2, lob, clp, h.rgb);
    tap(color, weight, float2(1.0, 0.0) - pp, dir, len2, lob, clp, g.rgb);
    tap(color, weight, float2(1.0, 2.0) - pp, dir, len2, lob, clp, o.rgb);
    tap(color, weight, float2(0.0, 2.0) - pp, dir, len2, lob, clp, n.rgb);
    const float3 rgb = min(max4, max(min4, color * (1.0 / weight)));
    const float alpha = lerp(lerp(f.a, g.a, pp.x), lerp(j.a, k.a, pp.x), pp.y);
    return float4(rgb, alpha);
}
