// SPDX-License-Identifier: GPL-3.0-or-later
// The vertex shader of a particle set's draw: each instance is a particle, an sl_particle record from vertex buffer 0
// at attributes 0 to 3, and the same particle's previous record from vertex buffer 1 at attributes 4 to 7. Its six
// vertices are a quad facing the view, from SV_VertexID. Vertex uniform buffer 0 holds the rows of the draw's record
// and its fragment block in vertex storage buffer 0, the present's records (mesh.hlsli): the record's first row as an
// instance's, its transform as an instance's, then the view's x and y axes in clip space; the present's blend in row 0
// blends each particle toward its current record. The file that includes this defines MESH_COMBINER for a combiner draw
// and MESH_MOTION for motion vectors (motion.hlsli). Every float operation is exact, as mesh.hlsli's are.
#ifndef SONAR_SHADERS_PARTICLES_HLSLI
#define SONAR_SHADERS_PARTICLES_HLSLI

#include "exact.hlsli"
#include "motion.hlsli"

// x: the draw's record's row; y: its fragment block's row.
cbuffer Draw : register(b0, space1) {
    uint4 draw_rows;
};

ByteAddressBuffer records : register(t0, space0);

float4 record_float4(uint row) { return asfloat(records.Load4(row * 16u)); }
// The matrix of the record's four rows from row times v: an exact dot a component.
float4 record_times(uint row, float4 v) {
    precise const float4 product = float4(exact_dot(record_float4(row), v), exact_dot(record_float4(row + 1u), v),
                                          exact_dot(record_float4(row + 2u), v), exact_dot(record_float4(row + 3u), v));
    return product;
}

// After the record's first row and its clip from model, with MESH_MOTION the last present's: axes 0 and 1 are clip
// space's change for a unit of the view's x and y, and axes 2 and 3 the last present's.
#ifdef MESH_MOTION
#define PARTICLE_AXES_ROW 9u
#else
#define PARTICLE_AXES_ROW 5u
#endif

struct Input {
    [[vk::location(0)]] float3 position : TEXCOORD0;
    [[vk::location(1)]] float rotation : TEXCOORD1;
    [[vk::location(2)]] float2 size : TEXCOORD2;
    [[vk::location(3)]] float4 color : TEXCOORD3;
    [[vk::location(4)]] float3 previous_position : TEXCOORD4;
    [[vk::location(5)]] float previous_rotation : TEXCOORD5;
    [[vk::location(6)]] float2 previous_size : TEXCOORD6;
    [[vk::location(7)]] float4 previous_color : TEXCOORD7;
};

// As mesh.hlsli's, always with texture coordinates.
struct Output {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
#ifdef MESH_COMBINER
    [[vk::location(1)]] float3 uv : TEXCOORD1;
    [[vk::location(2)]] float4 color1 : TEXCOORD2;
    [[vk::location(3)]] float3 uv1 : TEXCOORD3;
    [[vk::location(4)]] float3 uv2 : TEXCOORD4;
    [[vk::location(5)]] float3 uv3 : TEXCOORD5;
    [[vk::location(6)]] float3 uv4 : TEXCOORD6;
    [[vk::location(7)]] float3 uv5 : TEXCOORD7;
    [[vk::location(8)]] float3 uv6 : TEXCOORD8;
    [[vk::location(9)]] float3 uv7 : TEXCOORD9;
#else
    [[vk::location(1)]] float2 uv : TEXCOORD1;
#endif
    MOTION_VARYINGS
    [[vk::location(12)]] nointerpolation uint fragment : TEXCOORD12; // the draw's fragment block's row
};

// Between the previous value and the current one at alpha a, either exactly where a is 0 or 1.
float4 blend(float4 previous, float4 current, float a) {
    precise const float4 blended =
        a < 0.5 ? previous + a * (current - previous) : current + (1.0 - a) * (previous - current);
    return blended;
}

// Between two angles the shorter way round.
float blend_angle(float previous, float current, float a) {
    precise const float turn = 6.28318530717958647692;
    precise const float d = current - previous;
    precise const float shortest = d - turn * round(d / turn);
    precise const float blended = a < 0.5 ? previous + a * shortest : current - (1.0 - a) * shortest;
    return blended;
}

// The corner's place in clip space: the particle's center by the clip from model in the record's four rows from
// clip_row, then the corner in the view's x and y.
float4 corner_clip(uint clip_row, float4 x_axis, float4 y_axis, float3 position, float rotation, float2 size,
                   float2 corner) {
    precise const float2 scaled = corner * size;
    precise const float c = cos(rotation);
    precise const float s = sin(rotation);
    precise const float2 turned = float2(scaled.x * c - scaled.y * s, scaled.x * s + scaled.y * c);
    precise const float4 placed =
        record_times(clip_row, float4(position, 1.0)) + turned.x * x_axis + turned.y * y_axis;
    return placed;
}

Output main(Input input, uint vertex : SV_VertexID) {
    // Two counterclockwise triangles: corners 0, 1, 2, then 2, 1, 3.
    const uint corners[6] = {0, 1, 2, 2, 1, 3};
    const uint index = corners[vertex];
    const float2 corner = float2((index & 1) ? 0.5 : -0.5, (index & 2) ? 0.5 : -0.5);

    const uint record = draw_rows.x;
    const float4 blend_alpha = record_float4(0u);
    const uint axes = record + PARTICLE_AXES_ROW;
    const float a = blend_alpha.x;
    const float3 position = blend(float4(input.previous_position, 0.0), float4(input.position, 0.0), a).xyz;
    const float rotation = blend_angle(input.previous_rotation, input.rotation, a);
    const float2 size = blend(float4(input.previous_size, 0.0, 0.0), float4(input.size, 0.0, 0.0), a).xy;

    Output output;
    precise const float4 clip =
        corner_clip(record + 1u, record_float4(axes), record_float4(axes + 1u), position, rotation, size, corner);
    output.position = clip;
    output.fragment = draw_rows.y;
    output.color = blend(input.previous_color, input.color, a);
    precise const float2 uv = float2(corner.x + 0.5, 0.5 - corner.y);
#ifdef MESH_COMBINER
    // As s, t and q. The color and coordinates a particle set lacks read 0.
    output.uv = float3(uv, 1.0);
    output.color1 = float4(0.0, 0.0, 0.0, 0.0);
    output.uv1 = float3(0.0, 0.0, 1.0);
    output.uv2 = float3(0.0, 0.0, 1.0);
    output.uv3 = float3(0.0, 0.0, 1.0);
    output.uv4 = float3(0.0, 0.0, 1.0);
    output.uv5 = float3(0.0, 0.0, 1.0);
    output.uv6 = float3(0.0, 0.0, 1.0);
    output.uv7 = float3(0.0, 0.0, 1.0);
#else
    output.uv = uv;
#endif
#ifdef MESH_MOTION
    const float shown_alpha = blend_alpha.y;
    const float3 shown_position =
        blend(float4(input.previous_position, 0.0), float4(input.position, 0.0), shown_alpha).xyz;
    const float shown_rotation = blend_angle(input.previous_rotation, input.rotation, shown_alpha);
    const float2 shown_size =
        blend(float4(input.previous_size, 0.0, 0.0), float4(input.size, 0.0, 0.0), shown_alpha).xy;
    const float4 pixels = float4(record_float4(records.Load(record * 16u + 12u)).xy, 1.0, 1.0); // the view's row
    precise const float4 current = clip * pixels;
    output.motion_current = current;
    precise const float4 previous = corner_clip(record + 5u, record_float4(axes + 2u), record_float4(axes + 3u),
                                                shown_position, shown_rotation, shown_size, corner) *
                                    pixels;
    output.motion_previous = previous;
#endif
    return output;
}

#endif
