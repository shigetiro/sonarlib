// SPDX-License-Identifier: GPL-3.0-or-later
// Dot products written as their multiplies and adds, left to right, each exact. A driver may fuse inside OpDot even
// when it is marked NoContraction, as NVIDIA's does, so no exact path writes dot: a matrix times a vector is one of
// these for each component. The lowering writes the same operations in the same order.
#ifndef SONAR_SHADERS_EXACT_HLSLI
#define SONAR_SHADERS_EXACT_HLSLI

float exact_dot(float3 a, float3 b) {
    precise const float sum = a.x * b.x + a.y * b.y + a.z * b.z;
    return sum;
}
float exact_dot(float4 a, float4 b) {
    precise const float sum = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    return sum;
}

#endif
