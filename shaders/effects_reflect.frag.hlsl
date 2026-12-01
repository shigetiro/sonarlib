// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's march for screen-space reflections (17k.3), drawn with fullscreen.vert over the surface pass's
// targets, at half the main target's size, against its depth with the test GREATER at a depth of 1, so only the texels
// a reflective surface covers run: each its surface's reflected ray through the scene the previous present kept
// (effect_chain.hpp, History), as pso-rewritten's SceneReflections.hlsli marches it. It writes no depth and discards
// nothing, so the test is made before it runs without the early-fragment-tests layout, which GLSL 330 and ESSL 300
// lack. Steps from the surface lifted off its face, fewer on a rougher one, each at a pixel's own offset into its step;
// the march stops at the first that lands behind the kept scene by less than the thickness taken there, then 4 halvings
// between it and the step before. It writes the color met times its share, then the share, faded toward the kept
// view's edges and the end of the ray's length; 0 where the surface is on the mirror's plane, where no step landed, or
// where the last halving left the kept part. The color is read at the kept scene's one level: at half the scene's size
// or less, it is already blurred more than pso-rewritten's levels blur the roughest polished floor, 0.2 squared times
// the scene's levels, under one level up to a scene 2^25 pixels wide.
// Fragment uniform buffer 0 holds the march (reflections.hpp, MarchUniforms). Textures: 0 the surfaces' eye positions,
// w 1 off the mirror's plane and 0 on it, and 1 their faces' unit normals toward the eye, w their roughness, both by
// their texels; 2 the kept color, read linearly; 3 the kept w, by its texels, 0 where nothing was drawn.
#include "fullscreen.hlsli"

cbuffer March : register(b0, space3) {
    float4 march_x; // the kept clip's x for a point in the surfaces' eye space, times (x, y, z, 1)
    float4 march_y; // and its y
    float4 march_w; // and its w
    float4 screen;  // (sx, ox, sy, oy): u = x / w sx + ox and v = y / w sy + oy
    float4 limit;   // u and v low, then high, of the kept part drawn
    float4 trace;   // the steps, the length over the eye distance, the thickness over the scene's w, 0
};

Texture2D<float4> eye_texture : register(t0, space2);
SamplerState eye_sampler : register(s0, space2);
Texture2D<float4> face_texture : register(t1, space2);
SamplerState face_sampler : register(s1, space2);
Texture2D<float4> kept_color : register(t2, space2);
SamplerState kept_color_sampler : register(s2, space2);
Texture2D<float4> kept_w : register(t3, space2);
SamplerState kept_w_sampler : register(s3, space2);

// A point at t along the ray: its place in the kept textures, whether that lies in their drawn part in front of the
// kept eye where something was drawn, and how far behind the kept scene there it is, in w.
struct Probe {
    float2 at;
    bool inside;
    float behind;
    float scene;
};

Probe probe(float3 c0, float3 dc, float t) {
    const float3 c = c0 + dc * t;
    const float w = max(c.z, 1e-6);
    Probe p;
    p.at = float2(c.x / w * screen.x + screen.y, c.y / w * screen.z + screen.w);
    p.scene = kept_w.SampleLevel(kept_w_sampler, p.at, 0.0).r;
    p.inside = c.z > 1e-6 && all(p.at >= limit.xy) && all(p.at <= limit.zw) && p.scene > 0.0;
    p.behind = c.z - p.scene;
    return p;
}

float4 main(FullscreenVertex v) : SV_Target0 {
    const int3 texel = int3(int2(v.position.xy), 0);
    const float4 eye = eye_texture.Load(texel);
    const float distance = length(eye.xyz);
    if (!(eye.w > 0.0) || !(distance > 0.0))
        return 0.0;
    const float4 faced = face_texture.Load(texel);
    const float3 face = faced.xyz;
    const float3 view_dir = eye.xyz / distance;
    const float3 ray = view_dir - 2.0 * dot(view_dir, face) * face;
    const float3 start = eye.xyz + face * (distance * 0.004);
    // Its kept clip c0 + t dc for t along it, linear in t.
    const float4 at = float4(start, 1.0);
    const float3 c0 = float3(dot(march_x, at), dot(march_y, at), dot(march_w, at));
    const float3 dc = float3(dot(march_x.xyz, ray), dot(march_y.xyz, ray), dot(march_w.xyz, ray));
    // Its length: its share of the eye distance, and where it heads toward the kept eye, short of three quarters of the
    // way there.
    const float toward = 0.75 * c0.z / max(-dc.z, 1e-6);
    const float reach = dc.z < 0.0 ? min(trace.y * distance, toward) : trace.y * distance;
    // pso-rewritten's fewer steps on a rougher surface: the steps less 0.6 times its roughness of them, at least 8.
    const uint steps = max(8u, uint(trace.x * (1.0 - 0.6 * faced.w)));
    const float step = reach / float(steps);
    // A pixel's own offset into the first step, interleaved gradient noise, so the steps' bands dither away.
    const float noise = frac(52.9829189 * frac(dot(v.position.xy, float2(0.06711056, 0.00583715))));

    float hit = 0.0, before = 0.0, last = 0.0;
    bool found = false;
    [loop] for (uint i = 0; i < steps; ++i) {
        const float t = (float(i) + noise) * step;
        const Probe p = probe(c0, dc, t);
        const float thickness = max(trace.z * p.scene, abs(dc.z * step));
        if (p.inside && p.behind > 0.0 && p.behind < thickness) {
            found = true;
            hit = t;
            before = last;
            break;
        }
        last = t;
    }
    if (!found)
        return 0.0;
    float low = before, high = hit;
    [unroll] for (uint h = 0; h < 4; ++h) {
        const float middle = 0.5 * (low + high);
        const Probe p = probe(c0, dc, middle);
        if (p.inside && p.behind > 0.0)
            high = middle;
        else
            low = middle;
    }
    const Probe landed = probe(c0, dc, high);
    if (!landed.inside)
        return 0.0;
    const float3 seen = kept_color.SampleLevel(kept_color_sampler, landed.at, 0.0).rgb;
    // Faded where the ray nears the kept view's edges, over its outer twelfth as pso-rewritten fades it, or the end of
    // its length.
    const float2 ndc = (landed.at - screen.yw) / screen.xz;
    const float edge = saturate(min(1.0 - abs(ndc.x), 1.0 - abs(ndc.y)) * 6.0);
    const float along = saturate((high / max(reach, 1e-6) - 0.7) / 0.3);
    const float share = edge * (1.0 - along * along * (3.0 - 2.0 * along));
    return float4(seen * share, share);
}
