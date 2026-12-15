// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's effects (render.h, sl_render_set_bloom and sl_render_set_ambient_occlusion): where a present's are
// drawn among its views, and how the scene view's depth turns into its w. The GPU sink's EffectChain (effect_chain.hpp)
// draws them.
#pragma once

#include "render/place.hpp"

#include <sonar/render.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sonar::render {

// Where a present's effects are drawn among its views: before view `before`, or after the last when it is the
// views' count; from the scene view, or not at all with none (sl_render_stats::effects_unplaced). The views marked
// SL_VIEW_OVER_SCENE from view `over_from` up to the point are drawn at it, after the effects, in their order; and with
// them, in their views' order, the draws the frame classes as the HUD's (SL_DRAW_CLASS_HUD) in the other views from
// view `hud_from` up to it.
struct EffectPoint {
    static constexpr uint32_t no_scene = UINT32_MAX;
    uint32_t before = 0;
    uint32_t scene = no_scene;
    uint32_t over_from = 0;
    uint32_t hud_from = 0;
};

// The effect point of a present's count views, drawn(v) true for each view the sink draws into the main target and
// held(v) for each that one of its copies follows: before the first of them marked SL_VIEW_2D that comes after one
// marked neither SL_VIEW_2D nor SL_VIEW_OVER_SCENE, else after the last. The scene view is the last of them before the
// point that is marked neither and is in perspective, its projection's w depending on the depth. The views over the
// scene drawn at the point are those after the first marked neither, after the last that clears or is held and after
// the last marked neither that is not in perspective, so that nothing a copy holds, a clear covers or a fade across the
// scene covers moves. A view of the game's own shadow map (SL_VIEW_SHADOW_MAP) is none of these. The HUD's draws in
// the views marked neither are drawn at the point from the first of them on, the draws of a view that clears after
// its clear: so that none takes the scene's occlusion or bloom, wherever its view is, while what a copy holds and a
// fade covers stays as drawn, as for the views over the scene.
template <class Drawn, class Held>
EffectPoint effect_point(const sl_view_desc* views, uint32_t count, Drawn&& drawn, Held&& held) {
    EffectPoint at{count, EffectPoint::no_scene, count, count};
    bool scene = false;     // a drawn view marked neither came before
    uint32_t first = count; // past the first of them
    uint32_t bar = 0;       // past the last view that clears or is held
    uint32_t hud_bar = 0;   // the last view that clears, or past the last that is held
    for (uint32_t v = 0; v < count; ++v) {
        if (!drawn(v))
            continue;
        const uint32_t flags = views[v].flags;
        if (flags & SL_VIEW_2D) {
            if (scene) {
                at.before = v;
                break;
            }
        } else if (!(flags & (SL_VIEW_OVER_SCENE | SL_VIEW_SHADOW_MAP))) {
            if (!scene)
                first = v + 1;
            scene = true;
            if (views[v].camera.projection.m[3][2] != 0.0f)
                at.scene = v;
            else
                bar = hud_bar = v + 1; // a fade or a bar across the scene, which what is over it before stays under
        }
        if (flags & (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH))
            bar = v + 1, hud_bar = std::max(hud_bar, v);
        if (held(v))
            bar = hud_bar = v + 1;
    }
    at.over_from = std::min(std::max(first, bar), at.before);
    at.hud_from = scene ? std::min(std::max(first - 1, hud_bar), at.before) : at.before;
    return at;
}

// Whether view v, among those before the effect point, is drawn at it.
inline bool drawn_at_point(const EffectPoint& at, const sl_view_desc& view, uint32_t v) {
    return v >= at.over_from && v < at.before && (view.flags & (SL_VIEW_OVER_SCENE | SL_VIEW_2D)) == SL_VIEW_OVER_SCENE;
}

// Whether view v's draws the frame classes as the HUD's, before the effect point, are drawn at it, the view's others
// where it is.
inline bool hud_at_point(const EffectPoint& at, const sl_view_desc& view, uint32_t v) {
    return v >= at.hud_from && v < at.before && !(view.flags & (SL_VIEW_OVER_SCENE | SL_VIEW_2D | SL_VIEW_SHADOW_MAP));
}

// Up to max_effect_points disjoint scene effect points in a present (one for a single-viewport scene, matching
// effect_point(); one per split-screen tile when a frame renders disjoint 3D viewports, either batched before 2D or
// interleaved with per-tile 2D).
constexpr uint32_t max_effect_points = 4;
struct EffectPoints {
    EffectPoint points[max_effect_points]{};
    uint32_t count = 0;
};

template <class Drawn, class Held>
EffectPoints effect_points(const sl_view_desc* views, uint32_t count, Drawn&& drawn, Held&& held) {
    EffectPoints out{};
    bool scene = false;
    uint32_t scene_view = EffectPoint::no_scene;
    uint32_t first = count;
    uint32_t bar = 0;
    uint32_t hud_bar = 0;
    const auto overlaps_emitted = [&](uint32_t v) {
        for (uint32_t i = 0; i < out.count; ++i)
            if (view_bounds_overlap(views[out.points[i].scene], views[v]))
                return true;
        return false;
    };
    const auto flush = [&](uint32_t before) {
        if (scene_view != EffectPoint::no_scene && out.count < max_effect_points) {
            EffectPoint at{before, scene_view, std::min(std::max(first, bar), before),
                           std::min(std::max(first - 1, hud_bar), before)};
            out.points[out.count++] = at;
        }
        scene = false;
        scene_view = EffectPoint::no_scene;
        first = count;
        bar = before;
        hud_bar = before;
    };
    for (uint32_t v = 0; v < count; ++v) {
        if (!drawn(v))
            continue;
        const uint32_t flags = views[v].flags;
        if (flags & SL_VIEW_2D) {
            if (scene)
                flush(v);
            continue;
        }
        if (!(flags & (SL_VIEW_OVER_SCENE | SL_VIEW_SHADOW_MAP))) {
            const bool persp = views[v].camera.projection.m[3][2] != 0.0f;
            // A perspective scene view whose bounds do not overlap the current open scene view starts a new split tile.
            if (persp && scene_view != EffectPoint::no_scene && !view_bounds_overlap(views[scene_view], views[v]))
                flush(v);
            // Ignore extra perspective views after a prior point whose bounds overlap an already-finished tile.
            if (!scene && persp && overlaps_emitted(v))
                continue;
            if (!scene) {
                first = v + 1;
                bar = v;
                hud_bar = v;
            }
            scene = true;
            if (persp)
                scene_view = v;
            else
                bar = hud_bar = v + 1;
        }
        if (scene && (flags & (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH)))
            bar = v + 1, hud_bar = std::max(hud_bar, v);
        if (scene && held(v))
            bar = hud_bar = v + 1;
    }
    if (scene)
        flush(count);
    return out;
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
