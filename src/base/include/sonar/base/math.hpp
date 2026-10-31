// C++ math over the layouts in math.h: vectors, quaternions, affine and 4x4 matrices, and the decomposed transform
// blend that presentation uses between ticks (time-and-interpolation.md, Interpolation). Each type derives from its
// C struct and adds no members, so it has the C layout, and a Mat34 passes to a C function taking `const sl_mat34*`
// as it is. Conventions are the GameCube's: column vectors, p' = M * p, matrices row-major, angles in radians.
// Quaternion products compose like matrices: rotate(a * b, v) == rotate(a, rotate(b, v)).
// Every function here is pure and may be called from any thread.
#ifndef SONAR_BASE_MATH_HPP
#define SONAR_BASE_MATH_HPP

#include <sonar/base/math.h>

#include <cmath>
#include <limits>
#include <type_traits>

namespace sonar {

// ---- Vectors ----------------------------------------------------------------------------------------------------

struct Vec2 : sl_vec2 {
    constexpr Vec2() : sl_vec2{0.0f, 0.0f} {}
    constexpr Vec2(float x_, float y_) : sl_vec2{x_, y_} {}
    constexpr Vec2(const sl_vec2& v) : sl_vec2(v) {}
};

struct Vec3 : sl_vec3 {
    constexpr Vec3() : sl_vec3{0.0f, 0.0f, 0.0f} {}
    constexpr Vec3(float x_, float y_, float z_) : sl_vec3{x_, y_, z_} {}
    constexpr Vec3(const sl_vec3& v) : sl_vec3(v) {}
};

struct Vec4 : sl_vec4 {
    constexpr Vec4() : sl_vec4{0.0f, 0.0f, 0.0f, 0.0f} {}
    constexpr Vec4(float x_, float y_, float z_, float w_) : sl_vec4{x_, y_, z_, w_} {}
    constexpr Vec4(const Vec3& v, float w_) : sl_vec4{v.x, v.y, v.z, w_} {}
    constexpr Vec4(const sl_vec4& v) : sl_vec4(v) {}
    constexpr Vec3 xyz() const { return {x, y, z}; }
};

constexpr Vec2 operator+(const Vec2& a, const Vec2& b) { return {a.x + b.x, a.y + b.y}; }
constexpr Vec2 operator-(const Vec2& a, const Vec2& b) { return {a.x - b.x, a.y - b.y}; }
constexpr Vec2 operator-(const Vec2& a) { return {-a.x, -a.y}; }
constexpr Vec2 operator*(const Vec2& a, const Vec2& b) { return {a.x * b.x, a.y * b.y}; }
constexpr Vec2 operator*(const Vec2& a, float s) { return {a.x * s, a.y * s}; }
constexpr Vec2 operator*(float s, const Vec2& a) { return a * s; }
constexpr Vec2 operator/(const Vec2& a, float s) { return {a.x / s, a.y / s}; }
constexpr bool operator==(const Vec2& a, const Vec2& b) { return a.x == b.x && a.y == b.y; }

constexpr Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator-(const Vec3& a) { return {-a.x, -a.y, -a.z}; }
constexpr Vec3 operator*(const Vec3& a, const Vec3& b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
constexpr Vec3 operator*(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3 operator*(float s, const Vec3& a) { return a * s; }
constexpr Vec3 operator/(const Vec3& a, float s) { return {a.x / s, a.y / s, a.z / s}; }
constexpr bool operator==(const Vec3& a, const Vec3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

constexpr Vec4 operator+(const Vec4& a, const Vec4& b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
constexpr Vec4 operator-(const Vec4& a, const Vec4& b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
constexpr Vec4 operator-(const Vec4& a) { return {-a.x, -a.y, -a.z, -a.w}; }
constexpr Vec4 operator*(const Vec4& a, const Vec4& b) { return {a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; }
constexpr Vec4 operator*(const Vec4& a, float s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }
constexpr Vec4 operator*(float s, const Vec4& a) { return a * s; }
constexpr Vec4 operator/(const Vec4& a, float s) { return {a.x / s, a.y / s, a.z / s, a.w / s}; }
constexpr bool operator==(const Vec4& a, const Vec4& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }

template <class V>
concept MathVector = std::is_same_v<V, Vec2> || std::is_same_v<V, Vec3> || std::is_same_v<V, Vec4>;

template <MathVector V>
constexpr V& operator+=(V& a, const V& b) {
    return a = a + b;
}
template <MathVector V>
constexpr V& operator-=(V& a, const V& b) {
    return a = a - b;
}
template <MathVector V>
constexpr V& operator*=(V& a, float s) {
    return a = a * s;
}
template <MathVector V>
constexpr V& operator/=(V& a, float s) {
    return a = a / s;
}

constexpr float dot(const Vec2& a, const Vec2& b) { return a.x * b.x + a.y * b.y; }
constexpr float dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr float dot(const Vec4& a, const Vec4& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }

constexpr Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

template <MathVector V>
constexpr float length_sq(const V& v) {
    return dot(v, v);
}
template <MathVector V>
inline float length(const V& v) {
    return std::sqrt(dot(v, v));
}

// The unit vector along v, or the zero vector when v is zero (or NaN). A vector so short that its squared length
// underflows is first scaled up exactly by a power of two, so it normalizes as accurately as any other.
template <MathVector V>
inline V normalize(const V& v) {
    const float len_sq = dot(v, v);
    if (len_sq >= std::numeric_limits<float>::min())
        return v / std::sqrt(len_sq);
    const V scaled = v * 0x1p100f;
    const float scaled_sq = dot(scaled, scaled);
    return scaled_sq > 0.0f ? scaled / std::sqrt(scaled_sq) : V{};
}

// Exact at both ends: lerp(a, b, 0) == a and lerp(a, b, 1) == b for finite values.
constexpr float lerp(float a, float b, float t) { return a * (1.0f - t) + b * t; }
template <MathVector V>
constexpr V lerp(const V& a, const V& b, float t) {
    return a * (1.0f - t) + b * t;
}

// ---- Quaternions ------------------------------------------------------------------------------------------------

struct Mat34;

struct Quat : sl_quat {
    constexpr Quat() : sl_quat{0.0f, 0.0f, 0.0f, 1.0f} {}
    constexpr Quat(float x_, float y_, float z_, float w_) : sl_quat{x_, y_, z_, w_} {}
    constexpr Quat(const sl_quat& q) : sl_quat(q) {}

    static constexpr Quat identity() { return {}; }
    // A rotation by `radians` about `axis` (any length); a zero axis gives the identity.
    static Quat from_axis_angle(const Vec3& axis, float radians);
    // The rotation in a Mat34's linear part, which must be a rotation (orthonormal, determinant +1).
    static Quat from_matrix(const Mat34& rotation);

    constexpr Vec3 xyz() const { return {x, y, z}; }
};

constexpr Quat operator+(const Quat& a, const Quat& b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
constexpr Quat operator-(const Quat& a, const Quat& b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
constexpr Quat operator-(const Quat& q) { return {-q.x, -q.y, -q.z, -q.w}; }
constexpr Quat operator*(const Quat& q, float s) { return {q.x * s, q.y * s, q.z * s, q.w * s}; }
constexpr Quat operator*(float s, const Quat& q) { return q * s; }
constexpr bool operator==(const Quat& a, const Quat& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }

// The Hamilton product: the rotation b followed by a.
constexpr Quat operator*(const Quat& a, const Quat& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}

constexpr float dot(const Quat& a, const Quat& b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline float length(const Quat& q) { return std::sqrt(dot(q, q)); }

// The unit quaternion along q, or the identity when q has zero (or NaN) length.
inline Quat normalize(const Quat& q) {
    const float len_sq = dot(q, q);
    return len_sq > 0.0f ? q * (1.0f / std::sqrt(len_sq)) : Quat{};
}

constexpr Quat conjugate(const Quat& q) { return {-q.x, -q.y, -q.z, q.w}; }

// The multiplicative inverse, conjugate(q) / |q|^2; the conjugate already is for unit quaternions. A zero q gives
// the identity.
constexpr Quat inverse(const Quat& q) {
    const float len_sq = dot(q, q);
    return len_sq > 0.0f ? conjugate(q) * (1.0f / len_sq) : Quat{};
}

// Rotates v by the unit quaternion q.
constexpr Vec3 rotate(const Quat& q, const Vec3& v) {
    const Vec3 u = q.xyz();
    const Vec3 t = cross(u, v) * 2.0f;
    return v + t * q.w + cross(u, t);
}

inline Quat Quat::from_axis_angle(const Vec3& axis, float radians) {
    const Vec3 n = normalize(axis);
    if (n == Vec3{})
        return {};
    const float half = radians * 0.5f;
    const float s = std::sin(half);
    return {n.x * s, n.y * s, n.z * s, std::cos(half)};
}

// Normalized linear blend along the shorter arc. Cheaper than slerp, but not constant angular speed.
inline Quat nlerp(const Quat& a, const Quat& b, float t) {
    const Quat b_near = dot(a, b) < 0.0f ? -b : b;
    return normalize(a * (1.0f - t) + b_near * t);
}

// Spherical blend of unit quaternions along the shorter arc, at constant angular speed. Returns a at t = 0 and b
// (or -b, the same rotation) at t = 1. Falls back to nlerp when the two are nearly parallel.
inline Quat slerp(const Quat& a, const Quat& b, float t) {
    float cos_theta = dot(a, b);
    Quat b_near = b;
    if (cos_theta < 0.0f) {
        cos_theta = -cos_theta;
        b_near = -b;
    }
    if (cos_theta > 0.9995f)
        return nlerp(a, b_near, t);
    const float theta = std::acos(cos_theta);
    const float sin_theta = std::sin(theta);
    const float wa = std::sin((1.0f - t) * theta) / sin_theta;
    const float wb = std::sin(t * theta) / sin_theta;
    return a * wa + b_near * wb;
}

// ---- Matrices ---------------------------------------------------------------------------------------------------

// An affine transform. Default-constructed, it is the identity.
struct Mat34 : sl_mat34 {
    constexpr Mat34() : sl_mat34{{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}}} {}
    // Elements in row-major order: m[0][0], m[0][1], ... m[2][3].
    constexpr Mat34(float m00, float m01, float m02, float m03, float m10, float m11, float m12, float m13, float m20,
                    float m21, float m22, float m23)
        : sl_mat34{{{m00, m01, m02, m03}, {m10, m11, m12, m13}, {m20, m21, m22, m23}}} {}
    constexpr Mat34(const sl_mat34& other) : sl_mat34(other) {}

    static constexpr Mat34 identity() { return {}; }
    static constexpr Mat34 from_translation(const Vec3& t) {
        return {1.0f, 0.0f, 0.0f, t.x, 0.0f, 1.0f, 0.0f, t.y, 0.0f, 0.0f, 1.0f, t.z};
    }
    static constexpr Mat34 from_scale(const Vec3& s) {
        return {s.x, 0.0f, 0.0f, 0.0f, 0.0f, s.y, 0.0f, 0.0f, 0.0f, 0.0f, s.z, 0.0f};
    }
    // The rotation matrix of a unit quaternion.
    static constexpr Mat34 from_rotation(const Quat& q) {
        const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
        return {1.0f - 2.0f * (yy + zz), 2.0f * (xy - wz),        2.0f * (xz + wy),        0.0f,
                2.0f * (xy + wz),        1.0f - 2.0f * (xx + zz), 2.0f * (yz - wx),        0.0f,
                2.0f * (xz - wy),        2.0f * (yz + wx),        1.0f - 2.0f * (xx + yy), 0.0f};
    }
    static Mat34 from_axis_angle(const Vec3& axis, float radians) {
        return from_rotation(Quat::from_axis_angle(axis, radians));
    }

    // Column c: 0-2 are the images of the x, y and z axes, 3 is the translation.
    constexpr Vec3 column(int c) const { return {m[0][c], m[1][c], m[2][c]}; }
    constexpr void set_column(int c, const Vec3& v) {
        m[0][c] = v.x;
        m[1][c] = v.y;
        m[2][c] = v.z;
    }
    constexpr Vec4 row(int r) const { return {m[r][0], m[r][1], m[r][2], m[r][3]}; }
};

// Default-constructed, the identity.
struct Mat44 : sl_mat44 {
    constexpr Mat44()
        : sl_mat44{{{1.0f, 0.0f, 0.0f, 0.0f},
                    {0.0f, 1.0f, 0.0f, 0.0f},
                    {0.0f, 0.0f, 1.0f, 0.0f},
                    {0.0f, 0.0f, 0.0f, 1.0f}}} {}
    // Elements in row-major order.
    constexpr Mat44(float m00, float m01, float m02, float m03, float m10, float m11, float m12, float m13, float m20,
                    float m21, float m22, float m23, float m30, float m31, float m32, float m33)
        : sl_mat44{{{m00, m01, m02, m03}, {m10, m11, m12, m13}, {m20, m21, m22, m23}, {m30, m31, m32, m33}}} {}
    constexpr Mat44(const sl_mat44& other) : sl_mat44(other) {}

    static constexpr Mat44 identity() { return {}; }
    static constexpr Mat44 from_translation(const Vec3& t);
    static constexpr Mat44 from_scale(const Vec3& s);
    static constexpr Mat44 from_rotation(const Quat& q);

    constexpr Vec4 column(int c) const { return {m[0][c], m[1][c], m[2][c], m[3][c]}; }
    constexpr Vec4 row(int r) const { return {m[r][0], m[r][1], m[r][2], m[r][3]}; }
};

static_assert(sizeof(Vec2) == sizeof(sl_vec2) && alignof(Vec2) == alignof(sl_vec2));
static_assert(sizeof(Vec3) == sizeof(sl_vec3) && alignof(Vec3) == alignof(sl_vec3));
static_assert(sizeof(Vec4) == sizeof(sl_vec4) && alignof(Vec4) == alignof(sl_vec4));
static_assert(sizeof(Quat) == sizeof(sl_quat) && alignof(Quat) == alignof(sl_quat));
static_assert(sizeof(Mat34) == sizeof(sl_mat34) && alignof(Mat34) == alignof(sl_mat34));
static_assert(sizeof(Mat44) == sizeof(sl_mat44) && alignof(Mat44) == alignof(sl_mat44));
static_assert(sizeof(sl_mat34) == 12 * sizeof(float) && sizeof(sl_mat44) == 16 * sizeof(float));
static_assert(std::is_standard_layout_v<Vec2> && std::is_trivially_copyable_v<Vec2>);
static_assert(std::is_standard_layout_v<Vec3> && std::is_trivially_copyable_v<Vec3>);
static_assert(std::is_standard_layout_v<Vec4> && std::is_trivially_copyable_v<Vec4>);
static_assert(std::is_standard_layout_v<Quat> && std::is_trivially_copyable_v<Quat>);
static_assert(std::is_standard_layout_v<Mat34> && std::is_trivially_copyable_v<Mat34>);
static_assert(std::is_standard_layout_v<Mat44> && std::is_trivially_copyable_v<Mat44>);

constexpr bool operator==(const Mat34& a, const Mat34& b) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            if (a.m[r][c] != b.m[r][c])
                return false;
    return true;
}

constexpr bool operator==(const Mat44& a, const Mat44& b) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            if (a.m[r][c] != b.m[r][c])
                return false;
    return true;
}

// a * b applies b first, as a 4x4 product with the implicit bottom row (0, 0, 0, 1).
constexpr Mat34 operator*(const Mat34& a, const Mat34& b) {
    Mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        r.m[i][3] += a.m[i][3];
    }
    return r;
}

constexpr Mat44 operator*(const Mat44& a, const Mat44& b) {
    Mat44 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

// a * b applies b first, with b's implicit bottom row (0, 0, 0, 1): a projection after an affine transform.
constexpr Mat44 operator*(const Mat44& a, const Mat34& b) {
    Mat44 r;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        r.m[i][3] += a.m[i][3];
    }
    return r;
}

// M * (p, 1): moves by the translation.
constexpr Vec3 transform_point(const Mat34& a, const Vec3& p) {
    return {a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z + a.m[0][3],
            a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z + a.m[1][3],
            a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z + a.m[2][3]};
}

// M * (v, 0): directions and offsets, which the translation does not move.
constexpr Vec3 transform_vector(const Mat34& a, const Vec3& v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z, a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}

constexpr Vec4 transform(const Mat44& a, const Vec4& v) {
    return {dot(a.row(0), v), dot(a.row(1), v), dot(a.row(2), v), dot(a.row(3), v)};
}

// M * (p, 1), divided by the resulting w unless w is zero.
constexpr Vec3 transform_point(const Mat44& a, const Vec3& p) {
    const Vec4 h = transform(a, Vec4{p, 1.0f});
    return h.w != 0.0f ? h.xyz() / h.w : h.xyz();
}

// The upper 3x3 times v.
constexpr Vec3 transform_vector(const Mat44& a, const Vec3& v) {
    return {a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z, a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
            a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z};
}

// The Mat34 as a 4x4 with bottom row (0, 0, 0, 1).
constexpr Mat44 to_mat44(const Mat34& a) {
    return {a.m[0][0], a.m[0][1], a.m[0][2], a.m[0][3], a.m[1][0], a.m[1][1], a.m[1][2], a.m[1][3],
            a.m[2][0], a.m[2][1], a.m[2][2], a.m[2][3], 0.0f,      0.0f,      0.0f,      1.0f};
}

// The top three rows; the bottom row is dropped, so this is exact only for affine matrices.
constexpr Mat34 to_mat34(const Mat44& a) {
    return {a.m[0][0], a.m[0][1], a.m[0][2], a.m[0][3], a.m[1][0], a.m[1][1],
            a.m[1][2], a.m[1][3], a.m[2][0], a.m[2][1], a.m[2][2], a.m[2][3]};
}

constexpr Mat44 Mat44::from_translation(const Vec3& t) { return to_mat44(Mat34::from_translation(t)); }
constexpr Mat44 Mat44::from_scale(const Vec3& s) { return to_mat44(Mat34::from_scale(s)); }
constexpr Mat44 Mat44::from_rotation(const Quat& q) { return to_mat44(Mat34::from_rotation(q)); }

constexpr Mat44 transpose(const Mat44& a) {
    Mat44 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[j][i];
    return r;
}

// Inverts any invertible 4x4. Returns false, leaving `out` unchanged, when the determinant is zero.
[[nodiscard]] SL_API bool inverse(const Mat44& a, Mat44& out);

// Inverts an affine transform through its 3x3 part; handles scale and shear. Returns false, leaving `out`
// unchanged, when the linear part's determinant is zero.
[[nodiscard]] SL_API bool inverse_affine(const Mat34& a, Mat34& out);

// The inverse of a rotation plus translation (no scale): the transposed rotation and the rotated, negated
// translation. The cheap inverse for camera and rigid-body matrices.
constexpr Mat34 inverse_rigid(const Mat34& a) {
    Mat34 r{a.m[0][0], a.m[1][0], a.m[2][0], 0.0f,      a.m[0][1], a.m[1][1],
            a.m[2][1], 0.0f,      a.m[0][2], a.m[1][2], a.m[2][2], 0.0f};
    r.set_column(3, -transform_vector(r, a.column(3)));
    return r;
}

// Quat::from_matrix by Shepherd's method: the largest of w, x, y, z is taken from the diagonal, the others from
// off-diagonal sums, so no branch divides by a small number.
inline Quat Quat::from_matrix(const Mat34& rotation) {
    const auto& r = rotation.m;
    const float trace = r[0][0] + r[1][1] + r[2][2];
    Quat q;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(r[2][1] - r[1][2]) / s, (r[0][2] - r[2][0]) / s, (r[1][0] - r[0][1]) / s, 0.25f * s};
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const float s = std::sqrt(1.0f + r[0][0] - r[1][1] - r[2][2]) * 2.0f;
        q = {0.25f * s, (r[0][1] + r[1][0]) / s, (r[0][2] + r[2][0]) / s, (r[2][1] - r[1][2]) / s};
    } else if (r[1][1] > r[2][2]) {
        const float s = std::sqrt(1.0f + r[1][1] - r[0][0] - r[2][2]) * 2.0f;
        q = {(r[0][1] + r[1][0]) / s, 0.25f * s, (r[1][2] + r[2][1]) / s, (r[0][2] - r[2][0]) / s};
    } else {
        const float s = std::sqrt(1.0f + r[2][2] - r[0][0] - r[1][1]) * 2.0f;
        q = {(r[0][2] + r[2][0]) / s, (r[1][2] + r[2][1]) / s, 0.25f * s, (r[1][0] - r[0][1]) / s};
    }
    return normalize(q);
}

// ---- Decomposed transforms --------------------------------------------------------------------------------------

// An affine transform as translation, rotation and per-axis scale: M = T * R * S.
struct Trs {
    Vec3 translation;
    Quat rotation;
    Vec3 scale{1.0f, 1.0f, 1.0f};
};

constexpr Mat34 compose(const Trs& trs) {
    Mat34 r = Mat34::from_rotation(trs.rotation);
    const float s[3] = {trs.scale.x, trs.scale.y, trs.scale.z};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] *= s[j];
    r.set_column(3, trs.translation);
    return r;
}

// Splits an affine transform so that compose(decompose(m)) reproduces m up to rounding when m has no shear.
// - Scale is the length of each axis column. A mirroring transform (negative determinant) gets a negative x scale.
// - Shear is not representable: the rotation comes from the normalized axis columns as they are.
// - A zero-length axis keeps scale 0; its rotation axis is rebuilt from the others, so blending still works while
//   an object is scaled to nothing.
SL_API Trs decompose(const Mat34& m);

// Blends two transforms for presentation between ticks: translation and scale are lerped and rotation slerped
// along the shorter arc, which avoids the flattening a per-element matrix lerp shows under large rotations.
// t <= 0 returns a and t >= 1 returns b exactly, so alpha 1 is bit-identical to the uninterpolated frame.
SL_API Mat34 interpolate(const Mat34& a, const Mat34& b, float t);

} // namespace sonar

#endif
