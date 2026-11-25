// SPDX-License-Identifier: GPL-3.0-or-later
// The main target's color targets past the color: motion vectors at target 1 in the variants that define MESH_MOTION
// (motion.hlsli), then the fragment's depth as a color in those that define MESH_DEPTH_COLOR, for a multisampled
// target, whose depth copies read it resolved since its depth cannot be, then the cover, where see-through layers mark
// what they hide for the ambient occlusion to keep its darkening from them, in those that define MESH_COVER, which only
// clears write among the built-in shaders. Mesh variants for a multisampled target define MESH_COVERAGE too, and write
// the samples their alpha cutoff covers (cutoff.hlsli) in place of discarding below it.
#ifndef SONAR_SHADERS_TARGETS_HLSLI
#define SONAR_SHADERS_TARGETS_HLSLI

#include "cutoff.hlsli"
#include "motion.hlsli"

#ifdef MESH_COVER
#if defined(MESH_MOTION) && defined(MESH_DEPTH_COLOR)
#define COVER_TARGET SV_Target3
#elif defined(MESH_MOTION) || defined(MESH_DEPTH_COLOR)
#define COVER_TARGET SV_Target2
#else
#define COVER_TARGET SV_Target1
#endif
#endif

#if defined(MESH_MOTION) || defined(MESH_DEPTH_COLOR) || defined(MESH_COVER)
#define MESH_TARGETS
struct TargetOutput {
    float4 color : SV_Target0;
#ifdef MESH_MOTION
    float2 motion : SV_Target1;
#ifdef MESH_DEPTH_COLOR
    float depth : SV_Target2;
#endif
#elif defined(MESH_DEPTH_COLOR)
    float depth : SV_Target1;
#endif
#ifdef MESH_COVER
    float2 cover : COVER_TARGET;
#endif
#ifdef MESH_COVERAGE
    uint coverage : SV_Coverage;
#endif
};
#endif

// Sets an output's motion from the varyings, and its depth color to z, where the variant has them.
#ifdef MESH_MOTION
#define WRITE_MOTION(o, input) o.motion = motion(input.motion_current, input.motion_previous)
#else
#define WRITE_MOTION(o, input)
#endif
#ifdef MESH_DEPTH_COLOR
#define WRITE_DEPTH_COLOR(o, z) o.depth = z
#else
#define WRITE_DEPTH_COLOR(o, z)
#endif
// Sets an output's coverage from its alpha, discarding it where it covers no sample, where the variant has it.
#ifdef MESH_COVERAGE
#define WRITE_COVERAGE(o, cutoff, samples, position)                                                                   \
    o.coverage = cutoff_coverage(o.color.a, cutoff, samples, position);                                                \
    if (o.coverage == 0u)                                                                                              \
        discard
#else
#define WRITE_COVERAGE(o, cutoff, samples, position)
#endif

#endif
