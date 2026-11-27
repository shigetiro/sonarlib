// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's pose: one node's matrix as the static walks make it. The rotations are checked against the textbook
// matrices in double, and the rounding the console's instructions leave (fused translations, the scale's truncated
// third column, flushed denormals) on values where it shows.
#include <sonar/kit/ninja/ninja.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

constexpr uint32_t units = SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL;

uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
float from_bits(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

sl_mat34 identity() { return sl_mat34{{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}}; }

// A parent with a rotation, a scale and a translation, every entry a float of few bits.
sl_mat34 parent() { return sl_mat34{{{0.5f, -0.75f, 0.25f, 3}, {1, 0.5f, -0.5f, -2}, {0.25f, 1.5f, 2, 0.125f}}}; }

sl_ninja_node node_with(uint32_t flags) {
    sl_ninja_node n{};
    n.flags = flags;
    n.scale[0] = n.scale[1] = n.scale[2] = 1;
    n.quaternion[3] = 1;
    return n;
}

bool same_bits(const sl_mat34& a, const sl_mat34& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

struct D33 {
    double m[3][3];
};
D33 mul(const D33& a, const D33& b) {
    D33 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            for (int k = 0; k < 3; ++k)
                r.m[i][j] += a.m[i][k] * b.m[k][j];
    return r;
}
// Textbook rotations for column vectors, from the kit's table.
D33 rx(int32_t a) {
    float s, c;
    sl_ninja_sin_cos(a, &s, &c);
    return D33{{{1, 0, 0}, {0, c, -s}, {0, s, c}}};
}
D33 ry(int32_t a) {
    float s, c;
    sl_ninja_sin_cos(a, &s, &c);
    return D33{{{c, 0, s}, {0, 1, 0}, {-s, 0, c}}};
}
D33 rz(int32_t a) {
    float s, c;
    sl_ninja_sin_cos(a, &s, &c);
    return D33{{{c, -s, 0}, {s, c, 0}, {0, 0, 1}}};
}
D33 rotation_of(const sl_mat34& m) {
    D33 r{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] = m.m[i][j];
    return r;
}
void check_rotation(const sl_mat34& got, const D33& want, double tolerance) {
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            CHECK_NEAR(got.m[i][j], want.m[i][j], tolerance);
}

// C_MTXQuat's matrix, in double.
D33 quaternion(double x, double y, double z, double w) {
    const double s = 2 / (x * x + y * y + z * z + w * w);
    return D33{{{1 - s * (y * y + z * z), s * (x * y - w * z), s * (x * z + w * y)},
                {s * (x * y + w * z), 1 - s * (x * x + z * z), s * (y * z - w * x)},
                {s * (x * z - w * y), s * (y * z + w * x), 1 - s * (x * x + y * y)}}};
}

} // namespace

TEST_CASE("kit ninja: the table's sines and cosines") {
    float s = 2, c = 2;
    sl_ninja_sin_cos(0, &s, &c);
    CHECK_EQ(s, 0.0f);
    CHECK_EQ(c, 1.0f);
    // pi as 3.14159203 leaves the quarter turn's cosine a little above 0.
    sl_ninja_sin_cos(0x4000, &s, &c);
    CHECK_EQ(s, 1.0f);
    CHECK(c > 0.0f);
    CHECK_NEAR(c, 3.14e-7, 1e-9);
    sl_ninja_sin_cos(0x8000, &s, &c);
    CHECK_EQ(c, -1.0f);
    CHECK_NEAR(s, 6.278e-7, 1e-9);
    sl_ninja_sin_cos(0x2000, &s, &c);
    CHECK_NEAR(s, std::sqrt(0.5), 2e-7);
    CHECK_NEAR(c, std::sqrt(0.5), 2e-7);
    // Only the low 16 bits count.
    float s2, c2;
    sl_ninja_sin_cos(-0x4000, &s, &c);
    sl_ninja_sin_cos(0xC000, &s2, &c2);
    CHECK_EQ(bits(s), bits(s2));
    CHECK_EQ(bits(c), bits(c2));
    sl_ninja_sin_cos(0x12345, &s, &c);
    sl_ninja_sin_cos(0x2345, &s2, &c2);
    CHECK_EQ(bits(s), bits(s2));
    CHECK_EQ(bits(c), bits(c2));
    sl_ninja_sin_cos(0x4000, nullptr, &c);
    sl_ninja_sin_cos(0x4000, &s, nullptr);
    CHECK_EQ(s, 1.0f);
}

TEST_CASE("kit ninja: with all three unit flags the node takes its parent's matrix as it stands") {
    sl_mat34 p = parent();
    p.m[1][1] = -1e-40f; // a denormal the walk does not flush: it pushes no matrix
    sl_ninja_node n = node_with(units);
    n.position[0] = 5;
    n.angles[2] = 0x4000;
    n.scale[1] = 9;
    sl_mat34 out{};
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    CHECK(same_bits(out, p));
    // NULL parent is the identity; NULL node copies the parent.
    sl_ninja_node_transform(&n, nullptr, nullptr, &out);
    CHECK(same_bits(out, identity()));
    sl_ninja_node_transform(nullptr, &p, nullptr, &out);
    CHECK(same_bits(out, p));
    sl_ninja_node_transform(&n, &p, nullptr, nullptr);
}

TEST_CASE("kit ninja: the translation post-multiplies, each row's x and z fused") {
    sl_ninja_node n = node_with(SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL);
    n.position[0] = 2;
    n.position[1] = -4;
    n.position[2] = 0.5f;
    const sl_mat34 p = parent();
    sl_mat34 out{};
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c)
            CHECK_EQ(out.m[r][c], p.m[r][c]);
        CHECK_EQ(out.m[r][3], p.m[r][0] * 2 + p.m[r][1] * -4 + p.m[r][2] * 0.5f + p.m[r][3]);
    }
    // m2 z + m0 x in one rounding: (1 + 2^-12)^2 - 1 is 2^-11 + 2^-24, where a rounded product would leave 2^-11.
    sl_mat34 q = identity();
    q.m[0][2] = 1 + 0x1p-12f;
    n.position[0] = -1;
    n.position[1] = 0;
    n.position[2] = 1 + 0x1p-12f;
    sl_ninja_node_transform(&n, &q, nullptr, &out);
    CHECK_EQ(out.m[0][3], 0x1p-11f + 0x1p-24f);
}

TEST_CASE("kit ninja: the angles rotate Rz * Ry * Rx, or Ry * Rx * Rz, after the translation") {
    sl_ninja_node n = node_with(SL_NINJA_EVAL_UNIT_SCL);
    n.position[0] = 1;
    n.position[1] = 2;
    n.position[2] = 3;
    n.angles[0] = 0x2000;
    n.angles[1] = 0x1000;
    n.angles[2] = 0x3000;
    const sl_mat34 p = parent();
    sl_mat34 out{};
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    check_rotation(out, mul(mul(mul(rotation_of(p), rz(0x3000)), ry(0x1000)), rx(0x2000)), 2e-6);
    for (int r = 0; r < 3; ++r)
        CHECK_EQ(out.m[r][3], p.m[r][0] * 1 + p.m[r][1] * 2 + p.m[r][2] * 3 + p.m[r][3]);

    n.flags |= SL_NINJA_EVAL_ZXY_ANG;
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    check_rotation(out, mul(mul(mul(rotation_of(p), ry(0x1000)), rx(0x2000)), rz(0x3000)), 2e-6);
}

TEST_CASE("kit ninja: a quarter turn about z is the table's sine and cosine, and a zero angle is skipped") {
    sl_ninja_node n = node_with(SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_SCL);
    n.angles[2] = 0x4000;
    sl_mat34 out{};
    sl_ninja_node_transform(&n, nullptr, nullptr, &out);
    float s, c;
    sl_ninja_sin_cos(0x4000, &s, &c);
    const sl_mat34 want{{{c, -s, 0, 0}, {s, c, 0, 0}, {0, 0, 1, 0}}};
    for (int r = 0; r < 3; ++r)
        for (int col = 0; col < 4; ++col)
            CHECK_EQ(out.m[r][col], want.m[r][col]);

    // 0x10000 is a whole turn's 16 bits of 0, which the walk skips: the matrix is the parent's.
    const sl_mat34 p = parent();
    n.angles[0] = 0x10000;
    n.angles[1] = 0;
    n.angles[2] = static_cast<int32_t>(0xFFFF0000u);
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    CHECK(same_bits(out, p));
    // And the high bits never count.
    n.angles[2] = 0x14000;
    sl_mat34 high{};
    sl_ninja_node_transform(&n, &p, nullptr, &high);
    n.angles[0] = 0;
    n.angles[2] = 0x4000;
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    CHECK(same_bits(out, high));
}

TEST_CASE("kit ninja: a quaternion is PSMTXQuat's rotation, post-multiplied") {
    sl_ninja_node n = node_with(SL_NINJA_EVAL_QUATERNION | SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_SCL);
    const sl_mat34 p = parent();
    sl_mat34 out{};
    // The identity quaternion leaves the parent exactly.
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    CHECK(same_bits(out, p));

    // A quarter turn about z, the same as the angle's.
    const float h = static_cast<float>(std::sqrt(0.5));
    n.quaternion[2] = h;
    n.quaternion[3] = h;
    sl_ninja_node_transform(&n, nullptr, nullptr, &out);
    check_rotation(out, D33{{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}}, 1e-6);

    // Any quaternion, of any length: its rotation times the parent's, the translation kept.
    n.quaternion[0] = 0.25f;
    n.quaternion[1] = -0.75f;
    n.quaternion[2] = 1.25f;
    n.quaternion[3] = 2;
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    check_rotation(out, mul(rotation_of(p), quaternion(0.25, -0.75, 1.25, 2)), 4e-6);
    for (int r = 0; r < 3; ++r)
        CHECK_EQ(out.m[r][3], p.m[r][3]);
}

TEST_CASE("kit ninja: SAVE keeps the parent, and SAVED_ROTATION takes the saved 3 x 3") {
    const sl_mat34 p = parent();
    sl_mat34 saved = identity();
    sl_ninja_node n = node_with(SL_NINJA_EVAL_SAVE | SL_NINJA_EVAL_UNIT_SCL);
    n.angles[1] = 0x4000;
    sl_mat34 out{};
    sl_ninja_node_transform(&n, &p, &saved, &out);
    CHECK(same_bits(saved, p));
    CHECK(!same_bits(out, p));

    // The 3 x 3 replaced, after a translation through the parent's.
    sl_mat34 other = identity();
    other.m[0][1] = 0.5f;
    other.m[2][0] = -2;
    other.m[1][3] = 77; // not taken
    n = node_with(SL_NINJA_EVAL_SAVED_ROTATION);
    n.position[2] = 2;
    n.angles[0] = 0x4000; // not read
    n.scale[0] = 3;
    sl_ninja_node_transform(&n, &p, &other, &out);
    for (int r = 0; r < 3; ++r) {
        CHECK_EQ(out.m[r][0], 3 * other.m[r][0]);
        CHECK_EQ(out.m[r][1], other.m[r][1]);
        CHECK_EQ(out.m[r][2], other.m[r][2]);
        CHECK_EQ(out.m[r][3], p.m[r][2] * 2 + p.m[r][3]);
    }
    // No saved matrix reads as the identity's 3 x 3.
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    CHECK_EQ(out.m[0][0], 3.0f);
    CHECK_EQ(out.m[0][1], 0.0f);
    CHECK_EQ(out.m[1][1], 1.0f);

    // Both: the node keeps its parent's 3 x 3.
    n.flags |= SL_NINJA_EVAL_SAVE;
    n.scale[0] = 1;
    sl_ninja_node_transform(&n, &p, &saved, &out);
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            CHECK_EQ(out.m[r][c], p.m[r][c]);
}

TEST_CASE("kit ninja: the scale's first two columns round, its third truncates") {
    sl_mat34 p = identity();
    for (auto& row : p.m) {
        row[0] = 0.7f;
        row[1] = 0.7f;
        row[2] = 0.7f;
    }
    sl_ninja_node n = node_with(SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_ANG);
    n.scale[0] = n.scale[1] = n.scale[2] = 0.3f;
    sl_mat34 out{};
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    for (int r = 0; r < 3; ++r) {
        // 0.3f * 0.7f is nearer 0x3E570A3E; toward zero it is 0x3E570A3D.
        CHECK_EQ(bits(out.m[r][0]), 0x3E570A3Eu);
        CHECK_EQ(bits(out.m[r][1]), 0x3E570A3Eu);
        CHECK_EQ(bits(out.m[r][2]), 0x3E570A3Du);
        CHECK_EQ(out.m[r][3], p.m[r][3]);
    }
    // A plain scale of the identity.
    n.scale[0] = 2;
    n.scale[1] = -3;
    n.scale[2] = 4;
    sl_ninja_node_transform(&n, nullptr, nullptr, &out);
    const sl_mat34 want{{{2, 0, 0, 0}, {0, -3, 0, 0}, {0, 0, 4, 0}}};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_EQ(out.m[r][c], want.m[r][c]);
}

TEST_CASE("kit ninja: a pushed or saved matrix has its denormals flushed, keeping their signs") {
    sl_mat34 p = parent();
    p.m[1][2] = -1e-40f;
    p.m[2][3] = 1e-41f;
    sl_mat34 saved{};
    sl_ninja_node n = node_with(SL_NINJA_EVAL_SAVE | units);
    sl_mat34 out{};
    sl_ninja_node_transform(&n, &p, &saved, &out);
    CHECK(same_bits(out, p));
    CHECK_EQ(bits(saved.m[1][2]), 0x80000000u);
    CHECK_EQ(bits(saved.m[2][3]), 0u);

    n.flags = SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL;
    sl_ninja_node_transform(&n, &p, nullptr, &out);
    CHECK_EQ(bits(out.m[1][2]), 0x80000000u);
    CHECK_EQ(bits(out.m[2][3]), 0u);
    CHECK_EQ(out.m[0][0], p.m[0][0]);
    // A translation that comes out denormal is stored as zero.
    n.position[0] = from_bits(0x00400000u);
    sl_ninja_node_transform(&n, nullptr, nullptr, &out);
    CHECK_EQ(bits(out.m[0][3]), 0u);
}

TEST_CASE("kit ninja: out may be the parent or the saved matrix") {
    sl_ninja_node n = node_with(SL_NINJA_EVAL_SAVE);
    n.position[0] = 1;
    n.position[2] = -2;
    n.angles[0] = 0x1800;
    n.angles[2] = 0x0C00;
    n.scale[1] = 2;
    const sl_mat34 p = parent();
    sl_mat34 saved{}, want{};
    sl_ninja_node_transform(&n, &p, &saved, &want);

    sl_mat34 in_place = p;
    sl_ninja_node_transform(&n, &in_place, &saved, &in_place);
    CHECK(same_bits(in_place, want));
    sl_mat34 into_saved = p;
    sl_ninja_node_transform(&n, &p, &into_saved, &into_saved);
    CHECK(same_bits(into_saved, want));
}
