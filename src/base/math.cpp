// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/math.hpp>

#include <cmath>

namespace sonar {

namespace {

// Any unit vector perpendicular to the unit vector v.
Vec3 any_perpendicular(const Vec3& v) {
    const Vec3 helper = std::fabs(v.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
    return normalize(cross(helper, v));
}

// The axis a decomposed transform keeps alone, the other two scaled to nothing, or -1.
int single_axis(const Trs& t) {
    const bool x = t.scale.x * t.scale.x > degenerate_axis_sq;
    const bool y = t.scale.y * t.scale.y > degenerate_axis_sq;
    const bool z = t.scale.z * t.scale.z > degenerate_axis_sq;
    if (int{x} + int{y} + int{z} != 1)
        return -1;
    return x ? 0 : y ? 1 : 2;
}

// `from` turned along the shortest arc that carries its axis `k` onto the direction of `to`'s.
Quat carried(const Quat& from, const Quat& to, int k) {
    static constexpr Vec3 unit[3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    return normalize(rotation_between(rotate(from, unit[k]), rotate(to, unit[k])) * from);
}

} // namespace

Quat rotation_between(const Vec3& from, const Vec3& to) {
    // (from x to, 1 + from . to) is twice cos(half the angle) times the rotation's quaternion.
    const float w = 1.0f + dot(from, to);
    if (!(w > 1e-6f)) {
        const Vec3 axis = any_perpendicular(from);
        return {axis.x, axis.y, axis.z, 0.0f};
    }
    const Vec3 c = cross(from, to);
    return normalize(Quat{c.x, c.y, c.z, w});
}

BlendRotations blend_rotations(const Trs& a, const Trs& b) {
    if (!oriented(a))
        return {b.rotation, b.rotation};
    if (!oriented(b))
        return {a.rotation, a.rotation};
    const int ka = single_axis(a);
    const int kb = single_axis(b);
    if (kb >= 0 && (ka < 0 || ka == kb))
        return {a.rotation, carried(a.rotation, b.rotation, kb)};
    if (ka >= 0 && kb < 0)
        return {carried(b.rotation, a.rotation, ka), b.rotation};
    return {a.rotation, b.rotation};
}

bool inverse(const Mat44& a, Mat44& out) {
    // Cofactor expansion through the 2x2 minors of the top and bottom row pairs.
    const auto& e = a.m;
    const float s0 = e[0][0] * e[1][1] - e[1][0] * e[0][1];
    const float s1 = e[0][0] * e[1][2] - e[1][0] * e[0][2];
    const float s2 = e[0][0] * e[1][3] - e[1][0] * e[0][3];
    const float s3 = e[0][1] * e[1][2] - e[1][1] * e[0][2];
    const float s4 = e[0][1] * e[1][3] - e[1][1] * e[0][3];
    const float s5 = e[0][2] * e[1][3] - e[1][2] * e[0][3];
    const float c5 = e[2][2] * e[3][3] - e[3][2] * e[2][3];
    const float c4 = e[2][1] * e[3][3] - e[3][1] * e[2][3];
    const float c3 = e[2][1] * e[3][2] - e[3][1] * e[2][2];
    const float c2 = e[2][0] * e[3][3] - e[3][0] * e[2][3];
    const float c1 = e[2][0] * e[3][2] - e[3][0] * e[2][2];
    const float c0 = e[2][0] * e[3][1] - e[3][0] * e[2][1];
    const float det = s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0;
    if (!(std::fabs(det) > 0.0f))
        return false;
    const float inv = 1.0f / det;
    Mat44 r;
    r.m[0][0] = (e[1][1] * c5 - e[1][2] * c4 + e[1][3] * c3) * inv;
    r.m[0][1] = (-e[0][1] * c5 + e[0][2] * c4 - e[0][3] * c3) * inv;
    r.m[0][2] = (e[3][1] * s5 - e[3][2] * s4 + e[3][3] * s3) * inv;
    r.m[0][3] = (-e[2][1] * s5 + e[2][2] * s4 - e[2][3] * s3) * inv;
    r.m[1][0] = (-e[1][0] * c5 + e[1][2] * c2 - e[1][3] * c1) * inv;
    r.m[1][1] = (e[0][0] * c5 - e[0][2] * c2 + e[0][3] * c1) * inv;
    r.m[1][2] = (-e[3][0] * s5 + e[3][2] * s2 - e[3][3] * s1) * inv;
    r.m[1][3] = (e[2][0] * s5 - e[2][2] * s2 + e[2][3] * s1) * inv;
    r.m[2][0] = (e[1][0] * c4 - e[1][1] * c2 + e[1][3] * c0) * inv;
    r.m[2][1] = (-e[0][0] * c4 + e[0][1] * c2 - e[0][3] * c0) * inv;
    r.m[2][2] = (e[3][0] * s4 - e[3][1] * s2 + e[3][3] * s0) * inv;
    r.m[2][3] = (-e[2][0] * s4 + e[2][1] * s2 - e[2][3] * s0) * inv;
    r.m[3][0] = (-e[1][0] * c3 + e[1][1] * c1 - e[1][2] * c0) * inv;
    r.m[3][1] = (e[0][0] * c3 - e[0][1] * c1 + e[0][2] * c0) * inv;
    r.m[3][2] = (-e[3][0] * s3 + e[3][1] * s1 - e[3][2] * s0) * inv;
    r.m[3][3] = (e[2][0] * s3 - e[2][1] * s1 + e[2][2] * s0) * inv;
    out = r;
    return true;
}

bool inverse_affine(const Mat34& a, Mat34& out) {
    // The inverse of the 3x3 part is its adjugate over its determinant; the translation is then -inverse * t.
    const auto& e = a.m;
    const float c00 = e[1][1] * e[2][2] - e[1][2] * e[2][1];
    const float c01 = e[1][2] * e[2][0] - e[1][0] * e[2][2];
    const float c02 = e[1][0] * e[2][1] - e[1][1] * e[2][0];
    const float det = e[0][0] * c00 + e[0][1] * c01 + e[0][2] * c02;
    if (!(std::fabs(det) > 0.0f))
        return false;
    const float inv = 1.0f / det;
    Mat34 r{
        c00 * inv, (e[0][2] * e[2][1] - e[0][1] * e[2][2]) * inv, (e[0][1] * e[1][2] - e[0][2] * e[1][1]) * inv, 0.0f,
        c01 * inv, (e[0][0] * e[2][2] - e[0][2] * e[2][0]) * inv, (e[0][2] * e[1][0] - e[0][0] * e[1][2]) * inv, 0.0f,
        c02 * inv, (e[0][1] * e[2][0] - e[0][0] * e[2][1]) * inv, (e[0][0] * e[1][1] - e[0][1] * e[1][0]) * inv, 0.0f};
    r.set_column(3, -transform_vector(r, a.column(3)));
    out = r;
    return true;
}

Trs decompose(const Mat34& m) {
    Trs trs;
    trs.translation = m.column(3);
    const auto& e = m.m;
    // Fast path for pure translation / axis-aligned positive scale (most static world nodes, UI, and unrotated props).
    if (e[0][1] == 0.0f && e[0][2] == 0.0f && e[1][0] == 0.0f && e[1][2] == 0.0f && e[2][0] == 0.0f &&
        e[2][1] == 0.0f && e[0][0] > 1e-12f && e[1][1] > 1e-12f && e[2][2] > 1e-12f) {
        trs.rotation = {0.0f, 0.0f, 0.0f, 1.0f};
        trs.scale = {e[0][0], e[1][1], e[2][2]};
        return trs;
    }

    const Vec3 a0 = m.column(0), a1 = m.column(1), a2 = m.column(2);
    const float l0 = length_sq(a0), l1 = length_sq(a1), l2 = length_sq(a2);
    // Fast path for unit-scale 3x3 (most animated joints and rotated static nodes): skips stack arrays and rebuilds.
    if (std::fabs(l0 - 1.0f) <= 1.0e-6f && std::fabs(l1 - 1.0f) <= 1.0e-6f && std::fabs(l2 - 1.0f) <= 1.0e-6f) {
        if (dot(a0, cross(a1, a2)) >= 0.0f) {
            trs.rotation = Quat::from_matrix(m);
            trs.scale = {1.0f, 1.0f, 1.0f};
            return trs;
        }
        Mat34 flipped = m;
        flipped.m[0][0] = -e[0][0];
        flipped.m[1][0] = -e[1][0];
        flipped.m[2][0] = -e[2][0];
        trs.rotation = Quat::from_matrix(flipped);
        trs.scale = {-1.0f, 1.0f, 1.0f};
        return trs;
    }

    Vec3 axes[3] = {a0, a1, a2};
    const float lens[3] = {l0, l1, l2};
    float scale[3];
    bool present[3];
    int present_count = 0;
    for (int i = 0; i < 3; ++i) {
        const float len_sq = lens[i];
        if (std::fabs(len_sq - 1.0f) <= 1.0e-6f) {
            present[i] = true;
            scale[i] = 1.0f;
            ++present_count;
            continue;
        }
        present[i] = len_sq > degenerate_axis_sq;
        scale[i] = std::sqrt(len_sq);
        axes[i] = present[i] ? axes[i] / scale[i] : Vec3{};
        present_count += present[i] ? 1 : 0;
    }

    // Axes are cyclic in a right-handed basis: axis i+2 = axis i x axis i+1 (indices mod 3).
    if (present_count == 3) {
        if (dot(axes[0], cross(axes[1], axes[2])) < 0.0f) {
            scale[0] = -scale[0];
            axes[0] = -axes[0];
        }
    } else if (present_count == 2) {
        const int missing = !present[0] ? 0 : !present[1] ? 1 : 2;
        const Vec3 rebuilt = normalize(cross(axes[(missing + 1) % 3], axes[(missing + 2) % 3]));
        if (rebuilt == Vec3{}) {
            present[missing] = false;
            present[(missing + 2) % 3] = false; // the two are parallel: keep one direction only
            present_count = 1;
        } else {
            axes[missing] = rebuilt;
        }
    }
    if (present_count == 1) {
        const int k = present[0] ? 0 : present[1] ? 1 : 2;
        axes[(k + 1) % 3] = any_perpendicular(axes[k]);
        axes[(k + 2) % 3] = cross(axes[k], axes[(k + 1) % 3]);
    } else if (present_count == 0) {
        axes[0] = {1.0f, 0.0f, 0.0f};
        axes[1] = {0.0f, 1.0f, 0.0f};
        axes[2] = {0.0f, 0.0f, 1.0f};
    }

    Mat34 rotation;
    for (int i = 0; i < 3; ++i)
        rotation.set_column(i, axes[i]);
    trs.rotation = Quat::from_matrix(rotation);
    trs.scale = {scale[0], scale[1], scale[2]};
    return trs;
}

Mat34 interpolate(const Mat34& a, const Mat34& b, float t) {
    if (t <= 0.0f)
        return a;
    if (t >= 1.0f)
        return b;
    const Trs ta = decompose(a);
    const Trs tb = decompose(b);
    Trs blended;
    blended.translation = lerp(ta.translation, tb.translation, t);
    const BlendRotations rotations = blend_rotations(ta, tb);
    blended.rotation = slerp(rotations.a, rotations.b, t);
    blended.scale = lerp(ta.scale, tb.scale, t);
    return compose(blended);
}

} // namespace sonar
