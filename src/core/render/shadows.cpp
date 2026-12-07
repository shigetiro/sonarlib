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

} // namespace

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

bool clip_eye_rows(const sl_mat44& projection, float (&out)[3][4]) {
    const int rows[3] = {0, 1, 3};
    double a[3][4], inverse[3][3];
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            a[r][k] = projection.m[rows[r]][k];
    if (!invert3(a, inverse))
        return false;
    for (int r = 0; r < 3; ++r) {
        double moved = 0.0;
        for (int k = 0; k < 3; ++k) {
            out[r][k] = static_cast<float>(inverse[r][k]);
            moved += inverse[r][k] * a[k][3];
        }
        out[r][3] = static_cast<float>(-moved);
    }
    return true;
}

double color_luminance(const float (&c)[3]) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; }

namespace {

V3 position(const KeyCandidate& l) { return {l.position[0], l.position[1], l.position[2]}; }

bool rises(const KeyCandidate& l, const KeyReach& reach) {
    const V3 d = position(l) - V3{reach.camera[0], reach.camera[1], reach.camera[2]};
    return d.y >= min_key_rise * length(d);
}

bool candidate(const KeyCandidate& l, const KeyReach& reach) { return far_light(l, reach) && rises(l, reach); }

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
    out.far = far / eye_scale(eye_from_world);
    out.reach = 100.0 * out.far;
    return true;
}

double shadow_throw(const KeyCandidate& key, const KeyReach& reach, bool sky, double (&way)[3]) {
    way[0] = 0.0, way[1] = -2.0, way[2] = 0.0;
    if (sky)
        return sky_penumbra;
    double toward[3], length = 0.0;
    for (int k = 0; k < 3; ++k) {
        toward[k] = static_cast<double>(key.position[k]) - reach.camera[k];
        length += toward[k] * toward[k];
    }
    length = std::sqrt(length);
    // A light at the camera's place has no way: straight down, as from above.
    if (!(length > 0.0) || !std::isfinite(length))
        return 0.0;
    const double rise = std::max(toward[1] / length, min_key_rise);
    for (int k = 0; k < 3; ++k)
        way[k] = -toward[k] / length * 2.0 / rise;
    return 0.0;
}

uint32_t KeyLight::choose(const KeyCandidate* lights, uint32_t count, const KeyReach& reach) {
    uint32_t best = UINT32_MAX, kept = UINT32_MAX, dir_kept = UINT32_MAX;
    double best_lum = 0.0, kept_lum = 0.0, dir_lum = 0.0, level_lum = 0.0;
    double dir_best_dist = 0.05;
    const V3 cam{reach.camera[0], reach.camera[1], reach.camera[2]};
    level_ = UINT32_MAX;
    for (uint32_t i = 0; i < count; ++i) {
        if (!far_light(lights[i], reach))
            continue;
        const double lum = color_luminance(lights[i].color);
        const V3 delta = position(lights[i]) - cam;
        const double len = length(delta);
        const V3 unit = len > 0.0 ? delta * (1.0 / len) : V3{};
        const bool same_id = identity_ != 0 && lights[i].identity == identity_;
        const double dir_dist = has_dir_ ? length(unit - V3{dir_[0], dir_[1], dir_[2]}) : 1.0;
        const bool same_dir = has_dir_ && dir_dist <= dir_best_dist;
        // A light already held as the key stays down to 0.75 * min_key_rise so a light near the threshold does not
        // flicker between directional and sky shadows.
        const bool kept_rises = unit.y >= min_key_rise * 0.75;
        if (!rises(lights[i], reach)) {
            if (same_id && kept == UINT32_MAX && kept_rises) {
                kept = i;
                kept_lum = lum;
            } else if (same_dir && kept_rises) {
                dir_kept = i;
                dir_lum = lum;
                dir_best_dist = dir_dist;
            }
            if (lum > level_lum) {
                level_ = i;
                level_lum = lum;
            }
            continue;
        }
        if (lum > best_lum) {
            best = i;
            best_lum = lum;
        }
        if (same_id && kept == UINT32_MAX) {
            kept = i;
            kept_lum = lum;
        } else if (same_dir) {
            dir_kept = i;
            dir_lum = lum;
            dir_best_dist = dir_dist;
        }
    }
    const uint32_t held = kept != UINT32_MAX ? kept : dir_kept;
    const double held_lum = kept != UINT32_MAX ? kept_lum : dir_lum;
    const uint32_t key = held != UINT32_MAX && !(best_lum > 1.25 * held_lum) ? held : best;
    if (key == UINT32_MAX) {
        identity_ = 0;
        has_dir_ = false;
    } else {
        identity_ = lights[key].identity;
        const V3 delta = position(lights[key]) - cam;
        const double len = length(delta);
        has_dir_ = len > 0.0 && std::isfinite(len);
        if (has_dir_) {
            dir_[0] = delta.x / len;
            dir_[1] = delta.y / len;
            dir_[2] = delta.z / len;
        }
    }
    return key;
}

bool far_light(const KeyCandidate& l, const KeyReach& reach) {
    const V3 d = position(l) - V3{reach.camera[0], reach.camera[1], reach.camera[2]};
    return color_luminance(l.color) > 0.0 && dot(d, d) >= reach.reach * reach.reach;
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
                  uint32_t size, bool depth_clamp, double first, CascadeFit& out) {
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

    // The splits: the mean of the logarithmic and the uniform split, or from a first split within it, the first and
    // then one ratio to the far; each slice begins a tenth of the one before it early, where the two blend.
    const double near = near_f, far = far_f;
    out.count = count;
    for (uint32_t i = 0; i <= count; ++i) {
        const double f = static_cast<double>(i) / count;
        out.splits[i] = i == 0       ? near
                        : i == count ? far
                                     : 0.5 * (near * std::pow(far / near, f) + near + (far - near) * f);
    }
    if (count > 1 && first > 2.0 * near && first < out.splits[1]) {
        for (uint32_t i = 1; i < count; ++i)
            out.splits[i] = first * std::pow(far / first, static_cast<double>(i - 1) / (count - 1));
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
    // Without depth clamping, casters toward the light from a slice are clipped, so its depth reaches further; cap the
    // extension per cascade so near cascades keep crisp depth precision even with far_plane draw distances, while
    // reaching high enough (at least 2500 world units) to enclose overhead roofs, towers, and flying ships without
    // clamping them together at z = 0.
    if (!depth_clamp) {
        const double max_more = 2.0 * out.cascades[count - 1].radius;
        for (uint32_t i = 0; i < count; ++i) {
            const double local_more = std::max(16.0 * out.cascades[i].radius, 2500.0);
            out.cascades[i].depth[0] -= std::min(max_more, local_more);
        }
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

FirstSplit first_split(const sl_mat34& view, const sl_mat44& projection, const FrameCaster* casters, uint32_t count,
                       const FirstSplit& previous) {
    float near_f = 0.0f, far_f = 0.0f;
    if (!depth_range(projection, &near_f, &far_f))
        return {};
    const bool before = previous.split > 0.0 && std::isfinite(previous.split);
    if (!casters || count == 0)
        return before ? previous : FirstSplit{};
    const Affine eye_from_world = affine(view);
    const double scale = eye_scale(eye_from_world);
    const auto& p = projection.m;
    // A sphere's reach in clip x and y: its radius times the length of each row's eye part.
    const double reach_x = std::sqrt(p[0][0] * p[0][0] + p[0][1] * p[0][1] + p[0][2] * p[0][2]);
    const double reach_y = std::sqrt(p[1][0] * p[1][0] + p[1][1] * p[1][1] + p[1][2] * p[1][2]);
    const double reach_w = std::sqrt(p[3][0] * p[3][0] + p[3][1] * p[3][1] + p[3][2] * p[3][2]);
    struct Pick {
        double far_side = INFINITY; // the w of its sphere's far side; INFINITY: none
        double radius = 0.0;
        uint64_t owner = 0;
    };
    Pick held, best;
    double nearest = INFINITY;
    bool centered = false; // the nearest's center is in the view
    for (uint32_t i = 0; i < count; ++i) {
        const FrameCaster& c = casters[i];
        const V3 eye = apply(eye_from_world, V3{c.center[0], c.center[1], c.center[2]});
        const double r = static_cast<double>(c.radius) * scale;
        double clip[4];
        for (int k = 0; k < 4; ++k)
            clip[k] = p[k][0] * eye.x + p[k][1] * eye.y + p[k][2] * eye.z + p[k][3];
        const double w = clip[3];
        if (!(r > 0.0) || !std::isfinite(w) || !std::isfinite(r) || w + r * reach_w <= near_f ||
            std::fabs(clip[0]) - r * reach_x > w + r * reach_w || std::fabs(clip[1]) - r * reach_y > w + r * reach_w)
            continue;
        const bool center = w > near_f && std::fabs(clip[0]) <= w && std::fabs(clip[1]) <= w;
        if (before && center && c.owner != 0 && c.owner == previous.owner)
            held = Pick{w + r * reach_w, c.radius, c.owner};
        // One whose center is in the view before one whose sphere alone reaches into it, as one the camera stands in
        // or passes: fitted to that, the first cascade would hold the space around the camera and little else.
        if (center != centered ? center : w < nearest) {
            nearest = w;
            centered = center;
            best = Pick{w + r * reach_w, c.radius, c.owner};
        }
    }
    if (!std::isfinite(nearest))
        return before ? previous : FirstSplit{};
    // Twice the far side, up to a quarter power of 2; previous's split and radius while within two quarters.
    const auto wanted = [](const Pick& pick) {
        return std::exp2(std::ceil(4.0 * std::log2(2.0 * pick.far_side)) / 4.0);
    };
    const auto within = [&](double split) { return before && std::fabs(std::log2(split / previous.split)) < 0.625; };
    if (std::isfinite(held.far_side) && within(wanted(held)))
        return previous;
    const double split = wanted(best);
    if (within(split))
        return FirstSplit{previous.split, previous.radius, best.owner};
    // Its radius at the nearest quarter power of 2, so a pose's few hundredths do not change it from one pick to the
    // next, nor a change made live from a start's (sonar.video.shadows).
    return FirstSplit{split, std::exp2(std::round(4.0 * std::log2(best.radius)) / 4.0), best.owner};
}

double shadow_penumbra(double radius, bool sky, uint32_t size) {
    if (size == 0)
        return 0.0;
    return sky ? radius * sky_penumbra
               : radius * key_penumbra * static_cast<double>(shadow_map_size(1)) / static_cast<double>(size);
}

double blend_radius(RadiusBlend& blend, double radius, double now, bool cut) {
    const auto shown = [&] {
        if (!(blend.from > 0.0))
            return blend.to;
        const double t = std::clamp((now - blend.start) / first_radius_blend, 0.0, 1.0);
        const double eased = t * t * (3.0 - 2.0 * t);
        return std::exp2(std::log2(blend.from) + (std::log2(blend.to) - std::log2(blend.from)) * eased);
    };
    if (cut || !(blend.to > 0.0) || !(radius > 0.0) || !std::isfinite(radius) || !(now >= blend.start)) {
        blend = RadiusBlend{0.0, radius, now};
        return radius;
    }
    if (radius != blend.to)
        blend = RadiusBlend{shown(), radius, now};
    const double r = shown();
    if (now - blend.start >= first_radius_blend)
        blend.from = 0.0;
    return r;
}

float blend_shade(ShadeBlend& blend, float target, double now, bool cut) {
    const double t_val = std::clamp(static_cast<double>(target), 0.0, 1.0);
    const auto shown = [&] {
        if (!blend.active)
            return blend.to;
        const double t = std::clamp((now - blend.start) / first_radius_blend, 0.0, 1.0);
        const double eased = t * t * (3.0 - 2.0 * t);
        return blend.from + (blend.to - blend.from) * eased;
    };
    if (cut || !blend.valid || !std::isfinite(t_val) || !(now >= blend.start)) {
        blend = ShadeBlend{0.0, t_val, now, false, true};
        return static_cast<float>(t_val);
    }
    if (std::fabs(t_val - blend.to) > 1e-4)
        blend = ShadeBlend{shown(), t_val, now, true, true};
    const double v = shown();
    if (now - blend.start >= first_radius_blend)
        blend.active = false;
    return static_cast<float>(v);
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

ShadowShade shadow_shade(double light, double ambient_sum, uint32_t lit, bool sky, float tuned) {
    const double raw_ambient = lit != 0 ? ambient_sum / lit : 0.0;
    // Even with zero console ambient, indirect sky and ground bounce still illuminate shadowed surfaces.
    const double ambient = !sky ? std::max(raw_ambient, 0.25 * light) : raw_ambient;
    const double share = lit != 0 && light + ambient > 0.0 ? light / (light + ambient) : 0.5;
    ShadowShade out;
    out.prelit = tuned > 0.0f ? tuned : static_cast<float>(sky ? sky_share * (1.0 - share) : share);
    out.ambient = sky ? static_cast<float>(sky_share) : 0.0f;
    return out;
}

void empty_receiver_uniforms(ShadowUniforms& out) { std::memset(&out, 0, sizeof out); }

namespace {

// The Poisson disc's offsets, two to a row.
void fill_disc(float (&disc)[shadow_disc_taps / 2][4]) {
    for (uint32_t k = 0; k < shadow_disc_taps; ++k) {
        disc[k / 2][(k & 1) * 2] = shadow_disc[k][0];
        disc[k / 2][(k & 1) * 2 + 1] = shadow_disc[k][1];
    }
}

} // namespace

void receiver_uniforms(const CascadeFit& fit, const sl_mat34& view, const sl_mat44& projection, uint32_t size,
                       const ShadowShade& shade, ShadowUniforms& out) {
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
        // The filter's radius in the world, at least 1.5 texels; and a point moved along its normal by at least
        // 1.5 texels (matching the minimum filter radius) so a curved surface does not self-shadow at high map sizes.
        const double penumbra = std::max(1.5 * c.texel, shade.penumbra);
        out.radii[i] = static_cast<float>(penumbra / (2.0 * c.half));
        out.texels[i] = static_cast<float>(penumbra * fit.eye_scale);
    }
    // Past the count, the far: a point is past a cascade's end only past the view's far.
    for (uint32_t i = fit.count; i < max_cascades; ++i)
        out.ends[i] = static_cast<float>(fit.splits[fit.count]);
    for (int k = 0; k < 4; ++k)
        out.w_row[k] = projection.m[3][k];
    out.info[0] = static_cast<float>(fit.count);
    out.info[1] = std::clamp(shade.ambient, 0.0f, 1.0f);
    // The sink marks the blocker map drawn.
    out.info[3] = 0.0f;
    fill_disc(out.disc);
    // The eye position of a clip position.
    if (!clip_eye_rows(projection, out.eye))
        return;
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
    out.key[3] = std::clamp(shade.prelit, 0.0f, 1.0f);
}

void ray_receiver_uniforms(const sl_mat34& view, const sl_mat44& projection, const double (&toward)[3], double spread,
                           double lift, double reach, const ShadowShade& shade, RayShadowUniforms& out) {
    std::memset(&out, 0, sizeof out);
    const Affine eye_from_world = affine(view);
    Affine world_from_eye;
    if (!invert(eye_from_world, world_from_eye))
        return;
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            out.world[r][k] = static_cast<float>(world_from_eye.m[r][k]);
    const double scale = eye_scale(eye_from_world);
    out.lift[0] = static_cast<float>(ray_lift_depth);
    out.lift[1] = static_cast<float>(lift * scale);
    out.lift[2] = static_cast<float>(reach);
    out.info[2] = 1.0f; // the added lights' rays, with a key light or none
    const V3 t{toward[0], toward[1], toward[2]};
    const double size = length(t);
    if (!(size > 0.0) || !std::isfinite(size))
        return;
    // Two directions square to the light's, from the world's axis least along it.
    const V3 n = t * (1.0 / size);
    const V3 a0 = cross(std::fabs(n.y) < 0.9 ? V3{0.0, 1.0, 0.0} : V3{1.0, 0.0, 0.0}, n);
    const V3 a = a0 * (1.0 / length(a0)), b = cross(n, a);
    const V3* const rows[3] = {&n, &a, &b};
    float (*const into[3])[4] = {&out.toward, &out.across, &out.up};
    for (int r = 0; r < 3; ++r) {
        const double s = r == 0 ? 1.0 : spread;
        (*into[r])[0] = static_cast<float>(rows[r]->x * s);
        (*into[r])[1] = static_cast<float>(rows[r]->y * s);
        (*into[r])[2] = static_cast<float>(rows[r]->z * s);
    }
    out.info[0] = 1.0f;
    out.info[1] = std::clamp(shade.ambient, 0.0f, 1.0f);
    fill_disc(out.disc);
    if (!clip_eye_rows(projection, out.eye))
        return;
    // Toward the light in eye space, at unit length.
    double e[3] = {};
    for (int r = 0; r < 3; ++r)
        e[r] = eye_from_world.m[r][0] * n.x + eye_from_world.m[r][1] * n.y + eye_from_world.m[r][2] * n.z;
    const double el = std::sqrt(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
    if (!(el > 0.0) || !std::isfinite(el))
        return;
    for (int r = 0; r < 3; ++r)
        out.key[r] = static_cast<float>(e[r] / el);
    out.key[3] = std::clamp(shade.prelit, 0.0f, 1.0f);
}

} // namespace sonar::render
