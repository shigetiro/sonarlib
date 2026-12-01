// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's effects (render.h, sl_render_set_bloom and sl_render_set_ambient_occlusion): where a present's are
// drawn among its views, and how the scene view's depth turns into its w. The GPU sink's EffectChain (effect_chain.hpp)
// draws them.
#pragma once

#include <sonar/render.h>

#include <cmath>
#include <cstdint>

namespace sonar::render {

// Where a present's effects are drawn among its views: before view `before`, or after the last when it is the
// views' count; from the scene view, or not at all with none (sl_render_stats::effects_unplaced).
struct EffectPoint {
    static constexpr uint32_t no_scene = UINT32_MAX;
    uint32_t before = 0;
    uint32_t scene = no_scene;
};

// The effect point of a present's count views, drawn(v) true for each view the sink draws into the main target:
// before the first of them marked SL_VIEW_2D that comes after one not marked, else after the last. The scene view
// is the last of them before the point that is not marked SL_VIEW_2D and is in perspective, its projection's w
// depending on the depth. A view of the game's own shadow map (SL_VIEW_SHADOW_MAP) is neither.
template <class Drawn>
EffectPoint effect_point(const sl_view_desc* views, uint32_t count, Drawn&& drawn) {
    EffectPoint at{count, EffectPoint::no_scene};
    bool scene = false; // a drawn view not marked SL_VIEW_2D came before
    for (uint32_t v = 0; v < count; ++v) {
        if (!drawn(v) || (views[v].flags & SL_VIEW_SHADOW_MAP))
            continue;
        if ((views[v].flags & SL_VIEW_2D) == 0) {
            scene = true;
            if (views[v].camera.projection.m[3][2] != 0.0f)
                at.scene = v;
        } else if (scene) {
            at.before = v;
            break;
        }
    }
    return at;
}

// How a depth a projection drew into a viewport's depth range turns into its w, the distance along the view:
// w = numerator / (ndc · p32 − p22), ndc = (depth − min_depth) · scale. The projection's clip z is
// p22 z + p23 and its w p32 z + p33, z 0 to 1 at the near and far planes.
struct DepthToW {
    float numerator = 0.0f; // p32 p23 − p22 p33
    float p32 = 0.0f, p22 = 0.0f;
    float min_depth = 0.0f, scale = 0.0f; // 1 / the range
    float far = 0.0f;                     // w at ndc 1; 0 where w has no end there
    bool valid = false;                   // in perspective, with a depth range, and w not 0 everywhere
};
inline DepthToW depth_to_w(const sl_mat44& p, float min_depth, float max_depth) {
    DepthToW to;
    const double p22 = p.m[2][2], p23 = p.m[2][3], p32 = p.m[3][2], p33 = p.m[3][3];
    const double numerator = p32 * p23 - p22 * p33;
    const double range = double{max_depth} - double{min_depth};
    if (p32 == 0.0 || numerator == 0.0 || range == 0.0 || !std::isfinite(numerator))
        return to;
    to.numerator = static_cast<float>(numerator);
    to.p32 = static_cast<float>(p32);
    to.p22 = static_cast<float>(p22);
    to.min_depth = min_depth;
    to.scale = static_cast<float>(1.0 / range);
    const double far = p32 - p22 != 0.0 ? numerator / (p32 - p22) : 0.0;
    to.far = far > 0.0 && std::isfinite(far) ? static_cast<float>(far) : 0.0f;
    to.valid = true;
    return to;
}

// The w of a depth, as effects.hlsli's w_of() gives it; 0 at ndc 1 or past it, the far clear, and where it is not
// valid.
inline float depth_w(const DepthToW& to, float depth) {
    if (!to.valid)
        return 0.0f;
    const double ndc = (double{depth} - to.min_depth) * to.scale;
    if (!(ndc < 1.0))
        return 0.0f;
    const double w = to.numerator / (ndc * to.p32 - to.p22);
    return w > 0.0 && std::isfinite(w) ? static_cast<float>(w) : 0.0f;
}

} // namespace sonar::render
