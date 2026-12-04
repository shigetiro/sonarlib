// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX's light attenuation as the SDK computes it: the angle coefficients GXInitLightSpot and the distance coefficients
   GXInitLightDistAttn give a light from a cutoff or a reference distance and brightness and a function, for a seam
   that keeps a game's lights with no GX state. The values are the SDK's bit for bit, in its order of operations; a
   light's channel reads them as the hardware does (rendering.md, Lighting). The functions are pure and thread-safe,
   and never allocate. */
#ifndef SONAR_FMT_GX_LIGHT_H
#define SONAR_FMT_GX_LIGHT_H

#include <sonar/config.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** A cosine of an angle in radians: the game's own math library's, so the coefficients are the console's. */
typedef float (*sl_gx_cosine)(float radians);

/** Writes to out the angle coefficients a0, a1 and a2 GXInitLightSpot gives a light of the spot `function`
    (GXSpotFn's value: 0 off, 1 flat, 2 cos, 3 cos2, 4 sharp, 5 ring1, 6 ring2) and the `cutoff` angle in degrees.
    A cutoff of 0 or less or over 90, or any other function, turns the spot off: 1, 0, 0. The cutoff's cosine is
    `cosine`'s, or the host's cosf for NULL. Nothing is written for a NULL out. */
SL_API void sl_gx_light_spot(float cutoff, uint32_t function, sl_gx_cosine cosine, float out[3]);

/** Writes to out the distance coefficients k0, k1 and k2 GXInitLightDistAttn gives a light of the distance `function`
    (GXDistAttnFn's value: 0 off, 1 gentle, 2 medium, 3 steep) that is `ref_brightness` bright at `ref_distance`. A
    distance below 0, a brightness of 0 or less or 1 or more, or any other function turns the attenuation off: 1, 0,
    0. Nothing is written for a NULL out. */
SL_API void sl_gx_light_distance(float ref_distance, float ref_brightness, uint32_t function, float out[3]);

SL_EXTERN_C_END

#endif
