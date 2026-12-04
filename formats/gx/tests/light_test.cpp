// SPDX-License-Identifier: GPL-3.0-or-later
// GX's light attenuation (light.h): bit for bit the SDK's GXInitLightSpot and GXInitLightDistAttn, transcribed below
// from the SDK's GXLight.c as the oracle, over every function, the cutoffs and distances at and past each edge, and
// values the formulas give by hand. A port with the SDK's own source compiles it as the oracle too (pre:burst's
// preburst_gx_spec).
#include <sonar/fmt/gx/light.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" int sl_test_gx_light_c(void);

namespace {

// GXInitLightSpot's arithmetic, as GXLight.c writes it (GXSpotFn: 0 off, 1 flat, 2 cos, 3 cos2, 4 sharp, 5 ring1,
// 6 ring2).
void sdk_spot(float cutoff, int spot_func, float a[3]) {
    float a0, a1, a2, r, d, cr;
    if (cutoff <= 0.0f || cutoff > 90.0f)
        spot_func = 0;
    r = (3.1415927f * cutoff) / 180.0f;
    cr = std::cos(r); // cosf
    switch (spot_func) {
    case 1:
        a0 = -1000.0f * cr;
        a1 = 1000.0f;
        a2 = 0.0f;
        break;
    case 2:
        a0 = -cr / (1.0f - cr);
        a1 = 1.0f / (1.0f - cr);
        a2 = 0.0f;
        break;
    case 3:
        a0 = 0.0f;
        a1 = -cr / (1.0f - cr);
        a2 = 1.0f / (1.0f - cr);
        break;
    case 4:
        d = (1.0f - cr) * (1.0f - cr);
        a0 = (cr * (cr - 2.0f)) / d;
        a1 = 2.0f / d;
        a2 = -1.0f / d;
        break;
    case 5:
        d = (1.0f - cr) * (1.0f - cr);
        a0 = (-4.0f * cr) / d;
        a1 = (4.0f * (1.0f + cr)) / d;
        a2 = -4.0f / d;
        break;
    case 6:
        d = (1.0f - cr) * (1.0f - cr);
        a0 = 1.0f - ((2.0f * cr * cr) / d);
        a1 = (4.0f * cr) / d;
        a2 = -2.0f / d;
        break;
    default:
        a0 = 1.0f;
        a1 = 0.0f;
        a2 = 0.0f;
        break;
    }
    a[0] = a0, a[1] = a1, a[2] = a2;
}

// GXInitLightDistAttn's arithmetic, as GXLight.c writes it (GXDistAttnFn: 0 off, 1 gentle, 2 medium, 3 steep).
void sdk_distance(float ref_dist, float ref_br, int dist_func, float k[3]) {
    float k0, k1, k2;
    if (ref_dist < 0.0f)
        dist_func = 0;
    if (ref_br <= 0.0f || ref_br >= 1.0f)
        dist_func = 0;
    switch (dist_func) {
    case 1:
        k0 = 1.0f;
        k1 = (1.0f - ref_br) / (ref_br * ref_dist);
        k2 = 0.0f;
        break;
    case 2:
        k0 = 1.0f;
        k1 = (0.5f * (1.0f - ref_br)) / (ref_br * ref_dist);
        k2 = (0.5f * (1.0f - ref_br)) / (ref_br * ref_dist * ref_dist);
        break;
    case 3:
        k0 = 1.0f;
        k1 = 0.0f;
        k2 = (1.0f - ref_br) / (ref_br * ref_dist * ref_dist);
        break;
    default:
        k0 = 1.0f;
        k1 = 0.0f;
        k2 = 0.0f;
        break;
    }
    k[0] = k0, k[1] = k1, k[2] = k2;
}

bool same_bits(const float a[3], const float b[3]) { return std::memcmp(a, b, 3 * sizeof(float)) == 0; }

// A cosine that is not the host's, to show the one given is the one used.
float half_cosine(float radians) { return 0.5f * std::cos(radians); }

const float cutoffs[] = {-90.0f, -1.0f,   -0.0f, 0.0f,      1e-30f, 0.001f, 1.0f,   15.0f,    30.0f,     45.0f,
                         60.0f,  89.999f, 90.0f, 90.00001f, 91.0f,  180.0f, 360.0f, INFINITY, -INFINITY, NAN};
const float distances[] = {-1e6f, -1.0f, -0.0f, 0.0f, 1e-30f, 0.5f, 1.0f, 100.0f, 1e8f, INFINITY, NAN};
const float brightnesses[] = {-1.0f, 0.0f, 1e-30f, 0.1f, 0.5f, 0.9f, 0.99999994f, 1.0f, 2.0f, NAN};

} // namespace

TEST_CASE("gx light: the spot's coefficients are GXInitLightSpot's for every function and cutoff") {
    for (const float cutoff : cutoffs)
        for (uint32_t function = 0; function <= 8; ++function) {
            float got[3], want[3];
            sl_gx_light_spot(cutoff, function, nullptr, got);
            sdk_spot(cutoff, static_cast<int>(function), want);
            if (!same_bits(got, want))
                std::printf("differs at cutoff %g function %u\n", static_cast<double>(cutoff), function);
            CHECK(same_bits(got, want));
        }
}

TEST_CASE("gx light: a cutoff of 0 or less or over 90 turns the spot off, as a function past ring2 does") {
    const float off[] = {0.0f, -5.0f, 90.5f, 180.0f};
    for (const float cutoff : off) {
        float a[3];
        sl_gx_light_spot(cutoff, 1, nullptr, a);
        CHECK_EQ(a[0], 1.0f);
        CHECK_EQ(a[1], 0.0f);
        CHECK_EQ(a[2], 0.0f);
    }
    float a[3];
    sl_gx_light_spot(45.0f, 7, nullptr, a);
    CHECK_EQ(a[0], 1.0f);
    // 90 itself is a spot: the flat one's cutoff at cos 90 degrees, near 0.
    sl_gx_light_spot(90.0f, 1, nullptr, a);
    CHECK_EQ(a[1], 1000.0f);
    CHECK(std::fabs(a[0]) < 1e-3f);
}

TEST_CASE("gx light: the cosine given is the one the coefficients take") {
    float got[3], host[3];
    sl_gx_light_spot(60.0f, 1, half_cosine, got);
    sl_gx_light_spot(60.0f, 1, nullptr, host);
    CHECK_EQ(got[0], -1000.0f * half_cosine((3.1415927f * 60.0f) / 180.0f));
    CHECK_EQ(host[0], -1000.0f * std::cos((3.1415927f * 60.0f) / 180.0f));
}

TEST_CASE("gx light: the distance's coefficients are GXInitLightDistAttn's for every function and value") {
    for (const float distance : distances)
        for (const float brightness : brightnesses)
            for (uint32_t function = 0; function <= 5; ++function) {
                float got[3], want[3];
                sl_gx_light_distance(distance, brightness, function, got);
                sdk_distance(distance, brightness, static_cast<int>(function), want);
                if (!same_bits(got, want))
                    std::printf("differs at distance %g brightness %g function %u\n", static_cast<double>(distance),
                                static_cast<double>(brightness), function);
                CHECK(same_bits(got, want));
            }
}

TEST_CASE("gx light: by hand, gentle halves at its distance, and a negative distance or a brightness out of range is "
          "off") {
    float k[3];
    sl_gx_light_distance(100.0f, 0.5f, 1, k); // 1 / (1 + k1 * 100) == 0.5
    CHECK_EQ(k[0], 1.0f);
    CHECK_EQ(k[1], 0.01f);
    CHECK_EQ(k[2], 0.0f);
    sl_gx_light_distance(10.0f, 0.5f, 3, k); // 1 / (1 + k2 * 100) == 0.5
    CHECK_EQ(k[2], 0.01f);
    sl_gx_light_distance(-1.0f, 0.5f, 1, k);
    CHECK_EQ(k[1], 0.0f);
    sl_gx_light_distance(10.0f, 1.0f, 2, k);
    CHECK_EQ(k[1], 0.0f);
    CHECK_EQ(k[2], 0.0f);
    // A distance of 0 is not off: the SDK divides by it.
    sl_gx_light_distance(0.0f, 0.5f, 1, k);
    CHECK(std::isinf(k[1]));
}

TEST_CASE("gx light: a NULL out writes nothing, and the header is C") {
    sl_gx_light_spot(45.0f, 1, nullptr, nullptr);
    sl_gx_light_distance(1.0f, 0.5f, 1, nullptr);
    CHECK_EQ(sl_test_gx_light_c(), 0);
}
