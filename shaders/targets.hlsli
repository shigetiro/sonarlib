// The main target's color targets past the color (rendering.md, Main target): motion vectors at target 1 in the
// variants that define MESH_MOTION (motion.hlsli), then the fragment's depth as a color in those that define
// MESH_DEPTH_COLOR, for a multisampled target, whose depth copies read it resolved since its depth cannot be.
#ifndef SONAR_SHADERS_TARGETS_HLSLI
#define SONAR_SHADERS_TARGETS_HLSLI

#include "motion.hlsli"

#if defined(MESH_MOTION) || defined(MESH_DEPTH_COLOR)
#define MESH_TARGETS
struct TargetOutput {
    float4 color : SV_Target0;
#ifdef MESH_MOTION
    float2 motion : SV_Target1;
#ifdef MESH_DEPTH_COLOR
    float depth : SV_Target2;
#endif
#else
    float depth : SV_Target1;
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

#endif
