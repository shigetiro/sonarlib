// The upscale stage of the GPU sink's post chain (rendering.md, Post-processing and upscaling): the main target
// scaled into a window's letterbox, drawn with fullscreen.vert over it, by point, bilinear, sharp bilinear, area or
// bicubic filtering. Fragment uniform buffer 0 holds the filter (post_chain.cpp, UpscaleUniforms); fragment texture
// 0 is the source, with a sampler that filters linearly and clamps.
#include "fullscreen.hlsli"

cbuffer Upscale : register(b0, space3) {
    uint mode; // post_chain.cpp's Filter
    uint pad0, pad1, pad2;
    float2 source;   // the source's size in texels
    float2 output;   // the letterbox's size in pixels
    float2 prescale; // sharp bilinear: the whole multiple of the source each axis is point-scaled to first
    float2 pad3;
};

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

static const uint filter_point = 0u;
static const uint filter_bilinear = 1u;
static const uint filter_sharp_bilinear = 2u;
static const uint filter_area = 3u;
static const uint filter_bicubic = 4u;

// Texel t of the source, clamped to its edges.
float4 texel(int2 t) { return source_texture.Load(int3(clamp(t, int2(0, 0), int2(source) - 1), 0)); }

// Catmull-Rom's weights for the four texels around a point a fraction t past the second.
float4 catmull_rom(float t) {
    const float t2 = t * t, t3 = t2 * t;
    return float4(-0.5 * t3 + t2 - 0.5 * t, 1.5 * t3 - 2.5 * t2 + 1.0, -1.5 * t3 + 2.0 * t2 + 0.5 * t,
                  0.5 * t3 - 0.5 * t2);
}

// Tap i of n along one axis of a span from a to b, in texels: the texel and its weight. A span over at most 64 texels
// takes each it touches, weighted by how much of it the span covers; a longer one takes 64 evenly spaced texels,
// weighted alike.
float2 area_tap(float a, float b, int first, int n, bool every, int i) {
    if (every) {
        const float t = float(first + i);
        return float2(t, min(t + 1.0, b) - max(t, a));
    }
    return float2(floor(a + (float(i) + 0.5) * (b - a) / float(n)), 1.0);
}

// The average of the source over the rectangle from a to b, in texels.
float4 area(float2 a, float2 b) {
    const int2 first = int2(floor(a));
    const int2 span = int2(ceil(b)) - first;
    const int2 n = min(span, int2(64, 64));
    float4 sum = float4(0.0, 0.0, 0.0, 0.0);
    float total = 0.0;
    [loop] for (int y = 0; y < n.y; ++y) {
        const float2 ty = area_tap(a.y, b.y, first.y, n.y, span.y <= 64, y);
        [loop] for (int x = 0; x < n.x; ++x) {
            const float2 tx = area_tap(a.x, b.x, first.x, n.x, span.x <= 64, x);
            const float w = tx.y * ty.y;
            sum += texel(int2(tx.x, ty.x)) * w;
            total += w;
        }
    }
    return total > 0.0 ? sum / total : texel(first);
}

float4 main(FullscreenVertex input) : SV_Target0 {
    const float2 p = input.uv * source; // in texels, 0 at the source's top-left corner
    switch (mode) {
    case filter_point: return texel(int2(floor(p)));
    case filter_sharp_bilinear: {
        // Each texel point-scaled to prescale pixels, then linear across their edges.
        const float2 offset = frac(p) - 0.5;
        const float2 region = 0.5 - 0.5 / prescale;
        const float2 f = (offset - clamp(offset, -region, region)) * prescale + 0.5;
        return source_texture.SampleLevel(source_sampler, (floor(p) + f) / source, 0.0);
    }
    case filter_area: {
        const float2 pixel = floor(input.uv * output);
        return area(pixel * source / output, (pixel + 1.0) * source / output);
    }
    case filter_bicubic: {
        const float2 c = p - 0.5;
        const int2 base = int2(floor(c)) - 1;
        const float2 t = c - floor(c);
        const float4 wx = catmull_rom(t.x), wy = catmull_rom(t.y);
        float4 sum = float4(0.0, 0.0, 0.0, 0.0);
        [unroll] for (int y = 0; y < 4; ++y) {
            const float4 row = texel(base + int2(0, y)) * wx.x + texel(base + int2(1, y)) * wx.y +
                               texel(base + int2(2, y)) * wx.z + texel(base + int2(3, y)) * wx.w;
            sum += row * wy[y];
        }
        return saturate(sum);
    }
    default: return source_texture.SampleLevel(source_sampler, input.uv, 0.0);
    }
}
