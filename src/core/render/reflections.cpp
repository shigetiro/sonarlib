// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/reflections.hpp"

#include "render/lights.hpp"
#include "render/shadows.hpp"

#include <sonar/base/math.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

double dot3(const double (&a)[3], const double (&b)[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// cos(0.01): normals within a hundredth of a radian.
constexpr double same_normal_cosine = 0.99995000041666;
constexpr double same_distance_share = 0.01;

// Whether a plane's normal is near enough to the world's up to be turned up: a level surface, a pool's, is seen
// from above whatever side the camera is on; any other, a wall a rule file marks, from the camera's side.
constexpr double level_up = 0.5;

int sign(double v) { return (v > 0.0) - (v < 0.0); }

} // namespace

bool place_reflectors(const sl_resolved_frame& frame, const Frame& current, const Frame* previous,
                      const Pairing* pairing, Vector<PlacedReflector>& out) {
    out.clear();
    if (!out.reserve(current.reflectors.size()))
        return false;
    for (const FrameReflector& r : current.reflectors) {
        if (r.draw >= current.draw_count || r.axis > 2)
            continue;
        const uint32_t v = current.draws[r.draw].view.id - 1;
        if (v >= current.view_count || !lights_view(current.views[v]))
            continue;
        const Mat34 world = presented_world(frame, current, previous, pairing, r.xform);
        const Vec3 at = transform_point(world, Vec3{r.center[0], r.center[1], r.center[2]});
        // The plane's normal is the cross of the transform's two other columns, which a transform that scales one
        // axis more than another, or shears, turns as the plane turns, where the axis's own column would not.
        const int a = (r.axis + 1) % 3, b = (r.axis + 2) % 3;
        const double ca[3] = {world.m[0][a], world.m[1][a], world.m[2][a]};
        const double cb[3] = {world.m[0][b], world.m[1][b], world.m[2][b]};
        double n[3] = {ca[1] * cb[2] - ca[2] * cb[1], ca[2] * cb[0] - ca[0] * cb[2], ca[0] * cb[1] - ca[1] * cb[0]};
        const double length = std::sqrt(dot3(n, n));
        if (!(length > 0.0) || !std::isfinite(length) || !std::isfinite(at.x) || !std::isfinite(at.y) ||
            !std::isfinite(at.z))
            continue;
        for (double& c : n)
            c /= length;
        (void)out.push_back(PlacedReflector{{n[0], n[1], n[2]}, {at.x, at.y, at.z}, r.largest});
    }
    return true;
}

bool same_plane(const ReflectPlane& a, const ReflectPlane& b) {
    return dot3(a.normal, b.normal) > same_normal_cosine &&
           std::fabs(a.d - b.d) <= same_distance_share * std::max(a.largest, b.largest);
}

bool PlaneChooser::choose(const PlacedReflector* placed, size_t count, const double (&camera)[3], ReflectPlane& out) {
    planes_.clear();
    for (size_t i = 0; i < count; ++i) {
        const PlacedReflector& p = placed[i];
        ReflectPlane plane;
        std::memcpy(plane.normal, p.normal, sizeof plane.normal);
        const double toward[3] = {camera[0] - p.at[0], camera[1] - p.at[1], camera[2] - p.at[2]};
        const bool flip = std::fabs(plane.normal[1]) >= level_up ? plane.normal[1] < 0.0 : dot3(plane.normal, toward) < 0.0;
        if (flip)
            for (double& c : plane.normal)
                c = -c;
        plane.d = -dot3(plane.normal, p.at);
        plane.largest = p.largest;
        const double distance2 = std::max(dot3(toward, toward), 1e-12);
        plane.size = p.largest * p.largest / distance2;
        bool merged = false;
        for (ReflectPlane& q : planes_) {
            if (same_plane(q, plane)) {
                q.size += plane.size;
                q.largest = std::max(q.largest, plane.largest);
                merged = true;
                break;
            }
        }
        if (!merged && !planes_.push_back(plane))
            break;
    }
    // The candidates: the planes the camera is above. The held one, while a candidate, stays until another is the
    // margin times larger.
    const ReflectPlane* best = nullptr;
    const ReflectPlane* held = nullptr;
    for (const ReflectPlane& q : planes_) {
        if (!(dot3(q.normal, camera) + q.d > 0.0) || !std::isfinite(q.size))
            continue;
        if (!best || q.size > best->size)
            best = &q;
        if (held_ && !held && same_plane(q, last_))
            held = &q;
    }
    const ReflectPlane* chosen = held && !(best->size > reflect_switch_margin * held->size) ? held : best;
    held_ = chosen != nullptr;
    if (!chosen)
        return false;
    last_ = *chosen;
    out = *chosen;
    return true;
}

bool mirror_matrix(const ReflectPlane& plane, const sl_mat44& clip_from_world, float (&out)[4][4]) {
    double c[4][4], inverse[4][4];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k)
            c[r][k] = clip_from_world.m[r][k];
    if (!invert4(c, inverse))
        return false;
    // R, the reflection about the plane: p - 2 (n · p + d) n.
    const double(&n)[3] = plane.normal;
    double reflect[4][4] = {};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k)
            reflect[r][k] = (r == k ? 1.0 : 0.0) - 2.0 * n[r] * n[k];
        reflect[r][3] = -2.0 * plane.d * n[r];
    }
    reflect[3][3] = 1.0;
    // C · R · C⁻¹.
    double cr[4][4], m[4][4];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = 0.0;
            for (int j = 0; j < 4; ++j)
                sum += c[r][j] * reflect[j][k];
            cr[r][k] = sum;
        }
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = 0.0;
            for (int j = 0; j < 4; ++j)
                sum += cr[r][j] * inverse[j][k];
            m[r][k] = sum;
        }
    // What is reflected lies on the far side of the plane in the mirrored world, the camera's side's image: the plane
    // with its sign turned, -(n, d), in the mirrored clip, whose points are C times the mirrored world's.
    const double world_plane[4] = {-n[0], -n[1], -n[2], -plane.d};
    double clip_plane[4];
    for (int k = 0; k < 4; ++k) {
        double sum = 0.0;
        for (int j = 0; j < 4; ++j)
            sum += inverse[j][k] * world_plane[j];
        clip_plane[k] = sum;
    }
    const double q[4] = {static_cast<double>(sign(clip_plane[0])), static_cast<double>(sign(clip_plane[1])), 1.0, 1.0};
    const double cq = clip_plane[0] * q[0] + clip_plane[1] * q[1] + clip_plane[2] * q[2] + clip_plane[3] * q[3];
    if (!(cq > 1e-12) || !std::isfinite(cq))
        return false;
    double row2[4] = {};
    for (int k = 0; k < 4; ++k)
        for (int j = 0; j < 4; ++j)
            row2[k] += clip_plane[j] / cq * m[j][k];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            out[r][k] = static_cast<float>(r == 2 ? row2[k] : m[r][k]);
            if (!std::isfinite(out[r][k]))
                return false;
        }
    return true;
}

void reflect_uniforms(const ReflectPlane* plane, const sl_mat34& view, const sl_mat44& projection, uint32_t width,
                      uint32_t height, float strength, ReflectUniforms& out) {
    if (!plane || width == 0 || height == 0 || !clip_eye_rows(projection, out.eye)) {
        std::memset(&out, 0, sizeof out);
        return;
    }
    // The plane in eye space: a point p = W e of the world from the eye W = [Rw | tw] has n · p + d =
    // (Rwᵀ n) · e + (n · tw + d).
    double full[4][4] = {}, inverse[4][4];
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            full[r][k] = view.m[r][k];
    full[3][3] = 1.0;
    if (!invert4(full, inverse)) {
        std::memset(&out, 0, sizeof out);
        return;
    }
    double n[3], d = plane->d;
    for (int k = 0; k < 3; ++k) {
        n[k] = inverse[0][k] * plane->normal[0] + inverse[1][k] * plane->normal[1] +
               inverse[2][k] * plane->normal[2];
        d += plane->normal[k] * inverse[k][3];
    }
    const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (!(length > 0.0) || !std::isfinite(length)) {
        std::memset(&out, 0, sizeof out);
        return;
    }
    for (int k = 0; k < 3; ++k)
        out.plane[k] = static_cast<float>(n[k] / length);
    out.plane[3] = static_cast<float>(d / length);
    out.mirror[0] = 1.0f / static_cast<float>(width);
    out.mirror[1] = 1.0f / static_cast<float>(height);
    out.mirror[2] = strength;
    out.mirror[3] = reflect_f0;
}

} // namespace sonar::render
