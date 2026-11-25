// SPDX-License-Identifier: GPL-3.0-or-later
// The blend between ticks on the GPU: math.hpp's matrix products, compose, lerp and the rotation's blend at t
// (slerp_at), and the GPU sink's draw_columns and offset_depth, written as the C++ writes them, each operation in the
// same order, so they give the CPU's bits. Every float local is precise and no dot or mad is written (exact.hlsli): a
// driver would fuse them. A matrix is its rows, element (r, c) in row r's component c.
#ifndef SONAR_SHADERS_BLEND_HLSLI
#define SONAR_SHADERS_BLEND_HLSLI

#include "exact.hlsli"

struct Mat34 {
    float4 r0, r1, r2;
};
struct Mat44 {
    float4 r0, r1, r2, r3;
};

static const float smallest_normal = asfloat(0x00800000u); // FLT_MIN

Mat34 identity34() {
    Mat34 m;
    m.r0 = float4(1.0f, 0.0f, 0.0f, 0.0f);
    m.r1 = float4(0.0f, 1.0f, 0.0f, 0.0f);
    m.r2 = float4(0.0f, 0.0f, 1.0f, 0.0f);
    return m;
}

// Row a of a product with b, whose bottom row is (0, 0, 0, 1): a[0] b[0][j] + a[1] b[1][j] + a[2] b[2][j], then a[3]
// added to element 3 (math.hpp, operator*).
float4 times_affine(float4 a, Mat34 b) {
    precise const float4 sum = a.x * b.r0 + a.y * b.r1 + a.z * b.r2;
    precise const float last = sum.w + a.w;
    precise const float4 row = float4(sum.xyz, last);
    return row;
}
Mat34 mul(Mat34 a, Mat34 b) {
    Mat34 r;
    r.r0 = times_affine(a.r0, b);
    r.r1 = times_affine(a.r1, b);
    r.r2 = times_affine(a.r2, b);
    return r;
}
Mat44 mul(Mat44 a, Mat34 b) {
    Mat44 r;
    r.r0 = times_affine(a.r0, b);
    r.r1 = times_affine(a.r1, b);
    r.r2 = times_affine(a.r2, b);
    r.r3 = times_affine(a.r3, b);
    return r;
}

// M (p, 1) and M (v, 0), for a Mat34.
float3 transform_point(Mat34 m, float3 p) {
    precise const float3 moved =
        float3(m.r0.x * p.x + m.r0.y * p.y + m.r0.z * p.z + m.r0.w, m.r1.x * p.x + m.r1.y * p.y + m.r1.z * p.z + m.r1.w,
               m.r2.x * p.x + m.r2.y * p.y + m.r2.z * p.z + m.r2.w);
    return moved;
}
float3 transform_vector(Mat34 m, float3 v) {
    precise const float3 turned = float3(exact_dot(m.r0.xyz, v), exact_dot(m.r1.xyz, v), exact_dot(m.r2.xyz, v));
    return turned;
}

// a (1 - t) + b t: exactly a at 0 and b at 1 for finite values.
float4 lerp_exact(float4 a, float4 b, float t) {
    precise const float4 r = a * (1.0f - t) + b * t;
    return r;
}
float3 lerp_exact(float3 a, float3 b, float t) {
    precise const float3 r = a * (1.0f - t) + b * t;
    return r;
}
Mat34 lerp_elements(Mat34 a, Mat34 b, float t) {
    Mat34 r;
    r.r0 = lerp_exact(a.r0, b.r0, t);
    r.r1 = lerp_exact(a.r1, b.r1, t);
    r.r2 = lerp_exact(a.r2, b.r2, t);
    return r;
}

// sin(x) for x in [0, pi/2], math.hpp's blend_sin.
float blend_sin(float x) {
    precise const float x2 = x * x;
    precise float p = asfloat(0x2f309231u);
    p = p * x2 + asfloat(0xb2d7322bu);
    p = p * x2 + asfloat(0x3638ef1du);
    p = p * x2 + asfloat(0xb9500d01u);
    p = p * x2 + asfloat(0x3c088889u);
    p = p * x2 + asfloat(0xbe2aaaabu);
    precise const float s = x + (x * x2) * p;
    return s;
}

// 1 / sqrt(x) for a normal x > 0, math.hpp's blend_rsqrt.
float blend_rsqrt(float x) {
    precise float y = asfloat(0x5f3759dfu - (asuint(x) >> 1));
    precise const float half_x = 0.5f * x;
    [unroll] for (int i = 0; i < 3; ++i) y = y * (1.5f - (half_x * y) * y);
    return y;
}

// The rotation at t of a pair math.hpp's slerp_pair made: a and b_near as (x, y, z, w), the angle between them and
// its sine's reciprocal, or nlerp's path.
float4 slerp_at(float4 a, float4 b_near, float theta, float inv_sin, bool nlerp, float t) {
    if (t < smallest_normal)
        return a;
    if (t >= 1.0f)
        return b_near;
    if (nlerp) {
        precise const float4 m = a * (1.0f - t) + b_near * t;
        precise const float len_sq = exact_dot(m, m);
        if (len_sq >= smallest_normal) {
            precise const float4 n = m * blend_rsqrt(len_sq);
            return n;
        }
        return float4(0.0f, 0.0f, 0.0f, 1.0f);
    }
    precise const float wa = blend_sin((1.0f - t) * theta) * inv_sin;
    precise const float wb = blend_sin(t * theta) * inv_sin;
    precise const float4 q = a * wa + b_near * wb;
    return q;
}

// The rotation matrix of a unit quaternion, then scaled column by column and moved: math.hpp's compose.
Mat34 compose(float3 translation, float4 q, float3 scale) {
    precise const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    precise const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    precise const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    precise const float3 r0 = float3(1.0f - 2.0f * (yy + zz), 2.0f * (xy - wz), 2.0f * (xz + wy)) * scale;
    precise const float3 r1 = float3(2.0f * (xy + wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz - wx)) * scale;
    precise const float3 r2 = float3(2.0f * (xz - wy), 2.0f * (yz + wx), 1.0f - 2.0f * (xx + yy)) * scale;
    Mat34 m;
    m.r0 = float4(r0, translation.x);
    m.r1 = float4(r1, translation.y);
    m.r2 = float4(r2, translation.z);
    return m;
}

// A stretched view's columns folded into a clip matrix (gpu_sink.cpp, draw_columns): row 0 to a row0 + b row3 and,
// with rows, row 1 to s row1 + r row3.
void draw_columns(inout Mat44 clip, float4 place, bool rows) {
    precise const float4 x = place.x * clip.r0 + place.y * clip.r3;
    clip.r0 = x;
    if (rows) {
        precise const float4 y = place.z * clip.r1 + place.w * clip.r3;
        clip.r1 = y;
    }
}

// A material's depth offset folded into a clip matrix: row 2 moves by offset times row 3 (offset_depth).
void offset_depth(inout Mat44 clip, float offset) {
    precise const float4 z = clip.r2 + offset * clip.r3;
    clip.r2 = z;
}

#endif
