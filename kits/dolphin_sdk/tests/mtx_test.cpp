// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's matrix and vector functions (mtx.c) on fixed inputs: exact where the result is exact, otherwise against
// the same arithmetic in double precision to a few units in the last place, the fused multiply-adds exactly.
#include "sl_test.hpp"

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>

extern "C" {
typedef float Mtx[3][4];
typedef float Mtx44[4][4];
struct Vec {
    float x, y, z;
};
struct Quaternion {
    float x, y, z, w;
};

void PSMTXIdentity(Mtx m);
void PSMTXCopy(const Mtx src, Mtx dst);
void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab);
uint32_t PSMTXInverse(const Mtx src, Mtx inv);
void PSMTXTranspose(const Mtx src, Mtx xPose);
void PSMTXScale(Mtx m, float xS, float yS, float zS);
void PSMTXTrans(Mtx m, float xT, float yT, float zT);
void PSMTXRotRad(Mtx m, char axis, float rad);
void PSMTXRotAxisRad(Mtx m, const Vec* axis, float rad);
void PSMTXQuat(Mtx m, const Quaternion* q);
void PSMTXMultVec(const Mtx m, const Vec* src, Vec* dst);
void PSMTXMultVecArray(const Mtx m, const Vec* srcBase, Vec* dstBase, uint32_t count);
void PSMTXMultVecSR(const Mtx m, const Vec* src, Vec* dst);
void PSMTXMultVecArraySR(const Mtx m, const Vec* srcBase, Vec* dstBase, uint32_t count);
float PSVECDistance(const Vec* a, const Vec* b);
void C_MTXPerspective(Mtx44 m, float fovY, float aspect, float n, float f);
void C_MTXFrustum(Mtx44 m, float t, float b, float l, float r, float n, float f);
void C_MTXOrtho(Mtx44 m, float t, float b, float l, float r, float n, float f);
void C_MTXLookAt(Mtx m, const Vec* camPos, const Vec* camUp, const Vec* target);
void C_MTXLightPerspective(Mtx m, float fovY, float aspect, float scaleS, float scaleT, float transS, float transT);
void C_MTXLightFrustum(Mtx m, float t, float b, float l, float r, float n, float scaleS, float scaleT, float transS,
                       float transT);
}

namespace {

// A float result within ulps units of float precision of the double reference, scaled by its magnitude (at least 1).
void check_near(float got, double want, double ulps = 4.0) {
    double tolerance = ulps * FLT_EPSILON * std::fmax(1.0, std::fabs(want));
    CHECK_NEAR(static_cast<double>(got), want, tolerance);
}

// Each element of a matrix of rows rows.
template <int rows>
void check_near(const float (&got)[rows][4], const double (&want)[rows][4], double ulps = 4.0) {
    for (int i = 0; i < rows; i++)
        for (int j = 0; j < 4; j++)
            check_near(got[i][j], want[i][j], ulps);
}

void check_exact(const Mtx got, const float want[3][4]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            CHECK_EQ(got[i][j], want[i][j]);
}

// A float matrix as a double one, with the implied fourth row 0 0 0 1.
void widen(const Mtx m, double out[4][4]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            out[i][j] = m[i][j];
    out[3][0] = out[3][1] = out[3][2] = 0.0;
    out[3][3] = 1.0;
}

void concat_ref(const Mtx a, const Mtx b, double out[3][4]) {
    double da[4][4], db[4][4];
    widen(a, da);
    widen(b, db);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++) {
            out[i][j] = 0.0;
            for (int k = 0; k < 4; k++)
                out[i][j] += da[i][k] * db[k][j];
        }
}

const Mtx kA = {{0.75f, -1.5f, 0.25f, 10.0f}, {2.0f, 0.5f, -0.125f, -3.5f}, {-0.375f, 1.25f, 3.0f, 7.25f}};
const Mtx kB = {{1.1f, 0.2f, -0.3f, 4.4f}, {-0.6f, 0.9f, 0.7f, -1.3f}, {0.05f, -0.8f, 1.7f, 2.9f}};

// 1 + 2^-12: its square is 1 + 2^-11 + 2^-24, which a float holds only if nothing rounds before 1 is taken away.
const float kOnePlus = 1.0f + 1.0f / 4096.0f;
const double kSquareLessOne = 1.0 / 2048.0 + 1.0 / 16777216.0;

} // namespace

TEST_CASE("PSMTXIdentity, PSMTXTrans and PSMTXScale are exact") {
    Mtx m;
    std::memset(m, 0x7f, sizeof m);
    PSMTXIdentity(m);
    const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    check_exact(m, identity);
    PSMTXTrans(m, 1.5f, -2.25f, 1e20f);
    const float trans[3][4] = {{1, 0, 0, 1.5f}, {0, 1, 0, -2.25f}, {0, 0, 1, 1e20f}};
    check_exact(m, trans);
    PSMTXScale(m, 3.0f, -0.5f, 1e-30f);
    const float scale[3][4] = {{3.0f, 0, 0, 0}, {0, -0.5f, 0, 0}, {0, 0, 1e-30f, 0}};
    check_exact(m, scale);
}

TEST_CASE("PSMTXCopy and PSMTXTranspose are exact, in place too") {
    Mtx m;
    PSMTXCopy(kA, m);
    check_exact(m, kA);
    PSMTXCopy(m, m);
    check_exact(m, kA);
    Mtx t;
    PSMTXTranspose(kA, t);
    const float want[3][4] = {{0.75f, 2.0f, -0.375f, 0}, {-1.5f, 0.5f, 1.25f, 0}, {0.25f, -0.125f, 3.0f, 0}};
    check_exact(t, want);
    PSMTXTranspose(m, m);
    check_exact(m, want);
}

TEST_CASE("PSMTXConcat multiplies with the translation, in place, fused") {
    double want[3][4];
    concat_ref(kA, kB, want);
    Mtx ab;
    PSMTXConcat(kA, kB, ab);
    check_near(ab, want);
    Mtx a;
    PSMTXCopy(kA, a);
    PSMTXConcat(a, kB, a);
    check_near(a, want);
    PSMTXCopy(kB, a);
    PSMTXConcat(kA, a, a);
    check_near(a, want);

    const Mtx fa = {{-1.0f, kOnePlus, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const Mtx fb = {{1.0f, 0, 0, 0}, {kOnePlus, 1, 0, 0}, {0, 0, 1, 0}};
    PSMTXConcat(fa, fb, ab);
    CHECK_EQ(static_cast<double>(ab[0][0]), kSquareLessOne);
}

TEST_CASE("PSMTXInverse inverts, refuses a singular matrix, and works in place") {
    Mtx inv;
    REQUIRE_EQ(PSMTXInverse(kA, inv), 1u);
    double product[3][4];
    concat_ref(kA, inv, product);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            CHECK_NEAR(product[i][j], i == j ? 1.0 : 0.0, 64.0 * FLT_EPSILON);

    // The double inverse by cofactors.
    double m[4][4];
    widen(kA, m);
    double c[3][3];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            int r0 = (j + 1) % 3, r1 = (j + 2) % 3, c0 = (i + 1) % 3, c1 = (i + 2) % 3;
            c[i][j] = m[r0][c0] * m[r1][c1] - m[r0][c1] * m[r1][c0];
        }
    double det = m[0][0] * c[0][0] + m[1][0] * c[0][1] + m[2][0] * c[0][2];
    double want[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            want[i][j] = c[i][j] / det;
        want[i][3] = -(want[i][0] * m[0][3] + want[i][1] * m[1][3] + want[i][2] * m[2][3]);
    }
    check_near(inv, want, 16.0);

    Mtx same;
    PSMTXCopy(kA, same);
    REQUIRE_EQ(PSMTXInverse(same, same), 1u);
    check_near(same, want, 16.0);

    const Mtx singular = {{1, 2, 3, 4}, {2, 4, 6, 8}, {0, 1, 0, 0}};
    Mtx untouched;
    PSMTXCopy(kB, untouched);
    CHECK_EQ(PSMTXInverse(singular, untouched), 0u);
    check_exact(untouched, kB);
}

TEST_CASE("PSMTXRotRad turns about each axis, either case, and ignores others") {
    const float rad = 0.6f;
    double s = std::sin(static_cast<double>(rad)), c = std::cos(static_cast<double>(rad));
    const double x[3][4] = {{1, 0, 0, 0}, {0, c, -s, 0}, {0, s, c, 0}};
    const double y[3][4] = {{c, 0, s, 0}, {0, 1, 0, 0}, {-s, 0, c, 0}};
    const double z[3][4] = {{c, -s, 0, 0}, {s, c, 0, 0}, {0, 0, 1, 0}};
    Mtx m;
    PSMTXRotRad(m, 'x', rad);
    check_near(m, x, 2.0);
    PSMTXRotRad(m, 'Y', rad);
    check_near(m, y, 2.0);
    PSMTXRotRad(m, 'z', rad);
    check_near(m, z, 2.0);
    PSMTXCopy(kA, m);
    PSMTXRotRad(m, 'w', rad);
    check_exact(m, kA);
}

TEST_CASE("PSMTXRotAxisRad turns about a normalized axis") {
    const Vec axis = {1.0f, -2.0f, 2.5f};
    const float rad = -1.1f;
    double len = std::sqrt(1.0 + 4.0 + 6.25);
    double x = 1.0 / len, y = -2.0 / len, z = 2.5 / len;
    double s = std::sin(static_cast<double>(rad)), c = std::cos(static_cast<double>(rad)), t = 1.0 - c;
    const double want[3][4] = {{t * x * x + c, t * x * y - s * z, t * x * z + s * y, 0},
                               {t * x * y + s * z, t * y * y + c, t * y * z - s * x, 0},
                               {t * x * z - s * y, t * y * z + s * x, t * z * z + c, 0}};
    Mtx m;
    PSMTXRotAxisRad(m, &axis, rad);
    check_near(m, want, 8.0);
}

TEST_CASE("PSMTXQuat gives the rotation of a quaternion, unit or not") {
    const Quaternion quats[2] = {{0.5f, -0.5f, 0.5f, 0.5f}, {0.3f, 1.2f, -0.7f, 2.0f}};
    for (const Quaternion& q : quats) {
        double x = q.x, y = q.y, z = q.z, w = q.w;
        double s = 2.0 / (x * x + y * y + z * z + w * w);
        const double want[3][4] = {{1 - s * (y * y + z * z), s * (x * y - z * w), s * (x * z + y * w), 0},
                                   {s * (x * y + z * w), 1 - s * (x * x + z * z), s * (y * z - x * w), 0},
                                   {s * (x * z - y * w), s * (y * z + x * w), 1 - s * (x * x + y * y), 0}};
        Mtx m;
        PSMTXQuat(m, &q);
        check_near(m, want, 8.0);
    }
}

TEST_CASE("PSMTXMultVec and PSMTXMultVecSR transform a point and a direction, in place") {
    const Vec v = {1.5f, -2.0f, 0.75f};
    double want[3], want_sr[3];
    for (int i = 0; i < 3; i++) {
        want_sr[i] = double(kA[i][0]) * v.x + double(kA[i][1]) * v.y + double(kA[i][2]) * v.z;
        want[i] = want_sr[i] + kA[i][3];
    }
    Vec out;
    PSMTXMultVec(kA, &v, &out);
    check_near(out.x, want[0]);
    check_near(out.y, want[1]);
    check_near(out.z, want[2]);
    PSMTXMultVecSR(kA, &v, &out);
    check_near(out.x, want_sr[0]);
    check_near(out.y, want_sr[1]);
    check_near(out.z, want_sr[2]);
    Vec same = v;
    PSMTXMultVec(kA, &same, &same);
    check_near(same.x, want[0]);
    check_near(same.z, want[2]);
}

TEST_CASE("PSMTXMultVecArray and PSMTXMultVecArraySR transform each vector, fused, and none for 0") {
    const Vec src[3] = {{1.5f, -2.0f, 0.75f}, {0.0f, 4.0f, -1.0f}, {-3.25f, 0.5f, 2.0f}};
    Vec out[3];
    Vec out_sr[3];
    PSMTXMultVecArray(kB, src, out, 3);
    PSMTXMultVecArraySR(kB, src, out_sr, 3);
    for (int k = 0; k < 3; k++) {
        const float* v = &src[k].x;
        const float* got = &out[k].x;
        const float* got_sr = &out_sr[k].x;
        for (int i = 0; i < 3; i++) {
            double sr = double(kB[i][0]) * v[0] + double(kB[i][1]) * v[1] + double(kB[i][2]) * v[2];
            check_near(got[i], sr + kB[i][3]);
            check_near(got_sr[i], sr);
        }
    }
    Vec same[3] = {src[0], src[1], src[2]};
    PSMTXMultVecArray(kB, same, same, 3);
    for (int k = 0; k < 3; k++)
        CHECK_EQ(same[k].x, out[k].x);

    Vec untouched = {9.0f, 9.0f, 9.0f};
    PSMTXMultVecArray(kB, src, &untouched, 0);
    PSMTXMultVecArraySR(kB, src, &untouched, 0);
    CHECK_EQ(untouched.x, 9.0f);

    const Mtx fused = {{-1.0f, kOnePlus, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
    const Vec v = {1.0f, kOnePlus, 0.0f};
    PSMTXMultVecArray(fused, &v, out, 1);
    PSMTXMultVecArraySR(fused, &v, out_sr, 1);
    CHECK_EQ(static_cast<double>(out[0].x), kSquareLessOne);
    CHECK_EQ(static_cast<double>(out_sr[0].x), kSquareLessOne);
}

TEST_CASE("PSVECDistance measures, and is 0 between equal points") {
    const Vec a = {1.0f, 2.0f, 3.0f};
    const Vec b = {-4.0f, 6.5f, -0.25f};
    double want = std::sqrt(25.0 + 20.25 + 10.5625);
    check_near(PSVECDistance(&a, &b), want);
    CHECK_EQ(PSVECDistance(&a, &a), 0.0f);
    const Vec c = {4.0f, 6.0f, 3.0f};
    check_near(PSVECDistance(&a, &c), 5.0);
}

TEST_CASE("C_MTXPerspective, C_MTXFrustum and C_MTXOrtho give the SDK's projections") {
    const float fov = 60.0f, aspect = 1.5f, n = 0.5f, f = 1000.0f;
    double cot = 1.0 / std::tan(0.5 * fov * static_cast<double>(0.017453293f));
    const double perspective[4][4] = {
        {cot / aspect, 0, 0, 0}, {0, cot, 0, 0}, {0, 0, -n / double(f - n), -(double(f) * n) / (f - n)}, {0, 0, -1, 0}};
    Mtx44 m;
    C_MTXPerspective(m, fov, aspect, n, f);
    check_near(m, perspective);

    const float t = 2.0f, b = -1.0f, l = -3.0f, r = 1.5f;
    const double frustum[4][4] = {{2.0 * n / (r - l), 0, (r + l) / double(r - l), 0},
                                  {0, 2.0 * n / (t - b), (t + b) / double(t - b), 0},
                                  {0, 0, -n / double(f - n), -(double(f) * n) / (f - n)},
                                  {0, 0, -1, 0}};
    C_MTXFrustum(m, t, b, l, r, n, f);
    check_near(m, frustum);

    const double ortho[4][4] = {{2.0 / (r - l), 0, 0, -(r + l) / double(r - l)},
                                {0, 2.0 / (t - b), 0, -(t + b) / double(t - b)},
                                {0, 0, -1.0 / (f - n), -f / double(f - n)},
                                {0, 0, 0, 1}};
    C_MTXOrtho(m, t, b, l, r, n, f);
    check_near(m, ortho);
}

TEST_CASE("C_MTXLookAt looks from the camera at the target") {
    const Vec pos = {3.0f, 4.0f, 10.0f};
    const Vec up = {0.0f, 1.0f, 0.0f};
    const Vec target = {-1.0f, 0.5f, 0.0f};
    double look[3] = {4.0, 3.5, 10.0};
    double len = std::sqrt(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);
    for (double& v : look)
        v /= len;
    // right = up x look, normalized; then up = look x right.
    double right[3] = {1.0 * look[2] - 0.0 * look[1], 0.0 * look[0] - 0.0 * look[2], 0.0 * look[1] - 1.0 * look[0]};
    len = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
    for (double& v : right)
        v /= len;
    double new_up[3] = {look[1] * right[2] - look[2] * right[1], look[2] * right[0] - look[0] * right[2],
                        look[0] * right[1] - look[1] * right[0]};
    const double* rows[3] = {right, new_up, look};
    double want[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            want[i][j] = rows[i][j];
        want[i][3] = -(pos.x * rows[i][0] + pos.y * rows[i][1] + pos.z * rows[i][2]);
    }
    Mtx m;
    C_MTXLookAt(m, &pos, &up, &target);
    check_near(m, want, 16.0);
}

TEST_CASE("C_MTXLightPerspective and C_MTXLightFrustum give the SDK's texture projections") {
    const float fov = 45.0f, aspect = 1.25f, ss = 0.5f, st = -0.5f, ts = 0.5f, tt = 0.5f;
    double cot = 1.0 / std::tan(0.5 * fov * static_cast<double>(0.017453293f));
    const double perspective[3][4] = {{ss * cot / aspect, 0, -ts, 0}, {0, cot * st, -tt, 0}, {0, 0, -1, 0}};
    Mtx m;
    C_MTXLightPerspective(m, fov, aspect, ss, st, ts, tt);
    check_near(m, perspective);

    const float t = 1.0f, b = -2.0f, l = -1.5f, r = 2.5f, n = 0.25f;
    const double frustum[3][4] = {{ss * 2.0 * n / (r - l), 0, ss * (r + l) / double(r - l) - ts, 0},
                                  {0, st * 2.0 * n / (t - b), st * (t + b) / double(t - b) - tt, 0},
                                  {0, 0, -1, 0}};
    C_MTXLightFrustum(m, t, b, l, r, n, ss, st, ts, tt);
    check_near(m, frustum);
}
