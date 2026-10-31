// The presenter's half of the renderer (render.hpp): matching a pair of frames and blending it at alpha
// (time-and-interpolation.md, Interpolation).
#include "render/render.hpp"

#include <sonar/base/math.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace sonar::render {
namespace {

// |dot| of two unit quaternions is cos(angle / 2): below cos(45 degrees), the rotation turned more than 90.
constexpr float max_turn_dot = 0.70710678f;

float largest_scale(const Vec3& s) { return std::max({std::fabs(s.x), std::fabs(s.y), std::fabs(s.z)}); }

sl_mat34 lerp_elements(const sl_mat34& a, const sl_mat34& b, float t) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = lerp(a.m[i][j], b.m[i][j], t);
    return r;
}

// The camera between two: the eye (the view's inverse) blended decomposed, so an orbiting camera's eye moves along
// the blend rather than its view translation; the projection element by element. The current camera when a view
// matrix cannot be inverted.
sl_camera blend_camera(const sl_camera& a, const sl_camera& b, float t) {
    sl_camera r = b;
    Mat34 eye_a, eye_b, view;
    if (inverse_affine(a.view, eye_a) && inverse_affine(b.view, eye_b) &&
        inverse_affine(interpolate(eye_a, eye_b, t), view))
        r.view = view;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.projection.m[i][j] = lerp(a.projection.m[i][j], b.projection.m[i][j], t);
    return r;
}

} // namespace

void Renderer::match(const Frame* prev, const Frame& cur) {
    matched_[0] = prev ? prev->serial : 0;
    matched_[1] = cur.serial;
    for (uint32_t i = 0; i < cur.xform_count; ++i) {
        xform_match_[i] = none;
        xform_cause_[i] = cur.snap_cause[i];
    }
    if (prev) {
        // Merge-join of the two sorted id lists. An id repeated in the current frame already snaps (its cause);
        // one repeated in the previous frame matches nothing for certain, so it snaps too.
        uint32_t j = 0;
        for (uint32_t k = 0; k < cur.sorted_count; ++k) {
            const IdIndex& c = cur.sorted[k];
            while (j < prev->sorted_count && prev->sorted[j].id < c.id)
                ++j;
            if (xform_cause_[c.index] != SL_SNAP_NONE || j == prev->sorted_count || prev->sorted[j].id != c.id)
                continue;
            if (j + 1 < prev->sorted_count && prev->sorted[j + 1].id == c.id) {
                xform_cause_[c.index] = SL_SNAP_DUPLICATE;
                continue;
            }
            const uint32_t p = prev->sorted[j].index;
            const Trs& a = prev->trs[p];
            const Trs& b = cur.trs[c.index];
            if (std::fabs(dot(a.rotation, b.rotation)) < max_turn_dot) {
                xform_cause_[c.index] = SL_SNAP_ROTATION;
            } else if (snap_distance_ > 0.0f && length(b.translation - a.translation) >
                                                    snap_distance_ * std::max(1.0f, largest_scale(b.scale))) {
                xform_cause_[c.index] = SL_SNAP_DISTANCE;
            } else {
                xform_match_[c.index] = p;
            }
        }
    }
    std::fill(std::begin(snap_counts_), std::end(snap_counts_), 0u);
    for (uint32_t i = 0; i < cur.xform_count; ++i) {
        if (xform_cause_[i] == SL_SNAP_NONE && xform_match_[i] == none)
            xform_cause_[i] = SL_SNAP_UNMATCHED;
        ++snap_counts_[xform_cause_[i]];
    }

    // Views match by id, or by their place among the frame's views when both have none.
    for (uint32_t v = 0; v < cur.view_count; ++v) {
        view_match_[v] = none;
        if (!prev || cur.cut[v])
            continue;
        const uint64_t id = cur.views[v].id;
        if (id == 0) {
            if (v < prev->view_count && prev->views[v].id == 0)
                view_match_[v] = v;
            continue;
        }
        for (uint32_t u = 0; u < prev->view_count && view_match_[v] == none; ++u)
            if (prev->views[u].id == id)
                view_match_[v] = u;
    }
}

sl_result Renderer::present(float alpha, sl_resolved_frame* out) {
    uint32_t prev_slot, cur_slot;
    {
        std::lock_guard lock(mutex_);
        prev_slot = held_[0] = latest_[0];
        cur_slot = held_[1] = latest_[1];
    }
    if (cur_slot == none)
        return SL_ERROR_NOT_FOUND;
    const Frame& cur = frames_[cur_slot];
    const Frame* prev = prev_slot == none ? nullptr : &frames_[prev_slot];
    if (matched_[0] != (prev ? prev->serial : 0) || matched_[1] != cur.serial)
        match(prev, cur);

    const float t = std::isnan(alpha) ? 1.0f : std::clamp(alpha, 0.0f, 1.0f);
    for (uint32_t i = 0; i < cur.xform_count; ++i) {
        const uint32_t p = xform_match_[i];
        const XformRecord& b = cur.xforms[i];
        if (p == none || t >= 1.0f) {
            out_xforms_[i] = b.world;
        } else if (t <= 0.0f) {
            out_xforms_[i] = prev->xforms[p].world;
        } else if (b.flags & SL_XF_LERP) {
            out_xforms_[i] = lerp_elements(prev->xforms[p].world, b.world, t);
        } else {
            const Trs& ta = prev->trs[p];
            const Trs& tb = cur.trs[i];
            Trs blended;
            blended.translation = lerp(ta.translation, tb.translation, t);
            blended.rotation = slerp(ta.rotation, tb.rotation, t);
            blended.scale = lerp(ta.scale, tb.scale, t);
            out_xforms_[i] = compose(blended);
        }
    }
    for (uint32_t v = 0; v < cur.view_count; ++v) {
        out_views_[v] = cur.views[v];
        const uint32_t u = view_match_[v];
        if (u == none || t >= 1.0f)
            continue;
        out_views_[v].camera =
            t <= 0.0f ? prev->views[u].camera : blend_camera(prev->views[u].camera, cur.views[v].camera, t);
    }

    sl_resolved_frame r{};
    r.serial = cur.serial;
    r.previous_serial = prev ? prev->serial : 0;
    r.alpha = t;
    r.view_count = cur.view_count;
    r.views = out_views_.data();
    r.draw_count = cur.draw_count;
    r.draws = cur.draws.data();
    r.xform_count = cur.xform_count;
    r.xforms = out_xforms_.data();
    r.snaps = xform_cause_.data();
    std::copy(std::begin(snap_counts_), std::end(snap_counts_), r.snap_counts);
    sink_->present(r);
    presented_.fetch_add(1, std::memory_order_relaxed);
    if (out)
        *out = r;
    return SL_OK;
}

} // namespace sonar::render
