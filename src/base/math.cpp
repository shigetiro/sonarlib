#include <sonar/base/math.hpp>

#include <cmath>

namespace sonar {

namespace {

// Below this squared length an axis column counts as scaled to nothing; its direction is rounding noise.
constexpr float degenerate_axis_sq = 1e-30f;

// Any unit vector perpendicular to the unit vector v.
Vec3 any_perpendicular(const Vec3& v) {
    const Vec3 helper = std::fabs(v.x) < 0.9f ? Vec3{1.0f, 0.0f, 0.0f} : Vec3{0.0f, 1.0f, 0.0f};
    return normalize(cross(helper, v));
}

} // namespace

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

    Vec3 axes[3] = {m.column(0), m.column(1), m.column(2)};
    float scale[3];
    bool present[3];
    int present_count = 0;
    for (int i = 0; i < 3; ++i) {
        const float len_sq = length_sq(axes[i]);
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
    blended.rotation = slerp(ta.rotation, tb.rotation, t);
    blended.scale = lerp(ta.scale, tb.scale, t);
    return compose(blended);
}

} // namespace sonar
