// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/shadows.hpp"

#include "render/lights.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

struct V3 {
    double x, y, z;
};
V3 operator+(const V3& a, const V3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(const V3& a, const V3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(const V3& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(const V3& a, const V3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
double length(const V3& a) { return std::sqrt(dot(a, a)); }

// An affine matrix in doubles: p' = M * (p, 1).
struct Affine {
    double m[3][4];
};

Affine affine(const sl_mat34& a) {
    Affine out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            out.m[r][c] = a.m[r][c];
    return out;
}

double det3(const double (&m)[3][4]) {
    return m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
           m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
}

// The inverse of a 3x3, its rows those of a, its fourth column ignored; false when it is singular.
bool invert3(const double (&a)[3][4], double (&out)[3][3]) {
    const double det = det3(a);
    if (!(std::fabs(det) > 1e-30) || !std::isfinite(det))
        return false;
    const double k = 1.0 / det;
    out[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) * k;
    out[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * k;
    out[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * k;
    out[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) * k;
    out[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * k;
    out[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * k;
    out[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) * k;
    out[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * k;
    out[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * k;
    return true;
}

bool invert(const Affine& a, Affine& out) {
    double r[3][3];
    if (!invert3(a.m, r))
        return false;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            out.m[i][j] = r[i][j];
        out.m[i][3] = -(r[i][0] * a.m[0][3] + r[i][1] * a.m[1][3] + r[i][2] * a.m[2][3]);
    }
    return true;
}

V3 apply(const Affine& a, const V3& p) {
    return {a.m[0][0] * p.x + a.m[0][1] * p.y + a.m[0][2] * p.z + a.m[0][3],
            a.m[1][0] * p.x + a.m[1][1] * p.y + a.m[1][2] * p.z + a.m[1][3],
            a.m[2][0] * p.x + a.m[2][1] * p.y + a.m[2][2] * p.z + a.m[2][3]};
}

// The inverse of a 4x4 by Gauss-Jordan elimination with partial pivoting; false when it is singular.
bool invert4(const double (&a)[4][4], double (&out)[4][4]) {
    double m[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            m[r][c] = a[r][c];
            m[r][c + 4] = r == c ? 1.0 : 0.0;
        }
    for (int c = 0; c < 4; ++c) {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(m[r][c]) > std::fabs(m[pivot][c]))
                pivot = r;
        if (!(std::fabs(m[pivot][c]) > 1e-300))
            return false;
        if (pivot != c)
            for (int k = 0; k < 8; ++k)
                std::swap(m[c][k], m[pivot][k]);
        const double k = 1.0 / m[c][c];
        for (int j = 0; j < 8; ++j)
            m[c][j] *= k;
        for (int r = 0; r < 4; ++r) {
            if (r == c || m[r][c] == 0.0)
                continue;
            const double f = m[r][c];
            for (int j = 0; j < 8; ++j)
                m[r][j] -= f * m[c][j];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            out[r][c] = m[r][c + 4];
            if (!std::isfinite(out[r][c]))
                return false;
        }
    return true;
}

double luminance(const float (&c)[3]) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

V3 position(const KeyCandidate& l) { return {l.position[0], l.position[1], l.position[2]}; }

bool candidate(const KeyCandidate& l, const KeyReach& reach) {
    const V3 d = position(l) - V3{reach.camera[0], reach.camera[1], reach.camera[2]};
    return luminance(l.color) > 0.0 && dot(d, d) >= reach.reach * reach.reach;
}

// The eye units in a world unit of an eye from world: the cube root of its determinant, 1 within a ten-thousandth,
// so a rigid view's float error as it turns does not change the cascades' sizes.
double eye_scale(const Affine& eye_from_world) {
    const double s = std::cbrt(std::fabs(det3(eye_from_world.m)));
    return std::fabs(s - 1.0) < 1e-4 ? 1.0 : s;
}

// Rounded up to a 128th of its power of two, so the float error of a turning camera's matrix does not move it.
double round_up(double r) {
    int e = 0;
    (void)std::frexp(r, &e);
    const double step = std::ldexp(1.0, e - 7);
    return std::ceil(r / step) * step;
}

} // namespace

const float shadow_disc[shadow_disc_taps][2] = {
    {0.8500f, 0.3521f},   {-0.3521f, 0.8500f}, {-0.8500f, -0.3521f}, {0.3521f, -0.8500f},
    {-0.0042f, -0.0276f}, {0.9170f, -0.3838f}, {-0.3802f, -0.9146f}, {0.3741f, 0.9026f},
    {-0.9102f, 0.3989f},  {-0.5228f, 0.0537f}, {0.3066f, 0.3849f},   {0.4086f, -0.3247f},
    {-0.0582f, -0.5364f}, {-0.1866f, 0.4144f}, {-0.4391f, -0.3488f}, {0.5490f, 0.0573f},
};

uint32_t shadow_cascades(uint32_t level) { return level >= 1 && level <= 3 ? level + 1 : 0; }

uint32_t shadow_map_size(uint32_t level) { return level >= 1 && level <= 3 ? 512u << level : 0; }

bool key_reach(const sl_view_desc& view, KeyReach& out) {
    float near = 0.0f, far = 0.0f;
    Affine world_from_eye;
    const Affine eye_from_world = affine(view.camera.view);
    if (!depth_range(view.camera.projection, &near, &far) || !invert(eye_from_world, world_from_eye))
        return false;
    out.camera[0] = world_from_eye.m[0][3];
    out.camera[1] = world_from_eye.m[1][3];
    out.camera[2] = world_from_eye.m[2][3];
    out.reach = 100.0 * far / eye_scale(eye_from_world);
    return true;
}

uint32_t KeyLight::choose(const KeyCandidate* lights, uint32_t count, const KeyReach& reach) {
    uint32_t best = UINT32_MAX, kept = UINT32_MAX;
    double best_lum = 0.0, kept_lum = 0.0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!candidate(lights[i], reach))
            continue;
        const double lum = luminance(lights[i].color);
        if (lum > best_lum) {
            best = i;
            best_lum = lum;
        }
        if (identity_ && lights[i].identity == identity_ && kept == UINT32_MAX) {
            kept = i;
            kept_lum = lum;
        }
    }
    const uint32_t key = kept != UINT32_MAX && !(best_lum > 1.25 * kept_lum) ? kept : best;
    identity_ = key == UINT32_MAX ? 0 : lights[key].identity;
    return key;
}

bool same_key(const KeyCandidate& light, const KeyCandidate& key, const KeyReach& reach) {
    if (&light == &key)
        return true;
    if (std::memcmp(light.color, key.color, sizeof light.color) != 0 || !candidate(light, reach))
        return false;
    const V3 camera{reach.camera[0], reach.camera[1], reach.camera[2]};
    const V3 a = position(light) - camera, b = position(key) - camera;
    const double la = length(a), lb = length(b);
    return la > 0.0 && lb > 0.0 && length(a * (1.0 / la) - b * (1.0 / lb)) <= 0.01;
}

bool fit_cascades(const sl_mat34& view, const sl_mat44& projection, const double (&toward)[3], uint32_t count,
                  uint32_t size, bool depth_clamp, CascadeFit& out) {
    out = {};
    float near_f = 0.0f, far_f = 0.0f;
    const V3 t{toward[0], toward[1], toward[2]};
    if (count == 0 || count > max_cascades || size < 4 || !depth_range(projection, &near_f, &far_f) ||
        !(std::fabs(length(t) - 1.0) < 1e-3))
        return false;
    // A corner of the view at w, by its x and y from -1 to 1: the eye point whose clip has rows 0, 1 and 3 as given.
    double rows[3][4];
    for (int c = 0; c < 4; ++c) {
        rows[0][c] = projection.m[0][c];
        rows[1][c] = projection.m[1][c];
        rows[2][c] = projection.m[3][c];
    }
    double solve[3][3];
    const Affine eye_from_world = affine(view);
    Affine world_from_eye;
    if (!invert3(rows, solve) || !invert(eye_from_world, world_from_eye))
        return false;
    const auto corner = [&](double x, double y, double w) {
        const double b[3] = {x * w - rows[0][3], y * w - rows[1][3], w - rows[2][3]};
        return V3{solve[0][0] * b[0] + solve[0][1] * b[1] + solve[0][2] * b[2],
                  solve[1][0] * b[0] + solve[1][1] * b[1] + solve[1][2] * b[2],
                  solve[2][0] * b[0] + solve[2][1] * b[1] + solve[2][2] * b[2]};
    };
    const double scale = eye_scale(eye_from_world);
    out.eye_scale = scale;

    // The splits: the mean of the logarithmic and the uniform split; each slice begins a tenth of the one before it
    // early, where the two blend.
    const double near = near_f, far = far_f;
    out.count = count;
    for (uint32_t i = 0; i <= count; ++i) {
        const double f = static_cast<double>(i) / count;
        out.splits[i] = i == 0       ? near
                        : i == count ? far
                                     : 0.5 * (near * std::pow(far / near, f) + near + (far - near) * f);
    }
    for (uint32_t i = 0; i < count; ++i) {
        out.begins[i] = i == 0 ? near : out.splits[i] - 0.1 * (out.splits[i] - out.splits[i - 1]);
    }

    // The light's axes from its direction alone: forward the way its light travels, right across the world axis
    // least along it, and up as a camera's, right across up being back, so the casters keep their winding and their
    // culling.
    const V3 forward = t * (-1.0 / length(t));
    const double ax = std::fabs(forward.x), ay = std::fabs(forward.y), az = std::fabs(forward.z);
    const V3 helper = ax <= ay && ax <= az ? V3{1, 0, 0} : ay <= az ? V3{0, 1, 0} : V3{0, 0, 1};
    V3 right = cross(helper, forward);
    right = right * (1.0 / length(right));
    const V3 up = cross(right, forward);

    for (uint32_t i = 0; i < count; ++i) {
        Cascade& c = out.cascades[i];
        // The slice's bounding sphere in eye space: on the line between its ends' centers, where the farthest
        // corner of each end is as far, or at an end.
        V3 corners[8];
        const double ws[2] = {out.begins[i], out.splits[i + 1]};
        V3 centers[2] = {};
        for (int e = 0; e < 2; ++e)
            for (int k = 0; k < 4; ++k) {
                corners[e * 4 + k] = corner(k & 1 ? 1.0 : -1.0, k & 2 ? 1.0 : -1.0, ws[e]);
                centers[e] = centers[e] + corners[e * 4 + k] * 0.25;
            }
        double reach[2] = {};
        for (int e = 0; e < 2; ++e)
            for (int k = 0; k < 4; ++k)
                reach[e] = std::max(reach[e], length(corners[e * 4 + k] - centers[e]));
        const V3 axis = centers[1] - centers[0];
        const double l2 = dot(axis, axis);
        const double along =
            l2 > 0.0 ? std::clamp((l2 + reach[1] * reach[1] - reach[0] * reach[0]) / (2.0 * l2), 0.0, 1.0) : 0.0;
        const V3 center = centers[0] + axis * along;
        double radius = 0.0;
        for (const V3& k : corners)
            radius = std::max(radius, length(k - center));
        radius = round_up(radius / scale);

        const V3 sphere = apply(world_from_eye, center);
        const double half = radius * size / (size - 2.0);
        const double texel = 2.0 * half / size;
        const double x = dot(sphere, right), y = dot(sphere, up), z = dot(sphere, forward);
        const V3 axes[3] = {right, up, forward};
        for (int a = 0; a < 3; ++a) {
            c.axes[a][0] = axes[a].x;
            c.axes[a][1] = axes[a].y;
            c.axes[a][2] = axes[a].z;
        }
        c.sphere[0] = sphere.x;
        c.sphere[1] = sphere.y;
        c.sphere[2] = sphere.z;
        c.radius = radius;
        c.half = half;
        c.texel = texel;
        c.origin[0] = std::floor(x / texel) * texel;
        c.origin[1] = std::floor(y / texel) * texel;
        c.depth[0] = z - radius;
        c.depth[1] = z + radius;
    }
    // Without depth clamping, casters toward the light from a slice are clipped, so its depth reaches further.
    if (!depth_clamp) {
        const double more = 2.0 * out.cascades[count - 1].radius;
        for (uint32_t i = 0; i < count; ++i)
            out.cascades[i].depth[0] -= more;
    }
    for (uint32_t i = 0; i < count; ++i) {
        Cascade& c = out.cascades[i];
        const double range = c.depth[1] - c.depth[0];
        for (int k = 0; k < 3; ++k) {
            c.clip[0][k] = c.axes[0][k] / c.half;
            c.clip[1][k] = c.axes[1][k] / c.half;
            c.clip[2][k] = c.axes[2][k] / range;
        }
        c.clip[0][3] = -c.origin[0] / c.half;
        c.clip[1][3] = -c.origin[1] / c.half;
        c.clip[2][3] = -c.depth[0] / range;
    }
    return true;
}

bool caster_matrix(const Cascade& cascade, const sl_mat44& clip_from_world, float (&out)[4][4]) {
    double a[4][4], inverse[4][4];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            a[r][c] = clip_from_world.m[r][c];
    if (!invert4(a, inverse))
        return false;
    const double light[4][4] = {{cascade.clip[0][0], cascade.clip[0][1], cascade.clip[0][2], cascade.clip[0][3]},
                                {cascade.clip[1][0], cascade.clip[1][1], cascade.clip[1][2], cascade.clip[1][3]},
                                {cascade.clip[2][0], cascade.clip[2][1], cascade.clip[2][2], cascade.clip[2][3]},
                                {0.0, 0.0, 0.0, 1.0}};
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            double sum = 0.0;
            for (int k = 0; k < 4; ++k)
                sum += light[r][k] * inverse[k][c];
            out[r][c] = static_cast<float>(sum);
        }
    return true;
}

void empty_receiver_uniforms(ShadowUniforms& out) { std::memset(&out, 0, sizeof out); }

void receiver_uniforms(const CascadeFit& fit, const sl_mat34& view, const sl_mat44& projection, uint32_t size,
                       float prelit, ShadowUniforms& out) {
    empty_receiver_uniforms(out);
    const Affine eye_from_world = affine(view);
    Affine world_from_eye;
    if (fit.count == 0 || size == 0 || !invert(eye_from_world, world_from_eye))
        return;
    for (uint32_t i = 0; i < fit.count; ++i) {
        const Cascade& c = fit.cascades[i];
        // The map's u, v and depth from the world: u = (x + 1) / 2, v = (1 - y) / 2.
        double map[3][4];
        for (int k = 0; k < 4; ++k) {
            map[0][k] = 0.5 * c.clip[0][k];
            map[1][k] = -0.5 * c.clip[1][k];
            map[2][k] = c.clip[2][k];
        }
        map[0][3] += 0.5;
        map[1][3] += 0.5;
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 4; ++k) {
                double sum = k == 3 ? map[r][3] : 0.0;
                for (int j = 0; j < 3; ++j)
                    sum += map[r][j] * world_from_eye.m[j][k];
                out.maps[i][r][k] = static_cast<float>(sum);
            }
        out.ends[i] = static_cast<float>(fit.splits[i + 1]);
        // The next cascade's slice begins here (fit_cascades).
        out.blends[i] = static_cast<float>(fit.splits[i + 1] - 0.1 * (fit.splits[i + 1] - fit.splits[i]));
        out.texels[i] = static_cast<float>(c.texel * fit.eye_scale);
    }
    // Past the count, the far: a point is past a cascade's end only past the view's far.
    for (uint32_t i = fit.count; i < max_cascades; ++i)
        out.ends[i] = static_cast<float>(fit.splits[fit.count]);
    for (int k = 0; k < 4; ++k)
        out.w_row[k] = projection.m[3][k];
    out.info[0] = static_cast<float>(fit.count);
    const float radius = 1.5f / static_cast<float>(size);
    for (uint32_t k = 0; k < shadow_disc_taps; ++k) {
        out.disc[k / 2][(k & 1) * 2] = shadow_disc[k][0] * radius;
        out.disc[k / 2][(k & 1) * 2 + 1] = shadow_disc[k][1] * radius;
    }
    // The eye position of a clip position: clip x, y and w are the projection's rows 0, 1 and 3 times (eye, 1), so
    // the eye is the inverse of those rows' 3x3 times (x, y, w) less their fourth column.
    const int rows[3] = {0, 1, 3};
    double a[3][4], inverse[3][3];
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            a[r][k] = projection.m[rows[r]][k];
    if (!invert3(a, inverse))
        return;
    for (int r = 0; r < 3; ++r) {
        double moved = 0.0;
        for (int k = 0; k < 3; ++k) {
            out.eye[r][k] = static_cast<float>(inverse[r][k]);
            moved += inverse[r][k] * a[k][3];
        }
        out.eye[r][3] = static_cast<float>(-moved);
    }
    // Toward the key light: against the way its light travels, turned into eye space, at unit length.
    const double (&forward)[3] = fit.cascades[0].axes[2];
    V3 toward{};
    double* const parts[3] = {&toward.x, &toward.y, &toward.z};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k)
            *parts[r] -= eye_from_world.m[r][k] * forward[k];
    const double scale = length(toward);
    if (!(scale > 0.0) || !std::isfinite(scale))
        return;
    out.key[0] = static_cast<float>(toward.x / scale);
    out.key[1] = static_cast<float>(toward.y / scale);
    out.key[2] = static_cast<float>(toward.z / scale);
    out.key[3] = std::clamp(prelit, 0.0f, 1.0f);
}

} // namespace sonar::render
