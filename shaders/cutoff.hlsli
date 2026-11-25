// SPDX-License-Identifier: GPL-3.0-or-later
// A material's alpha cutoff. On a target of one sample a fragment is kept at or above the cutoff and discarded below
// it. On a multisampled one its samples are covered in proportion to how far its alpha is past the cutoff, over the
// alpha's change across one pixel, so a cut edge is smoothed like a triangle's while the alpha written stays the
// fragment's. The covered samples turn with the pixel, so layers cut alike do not cover the same ones.
#ifndef SONAR_SHADERS_CUTOFF_HLSLI
#define SONAR_SHADERS_CUTOFF_HLSLI

// The sample mask of a fragment of alpha a at position, on a target of samples samples; 0: discarded.
uint cutoff_coverage(float a, float cutoff, uint samples, float2 position) {
    // Derivatives before any branch: every pixel of a quad takes them.
    const float width = fwidth(a);
    if (cutoff <= 0.0)
        return 0xFFFFFFFFu;
    if (samples <= 1u || width <= 0.0)
        return a >= cutoff ? 0xFFFFFFFFu : 0u;
    const uint count = uint(saturate((a - cutoff) / width + 0.5) * float(samples) + 0.5);
    const uint mask = (1u << count) - 1u;
    const uint turn = (uint(position.x) + 2u * uint(position.y)) & (samples - 1u);
    return ((mask << turn) | (mask >> (samples - turn))) & ((1u << samples) - 1u);
}

#endif
