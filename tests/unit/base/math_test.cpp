// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/math.hpp>

#include "sl_test.hpp"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <initializer_list>

using namespace sonar;

namespace {

constexpr float pi = 3.14159265358979f;

#define CHECK_VEC3_NEAR(a, b, tolerance)                                                                               \
    do {                                                                                                               \
        const Vec3 check_a_ = (a), check_b_ = (b);                                                                     \
        CHECK_NEAR(check_a_.x, check_b_.x, tolerance);                                                                 \
        CHECK_NEAR(check_a_.y, check_b_.y, tolerance);                                                                 \
        CHECK_NEAR(check_a_.z, check_b_.z, tolerance);                                                                 \
    } while (0)

#define CHECK_MAT_NEAR(a, b, rows, tolerance)                                                                          \
    do {                                                                                                               \
        const auto& check_a_ = (a);                                                                                    \
        const auto& check_b_ = (b);                                                                                    \
        for (int r_ = 0; r_ < (rows); ++r_)                                                                            \
            for (int c_ = 0; c_ < 4; ++c_)                                                                             \
                CHECK_NEAR(check_a_.m[r_][c_], check_b_.m[r_][c_], tolerance);                                         \
    } while (0)

// Two unit quaternions are the same rotation when they are equal or opposite.
#define CHECK_SAME_ROTATION(a, b, tolerance) CHECK_NEAR(std::fabs(dot((a), (b))), 1.0f, tolerance)

// A deterministic generator, so a failure reproduces.
struct Random {
    uint32_t state = 12345u;
    float unit() {
        state = state * 1664525u + 1013904223u;
        return static_cast<float>(state >> 8) / 16777216.0f;
    }
    float range(float lo, float hi) { return lo + (hi - lo) * unit(); }
    Vec3 vec(float lo, float hi) { return {range(lo, hi), range(lo, hi), range(lo, hi)}; }
    Quat rotation() { return Quat::from_axis_angle(vec(-1.0f, 1.0f), range(-pi, pi)); }
};

// The rotation angle from a to b, by atan2 so that small angles keep their precision.
float angle_between(const Quat& a, const Quat& b) {
    const Quat d = conjugate(a) * b;
    return 2.0f * std::atan2(length(d.xyz()), std::fabs(d.w));
}

float trace_sum(const sl_mat34* m) { return m->m[0][0] + m->m[1][1] + m->m[2][2]; }

} // namespace

TEST_CASE("C++ types are the C layouts") {
    static_assert(offsetof(sl_mat34, m[2][3]) == 11 * sizeof(float));
    static_assert(offsetof(sl_quat, w) == 3 * sizeof(float));
    const Mat34 scaled = Mat34::from_scale({2.0f, 3.0f, 4.0f});
    CHECK_EQ(trace_sum(&scaled), 9.0f); // a Mat34 passes as `const sl_mat34*`

    sl_vec3 c_vec = {1.0f, 2.0f, 3.0f};
    const Vec3 v = c_vec;
    const sl_vec3 back = v * 2.0f;
    CHECK_EQ(back.z, 6.0f);

    sl_mat34 c_mat = sl_mat34_identity();
    c_mat.m[1][3] = 7.0f;
    const Mat34 from_c = c_mat;
    CHECK(from_c == Mat34::from_translation({0.0f, 7.0f, 0.0f}));
    CHECK(std::memcmp(&c_mat, &from_c, sizeof c_mat) == 0);
    CHECK(Quat{sl_quat_identity()} == Quat::identity());
    CHECK(Mat44{sl_mat44_identity()} == Mat44::identity());
}

TEST_CASE("vector arithmetic, dot, cross and length") {
    static_assert(cross(Vec3{1, 0, 0}, Vec3{0, 1, 0}) == Vec3{0, 0, 1});
    static_assert(dot(Vec4{1, 2, 3, 4}, Vec4{5, 6, 7, 8}) == 70.0f);
    static_assert(Vec2{1, 2} * 3.0f - Vec2{1, 1} == Vec2{2, 5});
    Vec3 v{3.0f, 4.0f, 0.0f};
    CHECK_EQ(length(v), 5.0f);
    CHECK_EQ(length_sq(v), 25.0f);
    CHECK_VEC3_NEAR(normalize(v), Vec3(0.6f, 0.8f, 0.0f), 1e-7);
    v += Vec3{1.0f, 1.0f, 1.0f};
    v *= 2.0f;
    CHECK(v == Vec3(8.0f, 10.0f, 2.0f));
    CHECK(v / 2.0f == Vec3(4.0f, 5.0f, 1.0f));
    CHECK(Vec3(1, 2, 3) * Vec3(4, 5, 6) == Vec3(4, 10, 18));
    const Vec3 a{1.0f, -2.0f, 0.5f}, b{-3.0f, 0.25f, 4.0f};
    CHECK_NEAR(dot(cross(a, b), a), 0.0f, 1e-6);
    CHECK_NEAR(dot(cross(a, b), b), 0.0f, 1e-6);
}

TEST_CASE("normalize is safe on zero") {
    CHECK(normalize(Vec3{}) == Vec3{});
    CHECK(normalize(Vec2{}) == Vec2{});
    CHECK(normalize(Quat{0, 0, 0, 0}) == Quat::identity());
    CHECK(inverse(Quat{0, 0, 0, 0}) == Quat::identity());
    CHECK(Quat::from_axis_angle(Vec3{}, 1.0f) == Quat::identity());
    CHECK_EQ(length(normalize(Vec4{1e-20f, 0, 0, 0})), 1.0f);                       // squared length is denormal
    CHECK_VEC3_NEAR(normalize(Vec3{3e-30f, 0, 4e-30f}), Vec3(0.6f, 0, 0.8f), 1e-7); // squared length is zero
}

TEST_CASE("lerp is exact at both ends") {
    const Vec3 a{0.1f, 1e6f, -3.3f}, b{7.7f, -0.3f, 1e-3f};
    CHECK(lerp(a, b, 0.0f) == a);
    CHECK(lerp(a, b, 1.0f) == b);
    CHECK_VEC3_NEAR(lerp(Vec3{0, 0, 0}, Vec3{2, 4, 8}, 0.25f), Vec3(0.5f, 1.0f, 2.0f), 1e-7);
    CHECK_EQ(lerp(0.3f, 0.7f, 1.0f), 0.7f);
}

TEST_CASE("quaternions rotate and compose like matrices") {
    const Quat quarter_z = Quat::from_axis_angle({0, 0, 1}, pi / 2);
    CHECK_VEC3_NEAR(rotate(quarter_z, {1, 0, 0}), Vec3(0, 1, 0), 1e-6);
    const Quat quarter_x = Quat::from_axis_angle({2, 0, 0}, pi / 2); // axis length does not matter
    CHECK_VEC3_NEAR(rotate(quarter_x, {0, 1, 0}), Vec3(0, 0, 1), 1e-6);
    // The right-hand factor rotates first.
    CHECK_VEC3_NEAR(rotate(quarter_z * quarter_x, {1, 0, 0}), Vec3(0, 1, 0), 1e-6);
    CHECK_VEC3_NEAR(rotate(quarter_x * quarter_z, {1, 0, 0}), Vec3(0, 0, 1), 1e-6);

    Random rng;
    for (int i = 0; i < 200; ++i) {
        const Quat a = rng.rotation(), b = rng.rotation();
        const Vec3 v = rng.vec(-10.0f, 10.0f);
        CHECK_VEC3_NEAR(rotate(a * b, v), rotate(a, rotate(b, v)), 1e-4);
        CHECK_VEC3_NEAR(rotate(a, v), transform_point(Mat34::from_rotation(a), v), 1e-4);
        CHECK_VEC3_NEAR(rotate(inverse(a), rotate(a, v)), v, 1e-4);
        CHECK_SAME_ROTATION(a * conjugate(a), Quat::identity(), 1e-6);
        CHECK_NEAR(length(rotate(a, v)), length(v), 1e-4);
    }
    const Quat scaled{0.0f, 0.0f, 2.0f, 2.0f}; // not unit: inverse divides by the squared length
    const Quat product = scaled * inverse(scaled);
    CHECK_NEAR(product.w, 1.0f, 1e-6);
    CHECK_NEAR(length(product.xyz()), 0.0f, 1e-6);
}

TEST_CASE("quaternion to matrix and back, through every branch") {
    Random rng;
    for (int i = 0; i < 500; ++i) {
        const Quat q = rng.rotation();
        CHECK_SAME_ROTATION(Quat::from_matrix(Mat34::from_rotation(q)), q, 1e-5);
    }
    // Half turns have trace -1, so the diagonal branches pick the axis.
    for (const Vec3 axis : {Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}, Vec3{1, 1, 0}, Vec3{0, -1, 1}}) {
        const Quat q = Quat::from_axis_angle(axis, pi);
        CHECK_SAME_ROTATION(Quat::from_matrix(Mat34::from_rotation(q)), q, 1e-5);
    }
}

TEST_CASE("slerp endpoints, midpoint and constant speed") {
    const Quat a = Quat::from_axis_angle({0, 1, 0}, 0.3f);
    const Quat b = Quat::from_axis_angle({1, 2, 3}, 2.0f);
    CHECK(slerp(a, b, 0.0f) == a);
    CHECK_SAME_ROTATION(slerp(a, b, 1.0f), b, 1e-6);

    const Quat zero = Quat::identity();
    const Quat right = Quat::from_axis_angle({0, 0, 1}, pi / 2);
    CHECK_SAME_ROTATION(slerp(zero, right, 0.5f), Quat::from_axis_angle({0, 0, 1}, pi / 4), 1e-6);

    const Quat wide = Quat::from_axis_angle({0, 0, 1}, 160.0f * pi / 180.0f);
    for (float t : {0.1f, 0.25f, 0.6f, 0.9f}) {
        const Quat q = slerp(zero, wide, t);
        CHECK_NEAR(length(q), 1.0f, 1e-6);
        CHECK_NEAR(angle_between(zero, q), t * 160.0f * pi / 180.0f, 1e-5);
    }
}

TEST_CASE("slerp takes the shorter arc") {
    // -q is the same 30 degree rotation as q; blending toward it must not swing the long way, through 165 degrees.
    const Quat zero = Quat::identity();
    const Quat negated = -Quat::from_axis_angle({0, 1, 0}, pi / 6);
    const Quat half = slerp(zero, negated, 0.5f);
    CHECK_SAME_ROTATION(half, Quat::from_axis_angle({0, 1, 0}, pi / 12), 1e-6);
    CHECK_SAME_ROTATION(nlerp(zero, negated, 0.5f), Quat::from_axis_angle({0, 1, 0}, pi / 12), 1e-4);

    // Nearly parallel: the nlerp fallback still gives a unit quaternion between the two.
    const Quat near = Quat::from_axis_angle({0, 1, 0}, 1e-3f);
    const Quat mid = slerp(zero, near, 0.5f);
    CHECK_NEAR(length(mid), 1.0f, 1e-6);
    CHECK_NEAR(angle_between(zero, mid), 0.5e-3f, 1e-5);
}

namespace {

// slerp in double from the same float inputs, on the path the float blend took.
Quat slerp_double(const Quat& a, const Quat& b, float t, bool nlerp_path) {
    const double qa[4] = {a.x, a.y, a.z, a.w};
    double qb[4] = {b.x, b.y, b.z, b.w};
    double c = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
    if (c < 0.0) {
        c = -c;
        for (double& v : qb)
            v = -v;
    }
    double r[4];
    if (nlerp_path) {
        double len_sq = 0.0;
        for (int i = 0; i < 4; ++i) {
            r[i] = qa[i] * (1.0 - t) + qb[i] * t;
            len_sq += r[i] * r[i];
        }
        for (double& v : r)
            v /= std::sqrt(len_sq);
    } else {
        const double theta = std::acos(c);
        const double wa = std::sin((1.0 - t) * theta) / std::sin(theta);
        const double wb = std::sin(t * theta) / std::sin(theta);
        for (int i = 0; i < 4; ++i)
            r[i] = qa[i] * wa + qb[i] * wb;
    }
    return {static_cast<float>(r[0]), static_cast<float>(r[1]), static_cast<float>(r[2]), static_cast<float>(r[3])};
}

} // namespace

TEST_CASE("the rotation blend is within 2 ulps of a double slerp") {
    // Any pair, pairs on both sides of the nlerp threshold, and pairs a quarter turn apart or less, each sign.
    Random rng;
    const double ulp = 0x1p-23;
    double worst[2] = {0.0, 0.0};
    int count[2] = {0, 0};
    for (int i = 0; i < 100000; ++i) {
        const Quat a = rng.rotation();
        const float angle = i % 3 == 0   ? rng.range(-pi, pi)
                            : i % 3 == 1 ? rng.range(0.03f, 0.034f)
                                         : rng.range(0.0f, 0.1f);
        Quat b = a * Quat::from_axis_angle(rng.vec(-1.0f, 1.0f), angle);
        if (i % 2)
            b = -b;
        const float t = rng.unit();
        const SlerpPair pair = slerp_pair(a, b);
        const Quat q = slerp_at(pair, t);
        CHECK(q == slerp(a, b, t));
        const Quat d = slerp_double(a, b, t, pair.nlerp);
        const double error = std::fmax(std::fmax(std::fabs(double(q.x) - d.x), std::fabs(double(q.y) - d.y)),
                                       std::fmax(std::fabs(double(q.z) - d.z), std::fabs(double(q.w) - d.w)));
        worst[pair.nlerp] = std::fmax(worst[pair.nlerp], error / ulp);
        ++count[pair.nlerp];
    }
    CHECK(count[0] > 10000);
    CHECK(count[1] > 10000);
    CHECK(worst[0] <= 2.0);
    CHECK(worst[1] <= 2.0);
}

TEST_CASE("the rotation blend gives the same bits on every host") {
    // Adds, multiplies, and correctly rounded square roots and divisions only: these bits are every host's.
    CHECK(blend_acos(0.25) == 0x1.51700e0c14b25p+0);
    CHECK(blend_acos(0.75) == 0x1.720a392c1d955p-1);
    CHECK(blend_sin(1.0f) == 0x1.aed548p-1f);
    CHECK(blend_rsqrt(2.0f) == 0x1.6a09e8p-1f);

    const Quat a{0.1f, 0.2f, 0.3f, 0.9273618f};
    // The slerp path, a cosine above 1/2.
    const SlerpPair upper = slerp_pair(a, {-0.5f, 0.5f, 0.5f, 0.5f});
    CHECK(!upper.nlerp);
    CHECK(upper.theta == 0x1.b0acaap-1f);
    CHECK(upper.inv_sin == 0x1.563d2p+0f);
    CHECK(slerp_at(upper, 0.25f) == Quat(-0x1.f3b434p-5f, 0x1.31ad1ep-2f, 0x1.82bf5p-2f, 0x1.bfad9ap-1f));
    // The sign flipped.
    const SlerpPair flipped = slerp_pair(a, {0.6f, -0.3f, 0.1f, -0.7348469f});
    CHECK(flipped.b_near == Quat(-0.6f, 0.3f, -0.1f, 0.7348469f));
    CHECK(flipped.theta == 0x1.b8f95ap-1f);
    CHECK(flipped.inv_sin == 0x1.516e24p+0f);
    CHECK(slerp_at(flipped, 0.5f) == Quat(-0x1.19b8aap-2f, 0x1.19b8aap-2f, 0x1.c2c11p-4f, 0x1.d44798p-1f));
    // The nlerp path.
    const SlerpPair near = slerp_pair(a, {0.11f, 0.2f, 0.3f, 0.9269f});
    CHECK(near.nlerp);
    CHECK(slerp_at(near, 0.6f) == Quat(0x1.b204fp-4f, 0x1.9973c2p-3f, 0x1.3316d2p-2f, 0x1.da7fp-1f));
    // A cosine below 1/2.
    const SlerpPair lower = slerp_pair(Quat::identity(), {0.9f, 0.0f, 0.0f, 0.43588989f});
    CHECK(lower.theta == 0x1.1ea936p+0f);
    CHECK(lower.inv_sin == 0x1.1c71c8p+0f);
    CHECK(slerp_at(lower, 0.7f) == Quat(0x1.69794p-1f, 0.0f, 0.0f, 0x1.6a9a54p-1f));
}

TEST_CASE("the rotation blend is exact at alpha 0 and 1") {
    const Quat a{0.1f, 0.2f, 0.3f, 0.9273618f};
    for (const Quat b :
         {Quat(-0.5f, 0.5f, 0.5f, 0.5f), Quat(0.6f, -0.3f, 0.1f, -0.7348469f), Quat(0.11f, 0.2f, 0.3f, 0.9269f)}) {
        const SlerpPair pair = slerp_pair(a, b);
        CHECK(slerp_at(pair, 0.0f) == a);
        CHECK(slerp_at(pair, 1.0f) == pair.b_near);
        // An alpha a GPU may flush to 0 is 0 here too.
        CHECK(slerp_at(pair, 1e-40f) == a);
        CHECK(nlerp(a, b, 0.0f) == a);
        CHECK(nlerp(a, b, 1.0f) == pair.b_near);
    }
}

TEST_CASE("matrix products, points and vectors") {
    static_assert(Mat34::from_translation({1, 2, 3}) * Mat34::from_translation({4, 5, 6}) ==
                  Mat34::from_translation({5, 7, 9}));
    const Mat34 move = Mat34::from_translation({10, 0, 0});
    const Mat34 grow = Mat34::from_scale({2, 2, 2});
    CHECK(transform_point(move * grow, {1, 1, 1}) == Vec3(12, 2, 2)); // scale first
    CHECK(transform_point(grow * move, {1, 1, 1}) == Vec3(22, 2, 2));
    CHECK(transform_vector(move * grow, {1, 1, 1}) == Vec3(2, 2, 2)); // translation does not move vectors

    Random rng;
    for (int i = 0; i < 100; ++i) {
        const Mat34 a = compose({rng.vec(-5, 5), rng.rotation(), rng.vec(0.5f, 2)});
        const Mat34 b = compose({rng.vec(-5, 5), rng.rotation(), rng.vec(0.5f, 2)});
        const Vec3 p = rng.vec(-3, 3);
        CHECK_VEC3_NEAR(transform_point(a * b, p), transform_point(a, transform_point(b, p)), 1e-4);
        CHECK_MAT_NEAR(to_mat44(a * b), to_mat44(a) * to_mat44(b), 4, 1e-4);
        CHECK(to_mat44(a) * b == to_mat44(a) * to_mat44(b)); // the implicit row adds nothing
        CHECK_VEC3_NEAR(transform_point(to_mat44(a), p), transform_point(a, p), 1e-4);
        CHECK(to_mat34(to_mat44(a)) == a);
    }
    CHECK(Mat34::from_axis_angle({0, 0, 1}, 0.7f) == Mat34::from_rotation(Quat::from_axis_angle({0, 0, 1}, 0.7f)));
    CHECK(Mat44::from_translation({1, 2, 3}) == to_mat44(Mat34::from_translation({1, 2, 3})));
    CHECK(transpose(transpose(to_mat44(move))) == to_mat44(move));
}

TEST_CASE("projective points divide by w") {
    // A projection that puts depth in w: x' = x, w' = z.
    const Mat44 project{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0};
    CHECK_VEC3_NEAR(transform_point(project, {4, 2, 2}), Vec3(2, 1, 1), 1e-7);
    const Vec4 h = transform(project, Vec4{4, 2, 2, 1});
    CHECK_EQ(h.w, 2.0f);
}

TEST_CASE("inverse times matrix is the identity") {
    Random rng;
    for (int i = 0; i < 100; ++i) {
        // Non-uniform scale and shear, so the affine inverse cannot get away with a transpose.
        Mat34 a = compose({rng.vec(-50, 50), rng.rotation(), rng.vec(0.2f, 5)});
        a.m[0][1] += rng.range(-0.5f, 0.5f);
        Mat34 a_inv;
        REQUIRE(inverse_affine(a, a_inv));
        CHECK_MAT_NEAR(a_inv * a, Mat34::identity(), 3, 1e-4);
        CHECK_MAT_NEAR(a * a_inv, Mat34::identity(), 3, 1e-4);

        // A projective bottom row, kept small enough that the matrix stays well conditioned.
        Mat44 b = to_mat44(compose({rng.vec(-1, 1), rng.rotation(), rng.vec(0.5f, 2)}));
        b.m[3][0] = rng.range(-0.1f, 0.1f);
        b.m[3][2] = rng.range(-0.1f, 0.1f);
        Mat44 b_inv;
        REQUIRE(inverse(b, b_inv));
        CHECK_MAT_NEAR(b_inv * b, Mat44::identity(), 4, 1e-5);
        CHECK_MAT_NEAR(b * b_inv, Mat44::identity(), 4, 1e-5);

        const Mat34 rigid = compose({rng.vec(-50, 50), rng.rotation(), {1, 1, 1}});
        Mat34 rigid_inv;
        REQUIRE(inverse_affine(rigid, rigid_inv));
        CHECK_MAT_NEAR(inverse_rigid(rigid), rigid_inv, 3, 1e-4);
        CHECK_MAT_NEAR(inverse_rigid(rigid) * rigid, Mat34::identity(), 3, 1e-4);
    }
}

TEST_CASE("singular matrices do not invert and leave the output alone") {
    const Mat34 flat = Mat34::from_scale({1, 0, 1});
    Mat34 out34 = Mat34::from_translation({1, 2, 3});
    CHECK(!inverse_affine(flat, out34));
    CHECK(out34 == Mat34::from_translation({1, 2, 3}));
    Mat44 out44;
    CHECK(!inverse(to_mat44(flat), out44));
    CHECK(out44 == Mat44::identity());
    CHECK(!inverse(Mat44{1, 2, 3, 4, 2, 4, 6, 8, 0, 0, 1, 0, 0, 0, 0, 1}, out44)); // two dependent rows
}

TEST_CASE("decompose and compose round-trip") {
    Random rng;
    const Vec3 scales[] = {{1, 1, 1},     {2, 2, 2},  {2, 0.5f, 3}, {0.01f, 40, 1}, {-1, 1, 1},
                           {1, -2, 0.5f}, {1, 1, -3}, {-1, -1, 1},  {-2, -3, -4}};
    for (const Vec3& scale : scales) {
        for (int i = 0; i < 50; ++i) {
            const Vec3 t = rng.vec(-100, 100);
            const Mat34 m = compose({t, rng.rotation(), scale});
            const Trs trs = decompose(m);
            CHECK_MAT_NEAR(compose(trs), m, 3, 1e-4f * (1.0f + std::fabs(t.x) + std::fabs(t.y) + std::fabs(t.z)));
            CHECK_NEAR(length(trs.rotation), 1.0f, 1e-6);
            CHECK(trs.translation == t);
            // Magnitudes come back; the sign moves to x, and only when the transform mirrors.
            CHECK_NEAR(std::fabs(trs.scale.x), std::fabs(scale.x), 1e-4 * std::fabs(scale.x));
            CHECK_NEAR(std::fabs(trs.scale.y), std::fabs(scale.y), 1e-4 * std::fabs(scale.y));
            CHECK_NEAR(std::fabs(trs.scale.z), std::fabs(scale.z), 1e-4 * std::fabs(scale.z));
            const bool mirrored = scale.x * scale.y * scale.z < 0.0f;
            CHECK_EQ(trs.scale.x < 0.0f, mirrored);
            CHECK(trs.scale.y > 0.0f);
            CHECK(trs.scale.z > 0.0f);
        }
    }
}

TEST_CASE("decompose survives axes scaled to nothing") {
    Random rng;
    const Vec3 scales[] = {{0, 2, 3}, {2, 0, 3}, {2, 3, 0}, {0, 0, 5}, {0, 4, 0}, {0, 0, 0}};
    for (const Vec3& scale : scales) {
        const Quat r = rng.rotation();
        const Mat34 m = compose({{1, 2, 3}, r, scale});
        const Trs trs = decompose(m);
        CHECK_NEAR(length(trs.rotation), 1.0f, 1e-6);
        CHECK_MAT_NEAR(compose(trs), m, 3, 1e-5);
        CHECK_VEC3_NEAR(trs.scale, scale, 1e-5);
        if (scale.x != 0.0f || scale.y != 0.0f || scale.z != 0.0f) {
            // The axes that are there keep their directions.
            const float axis_scale[3] = {scale.x, scale.y, scale.z};
            for (int axis = 0; axis < 3; ++axis) {
                if (axis_scale[axis] != 0.0f)
                    CHECK_VEC3_NEAR(Mat34::from_rotation(trs.rotation).column(axis),
                                    Mat34::from_rotation(r).column(axis), 1e-5);
            }
        }
    }
}

TEST_CASE("rotation_between carries one direction onto another the short way") {
    Random rng;
    for (int i = 0; i < 50; ++i) {
        const Vec3 u = normalize(rng.vec(-1, 1));
        const Vec3 v = normalize(rng.vec(-1, 1));
        const Quat q = rotation_between(u, v);
        CHECK_NEAR(length(q), 1.0f, 1e-6);
        CHECK_VEC3_NEAR(rotate(q, u), v, 1e-5);
        // The short way: half the angle between the two, about an axis perpendicular to both.
        const double between =
            std::acos(std::fmax(-1.0, std::fmin(1.0, double{u.x} * v.x + double{u.y} * v.y + double{u.z} * v.z)));
        CHECK_NEAR(q.w, std::cos(0.5 * between), 1e-5);
        CHECK_NEAR(dot(q.xyz(), u), 0.0f, 1e-6);
    }
    const Vec3 x{1, 0, 0};
    CHECK(rotation_between(x, x) == Quat::identity());
    // Opposite directions: half a turn.
    const Quat half = rotation_between(x, -x);
    CHECK_VEC3_NEAR(rotate(half, x), -x, 1e-6);
    CHECK_EQ(half.w, 0.0f);
}

TEST_CASE("a transform with a single axis turns by that axis alone") {
    // Only z is there, as in a direction alone. decompose picks x and y around it, and its pick switches where z
    // crosses |x| = 0.9: stepped across that by turns of about a degree, the decompositions' own rotations jump by
    // more than 90 degrees there, while the blend's turn stays the axis's own.
    const auto direction = [](float x) { return Vec3{x, 0.3f, std::sqrt(1.0f - x * x - 0.09f)}; };
    const auto only_z = [](const Vec3& z, float size) {
        Mat34 m = Mat34::from_scale({0, 0, 0});
        m.set_column(2, z * size);
        m.set_column(3, {1, 2, 3});
        return m;
    };
    const auto turn_of = [](const Vec3& a, const Vec3& b) {
        return std::acos(std::fmin(1.0, double{a.x} * b.x + double{a.y} * b.y + double{a.z} * b.z));
    };
    bool jumped = false;
    for (int step = 0; step < 50; ++step) {
        const Vec3 da = direction(0.85f + 0.002f * static_cast<float>(step));
        const Vec3 db = direction(0.85f + 0.002f * static_cast<float>(step + 1));
        const Mat34 a = only_z(da, 2.0f);
        const Mat34 b = only_z(db, 3.0f);
        const Trs ta = decompose(a);
        const Trs tb = decompose(b);
        jumped = jumped || std::fabs(dot(ta.rotation, tb.rotation)) < std::cos(pi / 4);
        const BlendRotations r = blend_rotations(ta, tb);
        CHECK(r.a == ta.rotation);
        CHECK_VEC3_NEAR(rotate(r.b, Vec3{0, 0, 1}), db, 1e-5);
        CHECK_NEAR(std::fabs(dot(r.a, r.b)), std::cos(0.5 * turn_of(da, db)), 1e-5);
        // Halfway, the axis is halfway along the arc, at the size halfway, and the hidden axes stay hidden.
        const Mat34 mid = interpolate(a, b, 0.5f);
        CHECK_VEC3_NEAR(mid.column(2), normalize(da + db) * 2.5f, 1e-5);
        CHECK_VEC3_NEAR(mid.column(0), Vec3{}, 0.0);
        CHECK_VEC3_NEAR(mid.column(1), Vec3{}, 0.0);
    }
    CHECK(jumped);

    // A whole transform that shrinks onto its z axis, and back: the turn is the axis's, and the whole side keeps its
    // rotation.
    const Quat whole = Quat::from_axis_angle({1, 2, 3}, 0.7f);
    const Trs full = decompose(compose({{0, 0, 0}, whole, {1, 1, 1}}));
    const Vec3 tilted = normalize(rotate(whole, Vec3{0, 0, 1}) + Vec3{0.01f, 0, 0});
    const Trs thin = decompose(only_z(tilted, 1.0f));
    const double turn = turn_of(rotate(whole, Vec3{0, 0, 1}), tilted);
    const BlendRotations shrink = blend_rotations(full, thin);
    CHECK(shrink.a == full.rotation);
    CHECK_VEC3_NEAR(rotate(shrink.b, Vec3{0, 0, 1}), tilted, 1e-5);
    CHECK_NEAR(std::fabs(dot(shrink.a, shrink.b)), std::cos(0.5 * turn), 1e-5);
    const BlendRotations grow = blend_rotations(thin, full);
    CHECK(grow.b == full.rotation);
    CHECK_VEC3_NEAR(rotate(grow.a, Vec3{0, 0, 1}), tilted, 1e-5);
    CHECK_NEAR(std::fabs(dot(grow.a, grow.b)), std::cos(0.5 * turn), 1e-5);
    // Single axes that differ: each side's own.
    const Trs other = decompose(compose({{0, 0, 0}, whole, {2, 0, 0}}));
    const BlendRotations apart = blend_rotations(thin, other);
    CHECK(apart.a == thin.rotation);
    CHECK(apart.b == other.rotation);
}

TEST_CASE("interpolate is exact at the ticks") {
    Random rng;
    const Mat34 a = compose({rng.vec(-9, 9), rng.rotation(), {1, 2, 3}});
    const Mat34 b = compose({rng.vec(-9, 9), rng.rotation(), {-1, 2, 3}});
    CHECK(interpolate(a, b, 0.0f) == a);
    CHECK(interpolate(a, b, 1.0f) == b);
    CHECK(interpolate(a, b, -0.5f) == a);
    CHECK(interpolate(a, b, 1.5f) == b);
}

TEST_CASE("interpolate blends translation, rotation and scale separately") {
    const Mat34 a = compose({{0, 0, 0}, Quat::identity(), {1, 1, 1}});
    const Mat34 b = compose({{10, 20, 0}, Quat::from_axis_angle({0, 1, 0}, pi / 2), {3, 1, 5}});
    const Mat34 expected = compose({{5, 10, 0}, Quat::from_axis_angle({0, 1, 0}, pi / 4), {2, 1, 3}});
    CHECK_MAT_NEAR(interpolate(a, b, 0.5f), expected, 3, 1e-5);

    // A half-turn blend keeps its axes full length; lerping the elements would shrink them to almost nothing.
    const Mat34 turned = Mat34::from_axis_angle({0, 0, 1}, 170.0f * pi / 180.0f);
    const Mat34 mid = interpolate(Mat34::identity(), turned, 0.5f);
    CHECK_NEAR(length(mid.column(0)), 1.0f, 1e-5);
    CHECK_NEAR(length(mid.column(1)), 1.0f, 1e-5);
    const Vec3 lerped_x = lerp(Mat34::identity().column(0), turned.column(0), 0.5f);
    CHECK(length(lerped_x) < 0.1f);

    // Two mirrored transforms blend into a mirrored one.
    const Mat34 ma = compose({{0, 0, 0}, Quat::from_axis_angle({1, 0, 0}, 0.2f), {1, -1, 1}});
    const Mat34 mb = compose({{0, 0, 0}, Quat::from_axis_angle({1, 0, 0}, 0.8f), {1, -1, 1}});
    const Mat34 mm = interpolate(ma, mb, 0.5f);
    CHECK_MAT_NEAR(mm, compose({{0, 0, 0}, Quat::from_axis_angle({1, 0, 0}, 0.5f), {1, -1, 1}}), 3, 1e-5);
    CHECK(dot(mm.column(0), cross(mm.column(1), mm.column(2))) < 0.0f);
}
