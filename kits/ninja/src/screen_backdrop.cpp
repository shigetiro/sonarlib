// SPDX-License-Identifier: GPL-3.0-or-later
// A backdrop's reach past the console's frame (screen_backdrop.hpp): the display's columns in the frame's, through the
// draw's projection at each vertex, and the copies, mirrors and swept edges that fill them, in double where they place
// a column.
#include "screen_backdrop.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace sonar::ninja {

namespace {

// The copies a side, at most: a display 33 frames wide is filled; the columns past it are not.
constexpr int max_copies = 16;

// Twice the signed area of the triangle a, b, c in the eye's x and y.
double area_of(const sl_ninja_screen_vertex& a, const sl_ninja_screen_vertex& b, const sl_ninja_screen_vertex& c) {
    return (double{b.position[0]} - a.position[0]) * (double{c.position[1]} - a.position[1]) -
           (double{b.position[1]} - a.position[1]) * (double{c.position[0]} - a.position[0]);
}

// The copies the display shows a frame's width over each side: first to last, 0 the frame's own.
void copies_of(const Backdrop& b, int& first, int& last) {
    first = static_cast<int>(std::max(std::floor(b.low / b.width), double{-max_copies}));
    last = static_cast<int>(std::min(std::ceil(b.high / b.width) - 1.0, double{max_copies}));
}

} // namespace

Backdrop backdrop_of(uint32_t kind, bool orthographic, const sl_mat44& projection, const sl_viewport& viewport,
                     uint32_t width, double display_reach) {
    Backdrop b;
    Reach reach = Reach::as_drawn;
    switch (kind) {
    case SL_NINJA_SCREEN_BACKDROP_REPEATED: reach = Reach::repeated; break;
    case SL_NINJA_SCREEN_BACKDROP_MIRRORED: reach = Reach::mirrored; break;
    case SL_NINJA_SCREEN_BACKDROP_HELD: reach = Reach::held; break;
    default: return b;
    }
    // GX's x of the type's six values: m[0][0] x + m[0][3] at w 1 orthographic, m[0][0] x + m[0][2] z at w -z not.
    const double xs = projection.m[0][0], xo = orthographic ? projection.m[0][3] : projection.m[0][2];
    const double w = viewport.width, r = display_reach;
    if (!std::isfinite(xs) || !std::isfinite(xo) || xs == 0.0 || !(w > 0.0) || !std::isfinite(w) ||
        !std::isfinite(double{viewport.x}) || width == 0 || !(r > 1.0) || !std::isfinite(r))
        return b;
    b.perspective = !orthographic;
    b.x_scale = xs;
    b.x_offset = xo;
    b.viewport_x = viewport.x;
    b.viewport_width = w;
    b.width = width;
    // The display's columns 0 to r width at the frame's column f - c + r c, and the widened clip x.
    const double c = double{viewport.x} + w / 2.0;
    b.low = std::max(c * (1.0 - r), c - r * w / 2.0);
    b.high = std::min(c + r * (b.width - c), c + r * w / 2.0);
    if (b.low < 0.0 || b.high > b.width)
        b.reach = reach;
    return b;
}

bool backdrop_column(const Backdrop& b, const float position[3], double& column) {
    double x = b.x_scale * position[0];
    if (b.perspective) {
        const double w = -double{position[2]};
        if (!(w > 0.0))
            return false;
        x = (x + b.x_offset * position[2]) / w;
    } else {
        x += b.x_offset;
    }
    column = b.viewport_x + (x + 1.0) / 2.0 * b.viewport_width;
    return std::isfinite(column);
}

float backdrop_eye_x(const Backdrop& b, const float position[3], double column) {
    const double x = 2.0 * (column - b.viewport_x) / b.viewport_width - 1.0;
    if (b.perspective)
        return static_cast<float>((-x * position[2] - b.x_offset * position[2]) / b.x_scale);
    return static_cast<float>((x - b.x_offset) / b.x_scale);
}

uint32_t backdrop_bound(const Backdrop& b, bool lines, uint32_t n) {
    switch (b.reach) {
    case Reach::as_drawn: return 0;
    case Reach::held: return lines ? 0 : n / 3 * 18; // three edges a triangle, six vertices an edge
    case Reach::repeated:
    case Reach::mirrored: break;
    }
    int first = 0, last = 0;
    copies_of(b, first, last);
    const int copies = std::max(last - first + 1 - (first <= 0 && last >= 0 ? 1 : 0), 0);
    return static_cast<uint32_t>(copies) * n;
}

uint32_t backdrop_extend(const Backdrop& b, bool lines, const sl_ninja_screen_vertex* in, uint32_t n,
                         sl_ninja_screen_vertex* out) {
    uint32_t added = 0;
    if (b.reach == Reach::repeated || b.reach == Reach::mirrored) {
        const uint32_t per = lines ? 2 : 3;
        int first = 0, last = 0;
        copies_of(b, first, last);
        for (int k = first; k <= last; ++k) {
            if (k == 0)
                continue;
            const bool mirror = b.reach == Reach::mirrored && (k & 1) != 0;
            const double side = (k + 1) * b.width, over = k * b.width;
            for (uint32_t i = 0; i + per <= n; i += per) {
                // The primitive's columns, and their least and greatest.
                double f[3] = {};
                double lo = std::numeric_limits<double>::infinity(), hi = -lo;
                bool shown = true;
                for (uint32_t j = 0; j < per && shown; ++j) {
                    shown = backdrop_column(b, in[i + j].position, f[j]);
                    lo = std::min(lo, f[j]);
                    hi = std::max(hi, f[j]);
                }
                const double from = mirror ? side - hi : lo + over, to = mirror ? side - lo : hi + over;
                if (!shown || !(to > b.low && from < b.high))
                    continue;
                sl_ninja_screen_vertex* o = out + added;
                for (uint32_t j = 0; j < per; ++j) {
                    o[j] = in[i + j];
                    o[j].position[0] = backdrop_eye_x(b, in[i + j].position, mirror ? side - f[j] : f[j] + over);
                }
                if (mirror && !lines)
                    std::swap(o[1], o[2]);
                added += per;
            }
        }
        return added;
    }
    if (b.reach != Reach::held || lines || n < 3)
        return 0;
    // The draw's leftmost and rightmost columns, and the sides it reaches that the display shows past.
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    for (uint32_t i = 0; i < n; ++i) {
        double f = 0.0;
        if (!backdrop_column(b, in[i].position, f))
            continue;
        lo = std::min(lo, f);
        hi = std::max(hi, f);
    }
    const bool left = lo <= 1.0 && b.low < lo, right = hi >= b.width - 1.0 && b.high > hi;
    if (!left && !right)
        return 0;
    for (uint32_t t = 0; t + 3 <= n; t += 3) {
        const sl_ninja_screen_vertex* v = in + t;
        double f[3] = {};
        if (!backdrop_column(b, v[0].position, f[0]) || !backdrop_column(b, v[1].position, f[1]) ||
            !backdrop_column(b, v[2].position, f[2]))
            continue;
        const double turn = area_of(v[0], v[1], v[2]);
        // The triangle's coordinates' change a column, by its own mapping in its columns and the eye's y:
        // u = u0 + gf (f - f0) + gy (y - y0).
        const double dy1 = double{v[1].position[1]} - v[0].position[1];
        const double dy2 = double{v[2].position[1]} - v[0].position[1];
        const double across = (f[1] - f[0]) * dy2 - (f[2] - f[0]) * dy1;
        if (!(turn != 0.0) || !std::isfinite(turn) || !(across != 0.0) || !std::isfinite(across))
            continue;
        double per_column[2];
        for (int c = 0; c < 2; ++c) {
            const double d1 = double{v[1].uv[c]} - v[0].uv[c], d2 = double{v[2].uv[c]} - v[0].uv[c];
            per_column[c] = (d1 * dy2 - d2 * dy1) / across;
        }
        for (int e = 0; e < 3; ++e) {
            const int ia = e, ic = (e + 1) % 3;
            const sl_ninja_screen_vertex& a = v[ia];
            const sl_ninja_screen_vertex& c = v[ic];
            double to = 0.0, inward = 0.0;
            if (left && f[ia] - lo <= 1.0 && f[ic] - lo <= 1.0) {
                to = b.low;
                inward = 0.5;
            } else if (right && hi - f[ia] <= 1.0 && hi - f[ic] <= 1.0) {
                to = b.high;
                inward = -0.5;
            } else {
                continue;
            }
            if (a.position[1] == c.position[1])
                continue;
            // a, a at the display's side, c there and c, each of its end's coordinates half a column in, so the
            // filter reads the edge's texels alone, whatever the sampler's wrap.
            sl_ninja_screen_vertex q[4] = {a, a, c, c};
            for (int k = 0; k < 4; ++k)
                for (int u = 0; u < 2; ++u)
                    q[k].uv[u] = static_cast<float>(double{q[k].uv[u]} + inward * per_column[u]);
            q[1].position[0] = backdrop_eye_x(b, a.position, to);
            q[2].position[0] = backdrop_eye_x(b, c.position, to);
            static constexpr uint8_t corner[6] = {0, 1, 2, 0, 2, 3};
            sl_ninja_screen_vertex* o = out + added;
            for (int k = 0; k < 6; ++k)
                o[k] = q[corner[k]];
            for (int k = 0; k < 6; k += 3)
                if ((area_of(o[k], o[k + 1], o[k + 2]) > 0.0) != (turn > 0.0))
                    std::swap(o[k + 1], o[k + 2]);
            added += 6;
        }
    }
    return added;
}

} // namespace sonar::ninja
