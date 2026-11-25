// SPDX-License-Identifier: GPL-3.0-or-later
// The blend scenes: SL_BLEND_CUSTOM's factors and ops and the write masks. Each case is a 16-pixel square in a grid
// of 20-pixel cells, eight to a row from the top left: the target's 100, 150, 200, 128, drawn opaque, then the
// fragment's 200, 100, 50, 64 over it. The comment on each gives the red, green, blue and alpha it must come to,
// worked out with the factors as fractions of 255 and rounded.
#include "scene.hpp"

#include <cstdint>

using namespace sonar::scenes;

namespace {

float clip_x(float px) { return px / (static_cast<float>(width) * 0.5f) - 1.0f; }
float clip_y(float py) { return 1.0f - py / (static_cast<float>(height) * 0.5f); }

sl_vec4 bytes(int r, int g, int b, int a) {
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f,
            static_cast<float>(a) / 255.0f};
}

// Cell i's 16-pixel square at depth z, in one color.
sl_mesh cell(int index, float z, sl_vec4 color) {
    const float x = static_cast<float>(index % 8 * 20 + 2), y = static_cast<float>(index / 8 * 20 + 2);
    return rect(clip_x(x), clip_y(y + 16), clip_x(x + 16), clip_y(y), z, color);
}

struct Case {
    sl_blend_equation equation;
    uint32_t flags = 0;
    sl_blend blend = SL_BLEND_CUSTOM;
};

sl_material custom(const Case& c) {
    sl_material_desc desc{};
    desc.blend = c.blend;
    desc.cull = SL_CULL_NONE;
    desc.flags = c.flags;
    desc.blend_equation = c.equation;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

} // namespace

SCENE(blend_equations, 0) {
    constexpr uint8_t zero = SL_BLEND_FACTOR_ZERO, one = SL_BLEND_FACTOR_ONE, add = SL_BLEND_OP_ADD,
                      subtract = SL_BLEND_OP_SUBTRACT;
    const Case cases[] = {
        // 0: ONE and ZERO, the fragment: 200, 100, 50, 64.
        {{one, zero, add, one, zero, add}},
        // 1: ZERO and ONE, the target: 100, 150, 200, 128.
        {{zero, one, add, zero, one, add}},
        // 2: SRC_ALPHA and INV_SRC_ALPHA, alpha ONE and ZERO: 125, 137, 162, 64.
        {{SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, add, one, zero, add}},
        // 3: DST_COLOR and ZERO, alpha ZERO and ONE: 78, 59, 39, 128.
        {{SL_BLEND_FACTOR_DST_COLOR, zero, add, zero, one, add}},
        // 4: ONE and ONE, clamped: 255, 250, 250, 192.
        {{one, one, add, one, one, add}},
        // 5: ONE and ONE subtracted, the target less the fragment, clamped: 0, 50, 150, 64.
        {{one, one, subtract, one, one, subtract}},
        // 6: DST_ALPHA and INV_DST_ALPHA, alpha ONE and ZERO: 150, 125, 125, 64.
        {{SL_BLEND_FACTOR_DST_ALPHA, SL_BLEND_FACTOR_INV_DST_ALPHA, add, one, zero, add}},
        // 7: INV_DST_COLOR and INV_SRC_COLOR, alpha INV_DST_ALPHA and INV_SRC_ALPHA: 143, 132, 172, 128.
        {{SL_BLEND_FACTOR_INV_DST_COLOR, SL_BLEND_FACTOR_INV_SRC_COLOR, add, SL_BLEND_FACTOR_INV_DST_ALPHA,
          SL_BLEND_FACTOR_INV_SRC_ALPHA, add}},
        // 8: SRC_COLOR and ZERO, alpha SRC_ALPHA and ZERO: 157, 39, 10, 16.
        {{SL_BLEND_FACTOR_SRC_COLOR, zero, add, SL_BLEND_FACTOR_SRC_ALPHA, zero, add}},
        // 9: opaque without color writes: the target's color and the fragment's alpha, 100, 150, 200, 64.
        {{}, SL_MATERIAL_NO_COLOR_WRITE, SL_BLEND_OPAQUE},
        // 10: opaque without alpha writes: 200, 100, 50, 128.
        {{}, SL_MATERIAL_NO_ALPHA_WRITE, SL_BLEND_OPAQUE},
        // 11: neither, which still writes depth: an opaque square behind it afterwards leaves the target, 100, 150,
        // 200, 128.
        {{}, SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE, SL_BLEND_OPAQUE},
    };
    constexpr int count = sizeof cases / sizeof cases[0];
    const sl_material opaque = material(SL_BLEND_OPAQUE, SL_CULL_NONE);
    sl_material materials[count];
    sl_mesh targets[count], fragments[count];
    for (int i = 0; i < count; ++i) {
        materials[i] = custom(cases[i]);
        targets[i] = cell(i, 0.75f, bytes(100, 150, 200, 128));
        fragments[i] = cell(i, 0.25f, bytes(200, 100, 50, 64));
    }
    const sl_mesh behind = cell(11, 0.5f, bytes(255, 0, 255, 255));
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view(bytes(51, 77, 102, 255));
        const sl_view v = sl_frame_view(f, &desc);
        for (int i = 0; i < count; ++i)
            draw(f, v, {targets[i], opaque});
        for (int i = 0; i < count; ++i)
            draw(f, v, {fragments[i], materials[i]});
        draw(f, v, {behind, opaque});
    });
}
