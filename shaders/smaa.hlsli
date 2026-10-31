// SMAA's configuration for the GPU sink's post chain (rendering.md, Post-processing and upscaling): the high preset,
// or the ultra one where a pass defines SMAA_ULTRA first, luma edges, and SMAA's sampling functions in HLSL 5 terms. SMAA itself is third_party/smaa/SMAA.hlsl, unmodified:
// Jorge Jimenez et al.'s Enhanced Subpixel Morphological Antialiasing, commit 71c806a of github.com/iryoku/smaa,
// under the MIT license in third_party/smaa/LICENSE.txt.
//
// Each pass declares its textures, named as SMAA's functions name their arguments (colorTex, edgesTex, areaTex,
// searchTex, blendTex), in fragment texture slots from 0, before including this. SMAA samples every texture linear
// and clamped, so one sampler declared here serves them all; in SPIR-V each texture becomes a combined sampler that
// takes the one bound with it, and the chain binds the same to each. SMAA's vertex-shader offsets are computed per
// pixel instead, from fullscreen.vert's uv.
#ifndef SONAR_SHADERS_SMAA_HLSLI
#define SONAR_SHADERS_SMAA_HLSLI

#include "fullscreen.hlsli"

cbuffer Smaa : register(b0, space3) {
    float4 metrics; // SMAA_RT_METRICS: 1 / width, 1 / height, width, height of the image antialiased
};

SamplerState smaa_sampler : register(s0, space2);

#define SMAA_RT_METRICS metrics
#ifdef SMAA_ULTRA
#define SMAA_PRESET_ULTRA 1
#else
#define SMAA_PRESET_HIGH 1
#endif
#define SMAA_CUSTOM_SL 1
#define SMAATexture2D(tex) Texture2D tex
#define SMAATexturePass2D(tex) tex
#define SMAASampleLevelZero(tex, coord) tex.SampleLevel(smaa_sampler, coord, 0)
#define SMAASampleLevelZeroPoint(tex, coord) tex.SampleLevel(smaa_sampler, coord, 0)
#define SMAASampleLevelZeroOffset(tex, coord, offset) tex.SampleLevel(smaa_sampler, coord, 0, offset)
#define SMAASample(tex, coord) tex.Sample(smaa_sampler, coord)
#define SMAASamplePoint(tex, coord) tex.Sample(smaa_sampler, coord)
#define SMAASampleOffset(tex, coord, offset) tex.Sample(smaa_sampler, coord, offset)
#define SMAA_FLATTEN [flatten]
#define SMAA_BRANCH [branch]

#endif
