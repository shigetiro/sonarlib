// The GPU sink's ambient occlusion (rendering.md, The effects), drawn with fullscreen.vert into the top-left of a
// half-size texture. Fragment uniform buffer 0 holds the occlusion (effects.hlsli); fragment texture 0 is the source,
// read by its texels.
//
// The estimator (mode 0), Scalable Ambient Obscurance (McGuire, Mara and Luebke, 2012) from the main depth: 12 taps
// on a spiral of 7 turns out to the radius, turned at each texel by one of 16 turns in a 4 x 4 ordered pattern that
// does not change from frame to frame, which the blur's 7 taps average out (interleaved gradient noise left a ripple
// 8 texels long that they could not). Each tap darkens by max(1 - v.v / r^2, 0)^3 * max(v.n - bias, 0) * r /
// (v.v + epsilon), v from the pixel to the tap in view space, r the radius in view space at the pixel's distance and
// n the pixel's normal, from its neighbors on each axis whose w is nearer its own. It writes the occlusion, faded out
// toward the far distance, and the pixel's w; a pixel at the far plane, (1, 0).
//
// The blur (mode 1) along blur_step, 7 Gaussian taps (sigma 2), each weighted down as its w strays from the plane
// through the texel along the axis, so edges stay sharp. A texel at the far plane is kept.
#include "effects.hlsli"

Texture2D<float4> source_texture : register(t0, space2);
SamplerState source_sampler : register(s0, space2);

static const float tau = 6.28318531;
static const int taps = 12;
static const float turns = 7.0;

float depth_at(int2 p) { return source_texture.Load(int3(p, 0)).r; }

// The difference along one axis from the pixel to the neighbor whose w is nearer its own; 0 with neither.
float3 side(int2 p, int2 axis, float3 c, float w) {
    const int2 a = clamp(p + axis, low, high);
    const int2 b = clamp(p - axis, low, high);
    const float wa = w_of(depth_at(a));
    const float wb = w_of(depth_at(b));
    const bool use_a = wa > 0.0 && any(a != p);
    const bool use_b = wb > 0.0 && any(b != p);
    if (use_a && (!use_b || abs(wa - w) <= abs(wb - w)))
        return view_position(float2(a) + 0.5, wa) - c;
    if (use_b)
        return c - view_position(float2(b) + 0.5, wb);
    return float3(0.0, 0.0, 0.0);
}

float4 estimate(float2 position) {
    const int2 p = clamp(int2(floor(origin + position * ratio)), low, high);
    const float w = w_of(depth_at(p));
    if (w <= 0.0)
        return float4(1.0, 0.0, 0.0, 0.0);
    const float2 pc = float2(p) + 0.5;
    const float3 c = view_position(pc, w);
    float3 n = cross(side(p, int2(1, 0), c, w), side(p, int2(0, 1), c, w));
    const float nn = dot(n, n);
    n = nn > 1.0e-20 ? n * rsqrt(nn) : -normalize(c);
    if (dot(n, c) > 0.0)
        n = -n;
    const float r = radius * w / abs(focal.y);
    const float r2 = r * r;
    static const uint order[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const uint2 q = uint2(position) & 3u;
    const float turn = (float(order[q.y * 4u + q.x]) + 0.5) / 16.0 * tau;
    float sum = 0.0;
    [unroll] for (int i = 0; i < taps; ++i) {
        const float alpha = (float(i) + 0.5) / float(taps);
        const float angle = alpha * turns * tau + turn;
        const int2 t = clamp(int2(floor(pc + alpha * radius * float2(cos(angle), sin(angle)))), low, high);
        const float tw = w_of(depth_at(t));
        if (tw > 0.0) {
            const float3 v = view_position(float2(t) + 0.5, tw) - c;
            const float vv = dot(v, v);
            const float f = max(1.0 - vv / r2, 0.0);
            sum += f * f * f * max(dot(v, n) - 0.02 * r, 0.0) * r / (vv + 0.01 * r2);
        }
    }
    float ao = saturate(1.0 - strength * (5.0 / float(taps)) * sum);
    if (far_w > 0.0)
        ao = lerp(ao, 1.0, smoothstep(fade * far_w, far_w, w));
    return float4(ao, min(w * w_unit, 65000.0), 0.0, 0.0);
}

float4 blur(float2 position) {
    static const float gauss[4] = {1.0, 0.8824969, 0.6065307, 0.3246525};
    const int2 p = int2(position);
    const float2 c = source_texture.Load(int3(p, 0)).rg;
    if (c.y <= 0.0)
        return float4(c, 0.0, 0.0);
    // The plane's slope along the axis, from the neighbor whose w is nearer.
    const float wa = source_texture.Load(int3(clamp(p + blur_step, low, high), 0)).g;
    const float wb = source_texture.Load(int3(clamp(p - blur_step, low, high), 0)).g;
    float slope = 0.0;
    if (wa > 0.0 && (wb <= 0.0 || abs(wa - c.y) <= abs(wb - c.y)))
        slope = wa - c.y;
    else if (wb > 0.0)
        slope = c.y - wb;
    float sum = 0.0, total = 0.0;
    [unroll] for (int k = -3; k <= 3; ++k) {
        const float2 s = source_texture.Load(int3(clamp(p + k * blur_step, low, high), 0)).rg;
        if (s.y > 0.0) {
            const float weight = gauss[abs(k)] * max(0.0, 1.0 - abs(s.y - (c.y + float(k) * slope)) * 20.0 / c.y);
            sum += s.x * weight;
            total += weight;
        }
    }
    return float4(sum / total, c.y, 0.0, 0.0);
}

float4 main(FullscreenVertex v) : SV_Target0 {
    return mode == 0u ? estimate(v.position.xy) : blur(v.position.xy);
}
