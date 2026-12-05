// SPDX-License-Identifier: GPL-3.0-or-later
// The kept surroundings' faces (reflections.hpp, surround_side; 17k.5): the six faces of a cube around their center,
// side by side in one texture three faces wide and two high, face f at column f % 3 and row f / 3, in the order +X,
// -X, +Y, -Y, +Z, -Z. A face's texel at (s, t), each from -1 at its left or top edge to 1 at its other, looks along
// its axis by s and t across it. Each texel holds the color met in its direction and that point's distance from the
// center, 0 where none was seen.
#ifndef SONAR_SHADERS_SURROUND_HLSLI
#define SONAR_SHADERS_SURROUND_HLSLI

// The direction, not of unit length, of face's texel at (s, t).
float3 surround_direction(uint face, float2 st) {
    switch (face) {
    case 0u: return float3(1.0, -st.y, -st.x);
    case 1u: return float3(-1.0, -st.y, st.x);
    case 2u: return float3(st.x, 1.0, st.y);
    case 3u: return float3(st.x, -1.0, -st.y);
    case 4u: return float3(st.x, -st.y, 1.0);
    default: return float3(-st.x, -st.y, -1.0);
    }
}

// A direction's place in the texture, by its largest part's face, held half a texel inside that face so that a
// linear read never takes a texel of the face beside it. side is a face's texels.
float2 surround_place(float3 d, float side) {
    const float3 a = abs(d);
    uint face;
    float2 st;
    if (a.x >= a.y && a.x >= a.z) {
        face = d.x >= 0.0 ? 0u : 1u;
        st = float2(d.x >= 0.0 ? -d.z : d.z, -d.y) / max(a.x, 1e-20);
    } else if (a.y >= a.z) {
        face = d.y >= 0.0 ? 2u : 3u;
        st = float2(d.x, d.y >= 0.0 ? d.z : -d.z) / max(a.y, 1e-20);
    } else {
        face = d.z >= 0.0 ? 4u : 5u;
        st = float2(d.z >= 0.0 ? d.x : -d.x, -d.y) / max(a.z, 1e-20);
    }
    const float edge = 0.5 / side;
    const float2 local = clamp(st * 0.5 + 0.5, edge, 1.0 - edge);
    return float2((float(face % 3u) + local.x) / 3.0, (float(face / 3u) + local.y) * 0.5);
}

#endif
