// SPDX-License-Identifier: GPL-3.0-or-later
// A copy of the main target into a texture, drawn with fullscreen.vert over the copy's size: GX's copy pipeline as
// Dolphin writes it (Source/Core/VideoCommon/TextureConverterShaderGen.cpp), in integers. It reads each pixel's color,
// or its 24-bit depth as three bytes, averaged over 2 x 2 blocks for a half copy; filters red, green and blue across
// the rows above and below; applies the gamma and the YUV conversion; and keeps what the format keeps, as a texture of
// that format samples it. Fragment uniform buffer 0 holds the copy (gpu_sink.cpp, CopyUniforms); fragment textures 0
// and 1 are the main target's color and depth.
//
// Below the render scale, or at a followed window's box, the target's top-left holds the frame in a drawn region that
// is not the render scale's size: each pixel read, in the render scale's pixels, is mapped into that region, its color
// sampled linearly with the position kept to the source rectangle's outer pixel centers, its depth at the drawn pixel
// it falls in.
#include "fullscreen.hlsli"

cbuffer Copy : register(b0, space3) {
    int2 origin;      // the source's top-left pixel in the target
    uint format;      // sl_copy_format
    uint flags;       // sl_copy_desc.flags
    int row_min;      // the filter's rows clamp to these
    int row_max;
    int column_max;   // the render scale's last column
    float gamma_rcp;  // 1 / gamma
    uint3 filter;     // the rows above, at and below, in 64ths
    uint lowered;     // nonzero: the drawn region is not the render scale's size, and color_sampler is linear
    float2 texel;     // 1 / the target's width and height
    float2 ratio;     // lowered: the drawn region's pixels a pixel of the render scale, across and down
    float2 clamp_min; // lowered: the source rectangle's first covered pixel center in the drawn region
    float2 clamp_max; // lowered: the source rectangle's last covered pixel center in the drawn region
};

Texture2D<float4> color_texture : register(t0, space2);
Texture2D<float4> depth_texture : register(t1, space2);
SamplerState color_sampler : register(s0, space2);
SamplerState depth_sampler : register(s1, space2);

static const uint copy_half = 0x1u;
static const uint copy_depth = 0x2u;
static const uint copy_intensity = 0x4u;
static const uint copy_no_alpha = 0x8u;

uint4 color_at(int x, int y) {
    float2 at = float2(x, y) + 0.5;
    if (lowered != 0u)
        at = clamp(at * ratio, clamp_min, clamp_max);
    return uint4(round(color_texture.SampleLevel(color_sampler, at * texel, 0.0) * 255.0));
}

uint4 depth_at(int x, int y) {
    float2 at = float2(x, y) + 0.5;
    if (lowered != 0u)
        at = clamp(floor(at * ratio) + 0.5, clamp_min, clamp_max);
    const float d = saturate(depth_texture.SampleLevel(depth_sampler, at * texel, 0.0).r);
    const uint z = uint(min(round(d * 16777215.0), 16777215.0));
    return uint4((z >> 16) & 255u, (z >> 8) & 255u, z & 255u, 255u);
}

// The pixel the filter reads `offset` rows from texel `at` of the copy.
uint4 read(int2 at, int offset) {
    const bool half_size = (flags & copy_half) != 0;
    if ((flags & copy_depth) != 0) {
        // Point sampled at the block's center, which lands on its bottom-right pixel.
        const int2 p = half_size ? origin + at * 2 + 1 : origin + at;
        return depth_at(clamp(p.x, 0, column_max), clamp(p.y + offset, row_min, row_max));
    }
    if (!half_size)
        return color_at(clamp(origin.x + at.x, 0, column_max), clamp(origin.y + at.y + offset, row_min, row_max));
    // Sampled linearly at the block's center: the two rows around it, or the clamp's row alone.
    const int x = origin.x + at.x * 2, x0 = clamp(x, 0, column_max), x1 = clamp(x + 1, 0, column_max);
    int lo = origin.y + at.y * 2 + offset, hi = lo + 1;
    if (lo < row_min)
        lo = hi = row_min;
    if (hi > row_max)
        lo = hi = row_max;
    return (color_at(x0, lo) + color_at(x1, lo) + color_at(x0, hi) + color_at(x1, hi)) >> 2;
}

// A value kept to its top 3, 4, 5 or 6 bits, which repeat below as a texture decodes them.
uint bits3(uint v) {
    const uint t = v >> 5;
    return (t << 5) | (t << 2) | (t >> 1);
}
uint bits4(uint v) { return (v >> 4) * 17u; }
uint bits5(uint v) { return (v & 0xF8u) | (v >> 5); }
uint bits6(uint v) { return (v & 0xFCu) | (v >> 6); }

float4 main(FullscreenVertex input) : SV_Target0 {
    const int2 at = int2(input.position.xy);
    const uint4 current = read(at, 0);
    uint3 rows = current.rgb * filter.y;
    if (filter.x != 0u)
        rows += read(at, -1).rgb * filter.x;
    if (filter.z != 0u)
        rows += read(at, 1).rgb * filter.z;
    // 64ths, kept to 9 bits as GX keeps them, then to 255.
    uint4 c = uint4(rows >> 6, (flags & copy_no_alpha) != 0 ? 255u : current.a);
    c = min(c & 0x1FFu, 255u);
    if (gamma_rcp != 1.0)
        c.rgb = uint3(round(pow(float3(c.rgb) / 255.0, gamma_rcp) * 255.0));
    if ((flags & copy_intensity) != 0) {
        const int3 v = int3(c.rgb);
        const int3 yuv = int3(66 * v.r + 129 * v.g + 25 * v.b + 16 * 256, -38 * v.r - 74 * v.g + 112 * v.b + 128 * 256,
                              112 * v.r - 94 * v.g - 18 * v.b + 128 * 256);
        c.rgb = uint3((yuv >> 8) + ((yuv >> 7) & 1));
    }

    uint4 o = c;
    switch (format) {
    case 0: o = bits4(c.r).xxxx; break;                               // R4
    case 1:                                                           // R8, again
    case 8: o = c.rrrr; break;                                        // R8
    case 2: o = uint4(bits4(c.r).xxx, bits4(c.a)); break;             // RA4
    case 3: o = c.rrra; break;                                        // RA8
    case 4: o = uint4(bits5(c.r), bits6(c.g), bits5(c.b), 255u); break; // RGB565
    case 5:                                                           // RGB5A3
        if ((c.a >> 5) == 7u)
            o = uint4(bits5(c.r), bits5(c.g), bits5(c.b), 255u);
        else
            o = uint4(bits4(c.r), bits4(c.g), bits4(c.b), bits3(c.a));
        break;
    case 7: o = c.aaaa; break;  // A8
    case 9: o = c.gggg; break;  // G8
    case 10: o = c.bbbb; break; // B8
    case 11: o = c.rrrg; break; // RG8
    case 12: o = c.gggb; break; // GB8
    case 15: o.a = 255u; break; // XFB
    default: break;             // RGBA8
    }
    return float4(o) / 255.0;
}
