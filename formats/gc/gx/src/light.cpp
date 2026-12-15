// SPDX-License-Identifier: GPL-3.0-or-later
// GX's light attenuation as the SDK computes it (light.h): each case in GXInitLightSpot's and GXInitLightDistAttn's
// order of operations, in single precision, so the values are the SDK's bit for bit.
#include <sonar/fmt/gx/light.h>

#include <cmath>

namespace {

float host_cosine(float radians) { return std::cos(radians); }

} // namespace

void sl_gx_light_spot(float cutoff, uint32_t function, sl_gx_cosine cosine, float out[3]) {
    if (!out)
        return;
    if (cutoff <= 0.0f || cutoff > 90.0f)
        function = 0;
    const float r = (3.1415927f * cutoff) / 180.0f;
    const float cr = (cosine ? cosine : host_cosine)(r);
    float a0 = 1.0f, a1 = 0.0f, a2 = 0.0f, d = 0.0f;
    switch (function) {
    case 1: // flat
        a0 = -1000.0f * cr;
        a1 = 1000.0f;
        a2 = 0.0f;
        break;
    case 2: // cos
        a0 = -cr / (1.0f - cr);
        a1 = 1.0f / (1.0f - cr);
        a2 = 0.0f;
        break;
    case 3: // cos2
        a0 = 0.0f;
        a1 = -cr / (1.0f - cr);
        a2 = 1.0f / (1.0f - cr);
        break;
    case 4: // sharp
        d = (1.0f - cr) * (1.0f - cr);
        a0 = (cr * (cr - 2.0f)) / d;
        a1 = 2.0f / d;
        a2 = -1.0f / d;
        break;
    case 5: // ring1
        d = (1.0f - cr) * (1.0f - cr);
        a0 = (-4.0f * cr) / d;
        a1 = (4.0f * (1.0f + cr)) / d;
        a2 = -4.0f / d;
        break;
    case 6: // ring2
        d = (1.0f - cr) * (1.0f - cr);
        a0 = 1.0f - ((2.0f * cr * cr) / d);
        a1 = (4.0f * cr) / d;
        a2 = -2.0f / d;
        break;
    default: // off
        break;
    }
    out[0] = a0;
    out[1] = a1;
    out[2] = a2;
}

void sl_gx_light_distance(float ref_distance, float ref_brightness, uint32_t function, float out[3]) {
    if (!out)
        return;
    if (ref_distance < 0.0f)
        function = 0;
    if (ref_brightness <= 0.0f || ref_brightness >= 1.0f)
        function = 0;
    float k0 = 1.0f, k1 = 0.0f, k2 = 0.0f;
    switch (function) {
    case 1: // gentle
        k1 = (1.0f - ref_brightness) / (ref_brightness * ref_distance);
        break;
    case 2: // medium
        k1 = (0.5f * (1.0f - ref_brightness)) / (ref_brightness * ref_distance);
        k2 = (0.5f * (1.0f - ref_brightness)) / (ref_brightness * ref_distance * ref_distance);
        break;
    case 3: // steep
        k2 = (1.0f - ref_brightness) / (ref_brightness * ref_distance * ref_distance);
        break;
    default: // off
        break;
    }
    out[0] = k0;
    out[1] = k1;
    out[2] = k2;
}
