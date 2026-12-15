// SPDX-License-Identifier: GPL-3.0-or-later
// The screen's draws (ninja/screen.h): a game's 2D, as it hands GX its vertices, recorded as core's views and frame
// meshes. Each draw's vertices are transformed by the state's position matrix, and a draw over the scene in the scene's
// eye space by the scene view matrix's inverse as well, under that camera, and expanded to triangles or lines into
// the open run; a run is recorded when a draw of another view, material, texture, sampler, kind or marks closes it,
// under the last recorded view when it is the run's. A view's id is its kind's, with its order among the frame's views
// of that kind. Materials are the GX state as a Ginja key of one stage, through the
// draw object's cache (draw.hpp), so the screen and the models map GX's pixel state alike (pixel.cpp). The game's 3D
// (sl_ninja_screen_draw_world) is a frame mesh a draw, in the port's scene view, its vertices in the view's world and
// its wide lines widened into quads as GX widens them. A backdrop's draw adds what fills the display's columns past the
// frame's sides (screen_backdrop.hpp) after its own.
#include "draw.hpp"
#include "screen_backdrop.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>
#include <sonar/fmt/gx/material.h>
#include <sonar/fmt/gx/projection.h>
#include <sonar/kit/ninja/screen.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using sonar::ninja::GinjaKey;
using sonar::ninja::Gx;

// GXBegin's count is 16 bits; a run holds three a triangle of a strip that long.
constexpr uint32_t max_vertices = 65535;
#if defined(SL_PLATFORM_CONSOLE)
// Bound a single 2D run's scratch vector to ~24 KiB on low-RAM consoles so large text walls split across runs instead
// of triggering large contiguous C-heap realloc spikes.
constexpr uint32_t max_run = 1020;
#else
constexpr uint32_t max_run = 3 * 65536;
#endif

// The views' ids (screen.h): the owner, "njscreen", and the kinds a frame gives ids.
constexpr uint64_t view_owner = 0x6e6a73637265656eull;
// The unordered runs' ids (run_id): the owner, "njunordr", with the frame's count.
constexpr uint64_t unordered_owner = 0x6e6a756e6f726472ull;
constexpr uint32_t max_view_kinds = 16;

bool same_view(const sl_view_desc& a, const sl_view_desc& b) {
    return std::memcmp(&a.camera, &b.camera, sizeof a.camera) == 0 &&
           std::memcmp(&a.viewport, &b.viewport, sizeof a.viewport) == 0 &&
           std::memcmp(&a.scissor, &b.scissor, sizeof a.scissor) == 0 && a.flags == b.flags && a.anchor == b.anchor &&
           a.ui_scale == b.ui_scale && a.ui_offset_x == b.ui_offset_x && a.ui_offset_y == b.ui_offset_y &&
           std::memcmp(&a.tile, &b.tile, sizeof a.tile) == 0;
}

bool same_binding(const sl_texture_binding& a, const sl_texture_binding& b) {
    return a.texture.id == b.texture.id && std::memcmp(&a.sampler, &b.sampler, sizeof a.sampler) == 0;
}

// An anchor core takes: a column of the four, and the top or bottom row or neither.
bool anchor_taken(uint32_t anchor) {
    constexpr uint32_t rows = SL_ANCHOR_TOP | SL_ANCHOR_BOTTOM;
    return (anchor & 0xFu) <= SL_ANCHOR_STRETCH && !(anchor & ~(0xFu | rows)) && (anchor & rows) != rows;
}

// The fields GX takes, each in its range, and the marks.
bool valid(const sl_ninja_screen_state& s) {
    return s.orthographic <= 1 && s.blend_mode <= SL_GX_BM_SUBTRACT && s.blend_source <= 7 &&
           s.blend_destination <= 7 && s.logic_op <= 15 && s.depth_test <= 1 && s.depth_compare <= SL_GX_ALWAYS &&
           s.depth_write <= 1 && s.early_depth <= 1 && s.cull <= SL_GX_CULL_ALL && s.alpha_compare[0] <= SL_GX_ALWAYS &&
           s.alpha_compare[1] <= SL_GX_ALWAYS && s.alpha_op <= SL_GX_AOP_XNOR && anchor_taken(s.anchor) &&
           s.kind <= SL_NINJA_SCREEN_BACKDROP_BLENDED && s.text <= 1 && s.unordered <= 1 &&
           sonar::ninja::valid_swap(s.swapped, s.ras_swap, s.texture_swap) && s.tev_mode <= SL_NINJA_TEV_PASSCLR &&
           (s.ui_scale == 0 || (s.ui_scale >= 50 && s.ui_scale <= 150));
}

// Whether the state's stage reads its texture: it has one and its mode is not GX_PASSCLR.
bool reads_texture(const sl_ninja_screen_state& s) { return s.texture.id != 0 && s.tev_mode != SL_NINJA_TEV_PASSCLR; }

// The primitive by its bits: C can pass any value, and a C++ load of one past the enum's six is undefined.
uint32_t primitive_of(const sl_ninja_screen_primitive& p) {
    uint32_t value = 0;
    static_assert(sizeof value == sizeof p, "a primitive is a uint32_t's size");
    std::memcpy(&value, &p, sizeof value);
    return value;
}

// Whether the primitive takes count vertices: a list whole primitives of them, a strip or fan any count.
bool takes(uint32_t primitive, uint32_t count) {
    switch (primitive) {
    case SL_NINJA_SCREEN_QUADS: return count != 0 && count % 4 == 0;
    case SL_NINJA_SCREEN_TRIANGLES: return count != 0 && count % 3 == 0;
    case SL_NINJA_SCREEN_TRIANGLE_STRIP:
    case SL_NINJA_SCREEN_TRIANGLE_FAN:
    case SL_NINJA_SCREEN_LINE_STRIP: return true;
    case SL_NINJA_SCREEN_LINES: return count != 0 && count % 2 == 0;
    default: return false;
    }
}

// Whether count vertices the primitive takes make a primitive: a strip or fan of fewer than three, or a line strip of
// fewer than two, makes none on GX, which draws nothing for it.
bool makes_one(uint32_t primitive, uint32_t count) {
    switch (primitive) {
    case SL_NINJA_SCREEN_TRIANGLE_STRIP:
    case SL_NINJA_SCREEN_TRIANGLE_FAN: return count >= 3;
    case SL_NINJA_SCREEN_LINE_STRIP: return count >= 2;
    default: return true;
    }
}

bool is_lines(uint32_t primitive) {
    return primitive == SL_NINJA_SCREEN_LINES || primitive == SL_NINJA_SCREEN_LINE_STRIP;
}

// A draw class's bits, as primitive_of reads a primitive's.
uint32_t class_of(const sl_draw_class& c) {
    uint32_t value = 0;
    static_assert(sizeof value == sizeof c, "a draw class is a uint32_t's size");
    std::memcpy(&value, &c, sizeof value);
    return value;
}

// The segments count vertices of a line primitive make.
uint32_t segments_of(uint32_t primitive, uint32_t count) {
    return primitive == SL_NINJA_SCREEN_LINE_STRIP ? count - 1 : count / 2;
}

// The vertices count of primitive expand to, as triangles or lines.
uint32_t expanded(uint32_t primitive, uint32_t count) {
    switch (primitive) {
    case SL_NINJA_SCREEN_QUADS: return count / 4 * 6;
    case SL_NINJA_SCREEN_TRIANGLE_STRIP:
    case SL_NINJA_SCREEN_TRIANGLE_FAN: return (count - 2) * 3;
    case SL_NINJA_SCREEN_LINE_STRIP: return (count - 1) * 2;
    default: return count;
    }
}

// The index of the vertex the expansion's vertex i takes.
uint32_t source_of(uint32_t primitive, uint32_t i) {
    switch (primitive) {
    case SL_NINJA_SCREEN_QUADS: {
        static constexpr uint8_t corner[6] = {0, 1, 2, 0, 2, 3};
        return i / 6 * 4 + corner[i % 6];
    }
    case SL_NINJA_SCREEN_TRIANGLE_STRIP: { // an odd triangle turned: i + 1, i, i + 2
        const uint32_t t = i / 3, k = i % 3;
        if (t % 2 == 1 && k < 2)
            return t + (1 - k);
        return t + k;
    }
    case SL_NINJA_SCREEN_TRIANGLE_FAN: {
        const uint32_t t = i / 3, k = i % 3;
        return k == 0 ? 0 : t + k;
    }
    case SL_NINJA_SCREEN_LINE_STRIP: return (i + 1) / 2;
    default: return i;
    }
}

// GXSetProjection's six values of its type, with GX's row 3 added to row 2 for core's depth (formats/gx).
sl_mat44 core_projection(const sl_ninja_screen_state& s) {
    sl_mat44 c{};
    sl_gx_projection_to_core(s.projection.m, s.orthographic, &c);
    return c;
}

// p * (v, 1) in double, the four rows of a projection.
void project(const sl_mat44& p, const float v[3], double out[4]) {
    for (int r = 0; r < 4; ++r)
        out[r] = double{p.m[r][0]} * v[0] + double{p.m[r][1]} * v[1] + double{p.m[r][2]} * v[2] + double{p.m[r][3]};
}

// The vertex t of the way from a to b: its position, color and coordinate.
sl_ninja_screen_vertex between(const sl_ninja_screen_vertex& a, const sl_ninja_screen_vertex& b, double t) {
    sl_ninja_screen_vertex o = a;
    for (int i = 0; i < 3; ++i)
        o.position[i] = static_cast<float>(a.position[i] + (double{b.position[i]} - a.position[i]) * t);
    for (int i = 0; i < 4; ++i)
        o.color[i] = static_cast<uint8_t>(a.color[i] + (static_cast<double>(b.color[i]) - a.color[i]) * t + 0.5);
    for (int i = 0; i < 2; ++i)
        o.uv[i] = static_cast<float>(a.uv[i] + (double{b.uv[i]} - a.uv[i]) * t);
    return o;
}

// A wide line's segment from a to b, their positions in the eye's space, as GX widens it (screen.h): through the
// projection c and the viewport's size, half the width, half_width pixels, on each side across the segment's longer
// axis on the screen, at each end the eye's offset that moves it that far. Six vertices into out, the triangles a - o,
// a + o, b + o and a - o, b + o, b - o; cut at the near plane, where core's depth is 0, and six at a when wholly
// nearer or when the projection cannot place it.
void widen(const sl_mat44& c, const sl_viewport& viewport, double half_width, sl_ninja_screen_vertex a,
           sl_ninja_screen_vertex b, sl_ninja_screen_vertex* out) {
    const sl_ninja_screen_vertex unplaced = a;
    const auto none = [&] {
        for (int i = 0; i < 6; ++i)
            out[i] = unplaced;
    };
    double ca[4], cb[4];
    project(c, a.position, ca);
    project(c, b.position, cb);
    if (ca[2] < 0.0 && cb[2] < 0.0)
        return none();
    if (ca[2] < 0.0) {
        a = between(a, b, ca[2] / (ca[2] - cb[2]));
        project(c, a.position, ca);
    } else if (cb[2] < 0.0) {
        b = between(b, a, cb[2] / (cb[2] - ca[2]));
        project(c, b.position, cb);
    }
    if (!(ca[3] > 0.0) || !(cb[3] > 0.0))
        return none();
    const double dx = (ca[0] / ca[3] - cb[0] / cb[3]) * viewport.width;
    const double dy = (ca[1] / ca[3] - cb[1] / cb[3]) * viewport.height;
    // Up and down for a segment wider than it is tall: the eye's y offset d moves the clip's y by c[1][1] d and its w
    // not, so the screen's by c[1][1] d / w of half the viewport; left and right otherwise.
    const bool across_y = (dx < 0.0 ? -dx : dx) >= (dy < 0.0 ? -dy : dy);
    const int axis = across_y ? 1 : 0;
    const double scale = double{c.m[axis][axis]} * (across_y ? viewport.height : viewport.width);
    if (scale == 0.0)
        return none();
    const double oa = 2.0 * half_width * ca[3] / scale, ob = 2.0 * half_width * cb[3] / scale;
    sl_ninja_screen_vertex q[4] = {a, a, b, b};
    q[0].position[axis] = static_cast<float>(a.position[axis] - oa);
    q[1].position[axis] = static_cast<float>(a.position[axis] + oa);
    q[2].position[axis] = static_cast<float>(b.position[axis] + ob);
    q[3].position[axis] = static_cast<float>(b.position[axis] - ob);
    static constexpr uint8_t corner[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; ++i)
        out[i] = q[corner[i]];
}

// How a draw is placed (screen.h): a fill, the game's 2D by its anchor, over the scene, the game's 2D at a point of
// the scene, or a backdrop.
enum class Place : uint8_t { fill, game_2d, over_scene, in_scene, backdrop };

// Whether the state's kind is a backdrop's, which the fill rule does not take.
bool is_backdrop(const sl_ninja_screen_state& s) { return s.kind >= SL_NINJA_SCREEN_BACKDROP; }

Place place_of(const sl_ninja_screen_state& s, bool fills) {
    if (fills)
        return Place::fill;
    if (is_backdrop(s))
        return Place::backdrop;
    switch (s.kind) {
    case SL_NINJA_SCREEN_OVER_SCENE: return Place::over_scene;
    case SL_NINJA_SCREEN_IN_SCENE: return Place::in_scene;
    default: return Place::game_2d;
    }
}

// The view's anchor and flags, and its draws' anchor: the game's 2D SL_VIEW_2D, and SL_VIEW_EDGES as well for the
// edges' kind, unless stretched; a draw over the scene SL_VIEW_OVER_SCENE, drawn over the finished scene; the game's
// 2D at a point of the scene and a backdrop a stretched SL_VIEW_2D, its draws centered.
struct Placed {
    sl_anchor view;
    uint32_t flags;
    sl_anchor draws;
};

Placed placed(const sl_ninja_screen_state& s, Place place) {
    const sl_anchor mark = static_cast<sl_anchor>(s.anchor);
    switch (place) {
    case Place::fill: return {SL_ANCHOR_STRETCH, 0u, SL_ANCHOR_STRETCH};
    case Place::over_scene: return {SL_ANCHOR_STRETCH, SL_VIEW_OVER_SCENE, mark};
    case Place::in_scene:
    case Place::backdrop: return {SL_ANCHOR_STRETCH, SL_VIEW_2D, SL_ANCHOR_CENTER};
    case Place::game_2d: break;
    }
    if ((s.anchor & 0xFu) == SL_ANCHOR_STRETCH)
        return {mark, 0u, SL_ANCHOR_STRETCH};
    return {mark, s.kind == SL_NINJA_SCREEN_EDGES ? SL_VIEW_2D | SL_VIEW_EDGES : SL_VIEW_2D, SL_ANCHOR_CENTER};
}

// Whether the draw is placed in the scene's eye space (screen.h, scene_view): a draw over the scene that gives the
// scene's view matrix.
bool in_scene_space(const sl_ninja_screen_state& s, const Placed& placed) {
    return (placed.flags & SL_VIEW_OVER_SCENE) && s.scene_view;
}

// The state's view, placed. The scissor box offset moves both the viewport and the scissor; GX keeps it even. A draw
// in the scene's eye space takes the scene's camera.
sl_view_desc view_of(const sl_ninja_screen_state& s, const Placed& placed, const sl_mat44& proj) {
    const float ox = static_cast<float>(s.scissor_offset_x & ~1), oy = static_cast<float>(s.scissor_offset_y & ~1);
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.view = in_scene_space(s, placed) ? *s.scene_view : sl_mat34_identity();
    d.camera.projection = proj;
    d.viewport = s.viewport;
    d.viewport.x -= ox;
    d.viewport.y -= oy;
    d.scissor = s.scissor;
    d.scissor.x -= s.scissor_offset_x & ~1;
    d.scissor.y -= s.scissor_offset_y & ~1;
    d.flags = placed.flags;
    d.anchor = placed.view;
    // The seam's own UI scale, offset and tile, for a placed view of the game's 2D alone.
    if ((placed.flags & SL_VIEW_2D) && (placed.view & 0xFu) != SL_ANCHOR_STRETCH) {
        d.ui_scale = s.ui_scale;
        d.ui_offset_x = s.ui_offset_x;
        d.ui_offset_y = s.ui_offset_y;
        d.tile = s.tile;
    }
    return d;
}

// A draw's scale about its point of the scene (screen.h, SL_NINJA_SCREEN_IN_SCENE): a vertex at the eye's x and z
// is drawn at keep * x + (1 - keep) * (x0 + xz * z), the eye's x the projection puts on the point's column at that
// depth, and y alike, so on the screen it stands keep of its distance from the point. Off, the vertices are the game's.
struct About {
    bool on = false;
    double keep = 1.0;
    double x0 = 0.0, xz = 0.0, y0 = 0.0, yz = 0.0;
};

// The scale about s's point at percent, the point held within the display, reach of the viewport's clip x over w each
// side and its rows. Off at 100 and for a projection that puts no x or no y on the screen.
About about_of(const sl_ninja_screen_state& s, uint32_t percent, double reach) {
    About a;
    const sl_mat44& p = s.projection;
    const double sx = p.m[0][0], sy = p.m[1][1];
    if (percent == 100 || !std::isfinite(sx) || !std::isfinite(sy) || sx == 0.0 || sy == 0.0)
        return a;
    // The point in clip x and y over w, through the viewport as GXProject gave it; the middle where not finite.
    double px = std::isfinite(s.point[0])
                    ? 2.0 * (double{s.point[0]} - double{s.viewport.x}) / double{s.viewport.width} - 1.0
                    : 0.0;
    double py = std::isfinite(s.point[1])
                    ? 1.0 - 2.0 * (double{s.point[1]} - double{s.viewport.y}) / double{s.viewport.height}
                    : 0.0;
    px = std::clamp(px, -reach, reach);
    py = std::clamp(py, -1.0, 1.0);
    a.on = true;
    a.keep = percent / 100.0;
    // GX's projections (screen.h): an orthographic one's x is m[0][0] x + m[0][3] at w 1, a perspective one's
    // m[0][0] x + m[0][2] z at w -z.
    if (s.orthographic) {
        a.x0 = (px - double{p.m[0][3]}) / sx;
        a.y0 = (py - double{p.m[1][3]}) / sy;
    } else {
        a.xz = -(px + double{p.m[0][2]}) / sx;
        a.yz = -(py + double{p.m[1][2]}) / sy;
    }
    return a;
}

bool is_identity(const sl_mat34& m) {
    return m.m[0][0] == 1.0f && m.m[0][1] == 0.0f && m.m[0][2] == 0.0f && m.m[0][3] == 0.0f && m.m[1][0] == 0.0f &&
           m.m[1][1] == 1.0f && m.m[1][2] == 0.0f && m.m[1][3] == 0.0f && m.m[2][0] == 0.0f && m.m[2][1] == 0.0f &&
           m.m[2][2] == 1.0f && m.m[2][3] == 0.0f;
}

// Fast single-precision interior check for corner 0 of a 4-vertex quad: float32 projection error at console
// resolutions is < 1e-4 px, so a 1 px margin inside [0.5, dim - 0.5] proves corner 0 cannot sit on or outside the
// frame boundary and therefore the quad cannot satisfy fills_frame().
bool quad_corner0_interior(const sl_view_desc& d, const sl_mat34& m, bool pos_identity,
                           const sl_ninja_screen_vertex* corners, uint32_t width, uint32_t height) {
    const sl_mat44& p = d.camera.projection;
    const sl_viewport& viewport = d.viewport;
    const float px0 = corners[0].position[0];
    const float py0 = corners[0].position[1];
    const float pz0 = corners[0].position[2];
    float ex = px0, ey = py0, ez = pz0;
    if (!pos_identity) {
        ex = m.m[0][0] * px0 + m.m[0][1] * py0 + m.m[0][2] * pz0 + m.m[0][3];
        ey = m.m[1][0] * px0 + m.m[1][1] * py0 + m.m[1][2] * pz0 + m.m[1][3];
        ez = m.m[2][0] * px0 + m.m[2][1] * py0 + m.m[2][2] * pz0 + m.m[2][3];
    }
    const float cw = p.m[3][0] * ex + p.m[3][1] * ey + p.m[3][2] * ez + p.m[3][3];
    if (!(cw > 1e-6f))
        return false;
    const float cx = p.m[0][0] * ex + p.m[0][1] * ey + p.m[0][2] * ez + p.m[0][3];
    const float cy = p.m[1][0] * ex + p.m[1][1] * ey + p.m[1][2] * ez + p.m[1][3];
    const float inv_w = cw == 1.0f ? 1.0f : (1.0f / cw);
    const float fx = viewport.x + (cx * inv_w + 1.0f) * (0.5f * viewport.width);
    const float fy = viewport.y + (1.0f - cy * inv_w) * (0.5f * viewport.height);
    const float hi_x = static_cast<float>(width) - 1.5f;
    const float hi_y = static_cast<float>(height) - 1.5f;
    return (fx > 1.5f && fx < hi_x) || (fy > 1.5f && fy < hi_y);
}

// The fill rule (screen.h), J2D's: the corners, through the position matrix, the projection and the viewport in
// double, make an axis-aligned rectangle that, clipped to the viewport, covers every pixel center of the frame.
bool fills_frame(const sl_view_desc& d, const sl_mat34& m, bool pos_identity, const sl_ninja_screen_vertex* corners,
                 uint32_t width, uint32_t height) {
    if (!sl_view_spans_width(&d, width))
        return false;
    if (quad_corner0_interior(d, m, pos_identity, corners, width, height))
        return false;
    const sl_mat44& p = d.camera.projection;
    const sl_viewport& viewport = d.viewport;
    const double vx = viewport.x, vy = viewport.y, vw = 0.5 * double{viewport.width},
                 vh = 0.5 * double{viewport.height};
    const double max_x = static_cast<double>(width) - 0.5;
    const double max_y = static_cast<double>(height) - 0.5;
    double x[4], y[4];
    for (int i = 0; i < 4; ++i) {
        double ex, ey, ez;
        if (pos_identity) {
            ex = corners[i].position[0];
            ey = corners[i].position[1];
            ez = corners[i].position[2];
        } else {
            const double px = corners[i].position[0], py = corners[i].position[1], pz = corners[i].position[2];
            ex = double{m.m[0][0]} * px + double{m.m[0][1]} * py + double{m.m[0][2]} * pz + double{m.m[0][3]};
            ey = double{m.m[1][0]} * px + double{m.m[1][1]} * py + double{m.m[1][2]} * pz + double{m.m[1][3]};
            ez = double{m.m[2][0]} * px + double{m.m[2][1]} * py + double{m.m[2][2]} * pz + double{m.m[2][3]};
        }
        const double cw = double{p.m[3][0]} * ex + double{p.m[3][1]} * ey + double{p.m[3][2]} * ez + double{p.m[3][3]};
        if (!(cw > 0.0))
            return false;
        const double cx = double{p.m[0][0]} * ex + double{p.m[0][1]} * ey + double{p.m[0][2]} * ez + double{p.m[0][3]};
        const double cy = double{p.m[1][0]} * ex + double{p.m[1][1]} * ey + double{p.m[1][2]} * ez + double{p.m[1][3]};
        x[i] = vx + (cx / cw + 1.0) * vw;
        y[i] = vy + (1.0 - cy / cw) * vh;
        // Every corner of a frame-filling axis-aligned rectangle must sit outside the interior pixel-center span.
        if ((x[i] > 0.5 && x[i] <= max_x) || (y[i] > 0.5 && y[i] <= max_y))
            return false;
    }
    // Two x values and two y values, each corner one of the four pairs.
    double x0 = x[0], x1 = x[0], y0 = y[0], y1 = y[0];
    for (int i = 1; i < 4; ++i) {
        if (x[i] != x0)
            x1 = x[i];
        if (y[i] != y0)
            y1 = y[i];
    }
    if (x0 == x1 || y0 == y1)
        return false;
    int seen = 0;
    for (int i = 0; i < 4; ++i) {
        if ((x[i] != x0 && x[i] != x1) || (y[i] != y0 && y[i] != y1))
            return false;
        seen |= 1 << ((x[i] == x1 ? 1 : 0) | (y[i] == y1 ? 2 : 0));
    }
    if (seen != 0xF)
        return false;
    if (x0 > x1) {
        const double t = x0;
        x0 = x1;
        x1 = t;
    }
    if (y0 > y1) {
        const double t = y0;
        y0 = y1;
        y1 = t;
    }
    // Clipped to the viewport, every pixel center of the frame inside.
    const double left = x0 > viewport.x ? x0 : double{viewport.x};
    const double right = x1 < double{viewport.x} + viewport.width ? x1 : double{viewport.x} + double{viewport.width};
    const double top = y0 > viewport.y ? y0 : double{viewport.y};
    const double bottom = y1 < double{viewport.y} + viewport.height ? y1 : double{viewport.y} + double{viewport.height};
    return left <= 0.5 && right > static_cast<double>(width) - 0.5 && top <= 0.5 &&
           bottom > static_cast<double>(height) - 0.5;
}

// m * (v, 1), an affine 3 x 4's transform of a position, into out.
void transform(const sl_mat34& m, const float v[3], float out[3]) {
    for (int r = 0; r < 3; ++r)
        out[r] = m.m[r][0] * v[0] + m.m[r][1] * v[1] + m.m[r][2] * v[2] + m.m[r][3];
}

// The state's material as a Ginja key: one stage, the state's mode of texture 0 at coordinates 0 or PASSCLR, the
// colour channel unlit from the vertex, through the state's swaps; GX's blend, depth, alpha test and cull.
// Outcome::draws unless it draws nothing.
sonar::ninja::Outcome key_of(const sl_ninja_screen_state& s, bool textured, bool lines, GinjaKey& k) {
    k = GinjaKey{};
    k.stage_count = 1;
    uint8_t* stage = k.stages[0];
    stage[0] = textured ? 0 : SL_COMBINER_NO_TEXTURE;
    stage[1] = 0;
    stage[2] = SL_COLOR0A0;
    stage[3] = textured ? sonar::ninja::mode_key[s.tev_mode] : sonar::ninja::key_passclr;
    if (textured) { // GX_TG_MTX2x4 of GX_TG_TEX0, GX_IDENTITY
        k.texgen_count = 1;
        k.texgens[0][0] = SL_TEXGEN_MATRIX;
        k.texgens[0][1] = SL_TEXGEN_FROM_TEXCOORD0;
    }
    k.channel_count = 1;
    k.ambient_source = SL_CHANNEL_FROM_REGISTER;
    k.material_source = SL_CHANNEL_FROM_VERTEX;
    k.swap = sonar::ninja::swap_of(s.swapped, s.ras_swap, s.texture_swap);

    Gx gx;
    gx.blend(s.blend_mode, s.blend_source, s.blend_destination, s.logic_op);
    gx.z(s.depth_test, s.depth_compare, s.depth_write);
    gx.early = s.early_depth;
    gx.alpha(s.alpha_compare[0], s.alpha_reference[0], s.alpha_op, s.alpha_compare[1], s.alpha_reference[1]);
    bool logic = false;
    const sonar::ninja::Outcome outcome = sonar::ninja::blend_depth(gx, k, logic);
    if (!sonar::ninja::keeps_all_alpha(gx)) {
        k.alpha_test = 1;
        std::memcpy(k.alpha_comp, gx.alpha_compare, sizeof k.alpha_comp);
        std::memcpy(k.alpha_ref, gx.alpha_reference, sizeof k.alpha_ref);
        k.alpha_op = gx.alpha_op;
    }
    k.early = gx.early && gx.depth_test && gx.depth_write && k.alpha_test;
    k.fog = SL_FOG_NONE;
    k.cull = lines ? static_cast<uint8_t>(SL_CULL_NONE) : sonar::ninja::core_cull(s.cull);
    return outcome;
}

// A world's tev as GX takes it: every count and field in its range, NULL only with no entries, and each stage,
// generator and stage's use given once; the stages and generators read into given.
bool valid_tev(const sl_ninja_screen_tev& t, sonar::ninja::Given& given) {
    if (t.stage_count < 1 || t.stage_count > SL_COMBINER_MAX_STAGES || t.texgen_count > SL_COMBINER_MAX_TEXGENS ||
        t.indirect_count > SL_COMBINER_MAX_INDIRECTS || t.texture_matrix_count > sonar::ninja::texture_matrices ||
        (!t.texture_matrices && t.texture_matrix_count) || (!t.indirects && t.indirect_count) ||
        (!t.stage_indirects && t.stage_indirect_count) || t.stage_indirect_count > SL_COMBINER_MAX_STAGES ||
        !sonar::ninja::given_stages(t.stages, t.stage_entries, t.texgens, t.texgen_entries, given))
        return false;
    return sonar::ninja::valid_indirects(t.indirects, t.indirect_count, t.stage_indirects, t.stage_indirect_count,
                                         t.indirect_scale_exp);
}

// What a world's tev draws with: the material's key, the bindings of the texture maps its stages and indirect
// stages read, each generator's texture matrix, and the combiner's values.
struct WorldTev {
    sonar::ninja::IndirectKey key; // key.base alone unless indirect
    bool indirect = false;         // a lookup, or a stage's use of one: the indirect key
    sl_texture_binding bindings[SL_DRAW_MAX_TEXTURES] = {};
    uint32_t binding_count = 0;
    uint8_t matrices[SL_COMBINER_MAX_TEXGENS] = {}; // per generator: 0 the identity, 1 + k texture matrix k
    bool params = false;                            // values are passed
    sl_combiner_params values{};
};

// The tev's key, bindings and values from the state's key (key_of): false when a stage or indirect stage samples a
// map without a texture, which draws nothing.
bool tev_of(const sl_ninja_screen_tev& t, const sonar::ninja::Given& given, const sl_ninja_screen_state& s,
            const GinjaKey& state_key, WorldTev& out) {
    using sonar::ninja::gx_null;
    out = WorldTev{};
    GinjaKey& k = out.key.base;
    k = state_key;
    k.stage_count = t.stage_count;
    k.texgen_count = t.texgen_count;

    // Each map's texture: the first a given stage or indirect stage gives it, else the state's for map 0.
    const sl_texture_binding* maps[8] = {};
    for (uint32_t m = 0; m < 8; ++m)
        maps[m] = given.maps[m];
    for (uint32_t i = 0; i < t.indirect_count; ++i) {
        const sl_ninja_indirect_stage& n = t.indirects[i];
        if (n.texture.texture.id != 0 && !maps[n.texture_map])
            maps[n.texture_map] = &n.texture;
    }
    sl_texture_binding state_binding{};
    if (!maps[0] && s.texture.id != 0) {
        state_binding.texture = s.texture;
        state_binding.sampler = s.sampler;
        maps[0] = &state_binding;
    }
    int8_t map_binding[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    const auto bind = [&](uint32_t map) -> int {
        if (map_binding[map] < 0) {
            if (!maps[map])
                return -1;
            out.bindings[out.binding_count] = *maps[map];
            map_binding[map] = static_cast<int8_t>(out.binding_count++);
        }
        return map_binding[map];
    };

    // The stages, and the map each sets the size of its coordinates by (__GXSetSUTexRegs).
    uint16_t sizes[8][2] = {};
    for (uint32_t i = 0; i < t.indirect_count; ++i) {
        const sl_ninja_indirect_stage& n = t.indirects[i];
        std::memcpy(sizes[n.texcoord], t.map_sizes[n.texture_map], sizeof sizes[0]);
    }
    for (uint32_t i = 0; i < k.stage_count; ++i) {
        uint8_t* st = k.stages[i];
        const sl_ninja_ginja_stage* gs = given.stages[i];
        uint32_t map = gx_null;
        if (gs) {
            st[0] = SL_COMBINER_NO_TEXTURE;
            st[1] = static_cast<uint8_t>(gs->texcoord == gx_null ? 0 : gs->texcoord);
            st[2] =
                gs->channel == gx_null ? static_cast<uint8_t>(SL_COLOR_ZERO) : sonar::ninja::stage_channel[gs->channel];
            st[3] = sonar::ninja::mode_key[gs->mode];
            if (gs->texture_map != gx_null && gs->texcoord != gx_null)
                std::memcpy(sizes[gs->texcoord], t.map_sizes[gs->texture_map], sizeof sizes[0]);
            if (gs->texture_map != gx_null && st[3] != sonar::ninja::key_passclr)
                map = gs->texture_map;
        } else if (i == 0) { // the state's, as key_of set it
            if (st[3] != sonar::ninja::key_passclr) {
                map = 0;
                std::memcpy(sizes[0], t.map_sizes[0], sizeof sizes[0]);
            }
        } else { // GXInit's order
            st[0] = SL_COMBINER_NO_TEXTURE;
            st[1] = 0;
            st[2] = SL_COLOR0A0;
            st[3] = sonar::ninja::key_passclr;
        }
        if (map != gx_null) {
            const int b = bind(map);
            if (b < 0)
                return false;
            st[0] = static_cast<uint8_t>(b);
        }
    }

    // The generators: the given, else the state's for coordinates 0, else GXInit's.
    for (uint32_t i = 0; i < k.texgen_count; ++i) {
        uint8_t* gen = k.texgens[i];
        out.matrices[i] = sonar::ninja::matrix_identity;
        if (given.texgen_set & (1u << i)) {
            sonar::ninja::texgen_of(given.texgens[i], false, t.texture_matrix_count, gen, out.matrices[i]);
        } else {
            std::memset(gen, 0, 5);
            gen[0] = SL_TEXGEN_MATRIX;
            gen[1] = static_cast<uint8_t>(SL_TEXGEN_FROM_TEXCOORD0 + i);
        }
    }
    for (uint32_t i = k.texgen_count; i < SL_COMBINER_MAX_TEXGENS; ++i)
        std::memset(k.texgens[i], 0, 5);

    // The indirect stages and the stages' uses of them.
    out.key.indirect_count = t.indirect_count;
    for (uint32_t i = 0; i < t.indirect_count; ++i) {
        const sl_ninja_indirect_stage& n = t.indirects[i];
        const int b = bind(n.texture_map);
        if (b < 0)
            return false;
        uint8_t* to = out.key.indirects[i];
        to[0] = static_cast<uint8_t>(b);
        to[1] = n.texcoord;
        to[2] = n.scale_s;
        to[3] = n.scale_t;
    }
    const bool uses =
        sonar::ninja::stage_uses(t.stage_indirects, t.stage_indirect_count, k.stage_count, out.key.stage_indirects);
    out.indirect = t.indirect_count != 0 || uses;

    // The combiner's values: the indirect matrices, and the coordinates' sizes where the tev gives them.
    sl_combiner_params& p = out.values;
    p = sl_combiner_params{};
    bool sized = false;
    for (uint32_t c = 0; c < 8; ++c)
        if (sizes[c][0] != 0 && sizes[c][1] != 0) {
            p.texcoord_size[c][0] = sizes[c][0];
            p.texcoord_size[c][1] = sizes[c][1];
            sized = true;
        }
    if (out.indirect)
        sonar::ninja::indirect_values(t.indirect_matrices, t.indirect_scale_exp, p);
    out.params = out.indirect || sized;
    return true;
}

} // namespace

struct sl_ninja_screen {
    sl_ninja_draw* draw = nullptr; // the material cache, as the model draws keep theirs
    uint32_t frame_width = 0, frame_height = 0;
    sl_ninja_screen_stats stats{};

    // The open run: the vertices of one view, material, texture, kind and marks, recorded when it closes.
    struct Run {
        bool open = false;
        sl_frame* frame = nullptr;
        sl_view_desc view{};
        GinjaKey key{};
        sl_texture_binding binding{};
        bool lines = false;
        Place place = Place::game_2d;
        sl_anchor anchor = SL_ANCHOR_CENTER; // the draws'
        bool text = false;
        bool unordered = false; // of an id of its frame alone (run_id)
        // Snapshot of the input state that opened a plain triangle/quad/strip/fan run, letting consecutive glyphs, UI
        // quads, and over-scene particles sharing identical GX state append directly without re-validating or copying
        // keys and views.
        bool fast_ok = false;
        bool fast_pos_identity = false;
        bool fast_raw_pos_identity = false;
        bool fast_scene_space = false;
        sl_mat34 fast_m{};
        sl_mat34 fast_scene_view{};
        sl_ninja_screen_state fast_state{};
        sonar::Vector<sl_ninja_screen_vertex> vertices;
    } run;

    // The frame's view kinds (screen.h), each its key and the views of it so far; reset each frame.
    struct ViewKind {
        uint32_t key;
        uint32_t count;
    };
    ViewKind view_kinds[max_view_kinds]{};
    uint32_t view_kind_count = 0;

    // The frame's runs of each signature so far (run_id); reset each frame.
    sonar::HashMap<uint64_t, uint32_t> run_counts;
    uint64_t frames = 0;         // frames ended (end_frame), which unordered runs' ids are made from
    uint32_t unordered_runs = 0; // the frame's unordered runs so far; reset each frame

    // The game's 3D's vertices, as recorded last (record_world), and its tev's.
    sonar::Vector<sl_ninja_screen_vertex> world;
    WorldTev tev;
    // A backdrop's vertices and what it adds past the frame's sides, as made last, before its run takes them.
    sonar::Vector<sl_ninja_screen_vertex> backdrop;

    // The display's rule for the frame's middle and its columns over the frame's, which the draws at a point of the
    // scene are scaled and held by (about_of) and a backdrop's reach is (screen_backdrop.hpp): read at the frame's
    // first such draw (display); reset each frame.
    bool display_read = false;
    uint32_t display_ui = 100;
    double display_reach = 1.0;

    // The last view recorded, which a run of the same view records into.
    bool viewed = false;
    sl_frame* view_frame = nullptr;
    sl_view_desc view_desc{};
    sl_view view{};
    uint64_t view_id = 0; // its id (add_view), which its runs' ids are made from

    // The last scene view matrix a draw over the scene gave (screen.h, scene_view) and its inverse, which the next
    // draws of the same matrix take without inverting it again.
    bool scene_read = false;
    sl_mat34 scene_view{};
    sl_mat34 scene_inverse{};

    // Last converted GX projection, reused across consecutive draws sharing the same projection.
    bool proj_cached = false;
    uint32_t proj_ortho = 0;
    sl_mat44 proj_in{};
    sl_mat44 proj_out{};

    const sl_mat44& projection_of(const sl_ninja_screen_state& s) {
        if (!proj_cached || proj_ortho != s.orthographic || std::memcmp(&proj_in, &s.projection, sizeof proj_in) != 0) {
            proj_cached = true;
            proj_ortho = s.orthographic;
            proj_in = s.projection;
            proj_out = core_projection(s);
        }
        return proj_out;
    }

    // Last material key built from screen state, reused across consecutive draws sharing GX pixel state.
    struct KeyInput {
        uint8_t textured = 0, lines = 0, tev_mode = 0, blend_mode = 0;
        uint8_t blend_source = 0, blend_destination = 0, logic_op = 0, depth_test = 0;
        uint8_t depth_compare = 0, depth_write = 0, early_depth = 0, cull = 0;
        uint8_t alpha_compare[2] = {}, alpha_reference[2] = {};
        uint8_t alpha_op = 0, swapped = 0, ras_swap[4] = {}, texture_swap[4] = {};
    };
    bool key_cached = false;
    KeyInput key_in{};
    sonar::ninja::Outcome key_outcome = sonar::ninja::Outcome::draws;
    GinjaKey key_out{};

    sonar::ninja::Outcome cached_key_of(const sl_ninja_screen_state& s, bool textured, bool lines, GinjaKey& out) {
        KeyInput in{};
        in.textured = textured ? 1u : 0u;
        in.lines = lines ? 1u : 0u;
        in.tev_mode = static_cast<uint8_t>(s.tev_mode);
        in.blend_mode = static_cast<uint8_t>(s.blend_mode);
        in.blend_source = static_cast<uint8_t>(s.blend_source);
        in.blend_destination = static_cast<uint8_t>(s.blend_destination);
        in.logic_op = static_cast<uint8_t>(s.logic_op);
        in.depth_test = static_cast<uint8_t>(s.depth_test);
        in.depth_compare = static_cast<uint8_t>(s.depth_compare);
        in.depth_write = static_cast<uint8_t>(s.depth_write);
        in.early_depth = static_cast<uint8_t>(s.early_depth);
        in.cull = static_cast<uint8_t>(s.cull);
        in.alpha_compare[0] = static_cast<uint8_t>(s.alpha_compare[0]);
        in.alpha_compare[1] = static_cast<uint8_t>(s.alpha_compare[1]);
        in.alpha_reference[0] = s.alpha_reference[0];
        in.alpha_reference[1] = s.alpha_reference[1];
        in.alpha_op = static_cast<uint8_t>(s.alpha_op);
        in.swapped = static_cast<uint8_t>(s.swapped);
        if (s.swapped) {
            std::memcpy(in.ras_swap, s.ras_swap, sizeof in.ras_swap);
            std::memcpy(in.texture_swap, s.texture_swap, sizeof in.texture_swap);
        }
        if (!key_cached || std::memcmp(&key_in, &in, sizeof in) != 0) {
            key_cached = true;
            key_in = in;
            key_outcome = key_of(s, textured, lines, key_out);
        }
        out = key_out;
        return key_outcome;
    }

    sl_ninja_screen() = default;
    sl_ninja_screen(const sl_ninja_screen&) = delete;
    sl_ninja_screen& operator=(const sl_ninja_screen&) = delete;
    ~sl_ninja_screen() { sl_ninja_draw_destroy(draw); }

    // Records the open run and closes it: SL_OK, or SL_ERROR_BUSY, counted in refused. SL_OK when none is open.
    sl_result close_run() {
        if (!run.open)
            return SL_OK;
        run.open = false;
        run.fast_ok = false;
        const sl_result r = record_run();
        run.vertices.clear();
        if (r != SL_OK)
            ++stats.refused;
        return r;
    }

    // Closes the open run and forgets the last view.
    sl_result flush() {
        const sl_result r = close_run();
        viewed = false;
        view_frame = nullptr;
        return r;
    }

    // Reads the display for the frame once (display_ui): 100 and the frame's width where there is no layout.
    void display() {
        if (display_read)
            return;
        display_read = true;
        display_ui = 100;
        display_reach = 1.0;
        sl_target_layout layout{};
        if (sl_render_get_target_layout(&layout) != SL_OK || layout.width == 0)
            return;
        if (layout.ui_scale != 0)
            display_ui = sl_anchor_ui_scale(SL_ANCHOR_CENTER, layout.ui_scale);
        display_reach = static_cast<double>(layout.width + layout.added_columns) / layout.width;
    }

    // Starts the next frame's view kinds and runs.
    void end_frame() {
        view_kind_count = 0;
        display_read = false;
        run_counts.clear();
        ++frames;
        unordered_runs = 0;
    }

    // The game's 3D (sl_ninja_screen_draw_world), its arguments checked and drawing something: the open run closed,
    // then one frame mesh of world's id and its draw into view, of the state's key, or of drawn_tev's where world gives
    // a tev. The result of the closed run unless this draw's is worse.
    sl_result record_world(sl_frame* frame, sl_view in, const sl_ninja_screen_world& w, const sl_mat34& inverse,
                           const sl_ninja_screen_state& s, const GinjaKey& key, const WorldTev* drawn_tev, uint32_t p,
                           const sl_ninja_screen_vertex* vertices, uint32_t count) {
        const sl_result closed = flush();
        const bool lines = is_lines(p);
        const bool wide = lines && w.line_width != 0;
        // The view matrix's inverse times the position matrix, which takes the vertices as handed to the view's world,
        // or the identity where the two are one.
        const bool same = w.view != nullptr && std::memcmp(w.view, &s.position, sizeof(sl_mat34)) == 0;
        const sl_mat34 m = same ? sl_mat34_identity() : sonar::ninja::multiply(inverse, s.position);
        const uint32_t n = wide ? segments_of(p, count) * 6 : expanded(p, count);
        if (!world.resize_uninitialized(n))
            return SL_ERROR_OUT_OF_MEMORY;
        sl_ninja_screen_vertex* out = world.data();
        if (wide) {
            // Each segment's ends in the eye's space, widened, then into the view's world.
            const sl_mat44 c = core_projection(s);
            const double half_width = w.line_width / 12.0;
            const uint32_t segments = n / 6;
            for (uint32_t k = 0; k < segments; ++k) {
                sl_ninja_screen_vertex ends[2];
                for (uint32_t e = 0; e < 2; ++e) {
                    const sl_ninja_screen_vertex& v = vertices[source_of(p, 2 * k + e)];
                    ends[e] = v;
                    transform(s.position, v.position, ends[e].position);
                }
                widen(c, s.viewport, half_width, ends[0], ends[1], out + 6 * k);
            }
            for (uint32_t i = 0; i < n; ++i) {
                const sl_ninja_screen_vertex eye = out[i];
                transform(inverse, eye.position, out[i].position);
            }
        } else {
            for (uint32_t i = 0; i < n; ++i) {
                const sl_ninja_screen_vertex& v = vertices[source_of(p, i)];
                out[i] = v;
                if (!same)
                    transform(m, v.position, out[i].position);
            }
        }

        const sl_material material = !drawn_tev            ? draw->material(key)
                                     : drawn_tev->indirect ? draw->material(drawn_tev->key)
                                                           : draw->material(drawn_tev->key.base);
        const sl_vertex_attribute attributes[3] = {
            {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(sl_ninja_screen_vertex, position)},
            {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(sl_ninja_screen_vertex, color)},
            {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(sl_ninja_screen_vertex, uv)}};
        sl_mesh_desc md{};
        md.vertex_count = n;
        md.vertex_stride = sizeof(sl_ninja_screen_vertex);
        md.attributes = attributes;
        md.attribute_count = 3;
        md.index_format = SL_INDEX_NONE;
        md.primitive = lines && !wide ? SL_PRIMITIVE_LINES : SL_PRIMITIVE_TRIANGLES;
        md.vertices = out;
        md.debug_name = "ninja world";
        const sl_mesh mesh = material.id != 0 ? sl_frame_mesh(frame, w.id, &md) : sl_mesh{};
        sl_texture_binding binding{};
        sl_draw_desc d{};
        d.mesh = mesh;
        d.material = material;
        d.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        d.cls = w.cls;
        sl_xform xforms[SL_COMBINER_MAX_TEXGENS] = {};
        if (drawn_tev) {
            d.textures = drawn_tev->binding_count ? drawn_tev->bindings : nullptr;
            d.texture_count = drawn_tev->binding_count;
            d.combiner_params = drawn_tev->params ? &drawn_tev->values : nullptr;
            // Each generator's texture matrix, one of GX_TG_POS's taken from the view's world back to the vertices
            // as handed, which GX's generator reads.
            sl_mat34 back = sl_mat34{};
            if (!same && !sonar::ninja::invert(m, back))
                back = sl_mat34{};
            uint32_t xform_count = 0;
            for (uint32_t t = 0; mesh.id != 0 && t < drawn_tev->key.base.texgen_count; ++t) {
                const uint8_t* gen = drawn_tev->key.base.texgens[t];
                const uint8_t code = drawn_tev->matrices[t];
                const bool position = gen[0] == SL_TEXGEN_MATRIX && gen[1] == SL_TEXGEN_FROM_POSITION && !same;
                if (code == sonar::ninja::matrix_identity && !position)
                    continue;
                const sl_mat34& texture =
                    code == sonar::ninja::matrix_identity ? sl_mat34_identity() : w.tev->texture_matrices[code - 1u];
                const sl_mat34 x = position ? sonar::ninja::multiply(texture, back) : texture;
                xforms[t] = sl_xform_set(frame, sonar::ninja::make_id(w.id, t), &x, SL_XFORM_LERP);
                if (xforms[t].id == 0) {
                    ++stats.refused;
                    return SL_ERROR_BUSY;
                }
                xform_count = t + 1;
            }
            d.texture_xforms = xform_count ? xforms : nullptr;
            d.texture_xform_count = xform_count;
        } else if (reads_texture(s)) {
            binding.texture = s.texture;
            binding.sampler = s.sampler;
            d.textures = &binding;
            d.texture_count = 1;
        }
        if (mesh.id == 0 || sl_frame_draw(frame, in, &d) != SL_OK) {
            ++stats.refused;
            return SL_ERROR_BUSY;
        }
        ++stats.draws;
        ++stats.runs;
        stats.vertices += n;
        return closed;
    }

    // Reads the inverse of the scene view matrix a draw over the scene gives, kept while the matrix repeats: false
    // when the matrix cannot be inverted.
    bool scene_inverse_of(const sl_mat34& matrix) {
        if (scene_read && std::memcmp(&matrix, &scene_view, sizeof matrix) == 0)
            return true;
        sl_mat34 inverse;
        if (!sonar::ninja::invert(matrix, inverse))
            return false;
        scene_read = true;
        scene_view = matrix;
        scene_inverse = inverse;
        return true;
    }

  private:
    // Adds the run's view with its kind's id (screen.h). Past max_view_kinds kinds it has the id 0, counted in
    // views_over; a view core refuses takes no place in its kind's order.
    sl_view add_view(sl_frame* frame, sl_view_desc d) {
        const sl_mat44& p = d.camera.projection;
        const bool orthographic = p.m[3][0] == 0.0f && p.m[3][1] == 0.0f && p.m[3][2] == 0.0f;
        const sl_mat34 identity = sl_mat34_identity();
        const bool scene = std::memcmp(&d.camera.view, &identity, sizeof identity) != 0;
        const uint32_t key = (orthographic ? 1u : 0u) | ((d.flags & SL_VIEW_2D) ? 2u : 0u) |
                             ((d.flags & SL_VIEW_EDGES) ? 4u : 0u) | (scene ? 8u : 0u) |
                             (static_cast<uint32_t>(d.anchor) & 0xFFu) << 8;
        uint32_t k = 0;
        while (k < view_kind_count && view_kinds[k].key != key)
            ++k;
        if (k == view_kind_count && k < max_view_kinds)
            view_kinds[view_kind_count++] = ViewKind{key, 0};
        const bool named = k < view_kind_count;
        d.id = named ? sl_id_make(view_owner + key, view_kinds[k].count) : 0;
        const sl_view v = sl_frame_view(frame, &d);
        if (v.id != 0) {
            view_id = d.id;
            if (named)
                ++view_kinds[k].count;
            else
                ++stats.views_over;
        }
        return v;
    }

    // The open run's frame mesh id (screen.h): its signature, of its view's id, its material, its texture, its kind and
    // its vertices' count and texture coordinates, with its order among the frame's runs of that signature. 0 when its
    // view has none or the order cannot be kept. A run of unordered draws (screen.h) takes an id of its frame alone,
    // made from the frames ended and its order among the frame's unordered runs, which no run of the last frame had,
    // inside an owner or not.
    uint64_t run_id(const sl_material& material) {
        if (view_id == 0)
            return 0;
        if (run.unordered)
            return sl_id_make(unordered_owner + frames, unordered_runs++);
        // FNV-1a over 32-bit words: the coordinates' bits, the rest's halves.
        uint64_t h = 0xcbf29ce484222325ull;
        const auto mix = [&h](uint64_t word) {
            h = (h ^ (word & 0xFFFFFFFFu)) * 0x100000001b3ull;
            h = (h ^ (word >> 32)) * 0x100000001b3ull;
        };
        mix(view_id);
        mix(material.id);
        mix(run.binding.texture.id);
        mix(uint64_t{run.lines} << 32 | run.vertices.size());
        for (const sl_ninja_screen_vertex& v : run.vertices) {
            uint32_t uv[2];
            std::memcpy(uv, v.uv, sizeof uv);
            h = (h ^ uv[0]) * 0x100000001b3ull;
            h = (h ^ uv[1]) * 0x100000001b3ull;
        }
        uint32_t* count = run_counts.find(h);
        if (!count && !(count = run_counts.try_emplace(h, 0u).value))
            return 0;
        return sl_id_make(h, (*count)++);
    }

    sl_result record_run() {
        struct RenderHold {
            RenderHold() { sl_render_hold_begin(); }
            ~RenderHold() { sl_render_hold_end(); }
        } hold;
        sl_frame* frame = run.frame;
        if (!viewed || view_frame != frame || !same_view(view_desc, run.view)) {
            viewed = false;
            const sl_view v = add_view(frame, run.view);
            if (v.id == 0)
                return SL_ERROR_BUSY;
            viewed = true;
            view_frame = frame;
            view_desc = run.view;
            view = v;
            ++stats.views;
        }
        const sl_material material = draw->material(run.key);
        if (material.id == 0)
            return SL_ERROR_BUSY;
        const sl_vertex_attribute attributes[3] = {
            {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(sl_ninja_screen_vertex, position)},
            {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(sl_ninja_screen_vertex, color)},
            {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(sl_ninja_screen_vertex, uv)}};
        sl_mesh_desc m{};
        m.vertex_count = static_cast<uint32_t>(run.vertices.size());
        m.vertex_stride = sizeof(sl_ninja_screen_vertex);
        m.attributes = attributes;
        m.attribute_count = 3;
        m.index_format = SL_INDEX_NONE;
        m.primitive = run.lines ? SL_PRIMITIVE_LINES : SL_PRIMITIVE_TRIANGLES;
        m.vertices = run.vertices.data();
        m.debug_name = "ninja screen";
        const sl_mesh mesh = sl_frame_mesh(frame, run_id(material), &m);
        if (mesh.id == 0)
            return SL_ERROR_BUSY;
        sl_draw_desc d{};
        d.mesh = mesh;
        d.material = material;
        d.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        d.cls = (run.place == Place::game_2d || run.place == Place::in_scene || run.place == Place::backdrop) &&
                        (run.view.flags & SL_VIEW_2D)
                    ? SL_DRAW_CLASS_HUD
                    : SL_DRAW_CLASS_UNKNOWN;
        // An unordered run is not marked: its place says nothing of what it draws, so core pairs it by none.
        d.flags = (run.unordered ? 0u : SL_DRAW_SMOOTH_2D) | (run.text ? SL_DRAW_TEXT : 0u);
        d.anchor = run.anchor;
        if (run.binding.texture.id != 0) {
            d.textures = &run.binding;
            d.texture_count = 1;
        }
        if (sl_frame_draw(frame, view, &d) != SL_OK)
            return SL_ERROR_BUSY;
        ++stats.runs;
        stats.vertices += m.vertex_count;
        return SL_OK;
    }
};

sl_ninja_screen* sl_ninja_screen_create(const sl_ninja_screen_desc* desc) {
    sl_ninja_screen_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_ninja_screen_desc, desc, &scratch)) || !sl_render_is_initialized())
        return nullptr;
    sl_ninja_screen* screen = sonar::mem_new<sl_ninja_screen>();
    if (!screen)
        return nullptr;
    screen->frame_width = desc->frame_width;
    screen->frame_height = desc->frame_height;
    screen->draw = sl_ninja_draw_create();
    if (!screen->draw) {
        sonar::mem_delete(screen);
        return nullptr;
    }
    return screen;
}

void sl_ninja_screen_destroy(sl_ninja_screen* screen) {
    if (screen)
        sonar::mem_delete(screen);
}

sl_result sl_ninja_screen_draw(sl_ninja_screen* screen, sl_frame* frame, const sl_ninja_screen_state* state,
                               sl_ninja_screen_primitive primitive, const sl_ninja_screen_vertex* vertices,
                               uint32_t count) {
    const uint32_t p = primitive_of(primitive);
    // Fast path for consecutive 2D quads/triangles/strips/fans joining the open run under identical GX state (e.g. font
    // glyphs, UI panels, title sparkles): skips state validation, key/view construction, and 300+ bytes of struct
    // comparisons per sprite.
    if (screen && frame && state && vertices && screen->run.open && screen->run.fast_ok && screen->run.frame == frame &&
        state->struct_size == sizeof(sl_ninja_screen_state) && count > 0 && count <= max_vertices &&
        ((p == SL_NINJA_SCREEN_QUADS && (count & 3u) == 0) || (p == SL_NINJA_SCREEN_TRIANGLES && count % 3u == 0) ||
         ((p == SL_NINJA_SCREEN_TRIANGLE_STRIP || p == SL_NINJA_SCREEN_TRIANGLE_FAN) && count >= 3))) {
        const uint32_t n = p == SL_NINJA_SCREEN_QUADS       ? (count >> 2) * 6u
                           : p == SL_NINJA_SCREEN_TRIANGLES ? count
                                                            : (count - 2u) * 3u;
        const size_t at = screen->run.vertices.size();
        constexpr size_t tail_off = offsetof(sl_ninja_screen_state, projection);
        constexpr size_t tail_bytes = offsetof(sl_ninja_screen_state, scene_view) - tail_off;
        auto words_equal = [](const void* a, const void* b, size_t bytes) -> bool {
            const auto* wa = static_cast<const uint32_t*>(a);
            const auto* wb = static_cast<const uint32_t*>(b);
            const size_t nwords = bytes >> 2;
            for (size_t i = 0; i < nwords; ++i) {
                if (wa[i] != wb[i])
                    return false;
            }
            const auto* ba = reinterpret_cast<const uint8_t*>(wa + nwords);
            const auto* bb = reinterpret_cast<const uint8_t*>(wb + nwords);
            for (size_t i = 0; i < (bytes & 3u); ++i) {
                if (ba[i] != bb[i])
                    return false;
            }
            return true;
        };
        const bool scene_ok = screen->run.fast_scene_space
                                  ? (state->scene_view != nullptr &&
                                     words_equal(state->scene_view, &screen->run.fast_scene_view, sizeof(sl_mat34)))
                                  : (state->scene_view == nullptr || screen->run.place != Place::over_scene);
        const bool fast_fields_ok =
            state->texture.id == screen->run.fast_state.texture.id &&
            state->blend_mode == screen->run.fast_state.blend_mode &&
            state->tev_mode == screen->run.fast_state.tev_mode && state->tile.x == screen->run.fast_state.tile.x &&
            state->tile.y == screen->run.fast_state.tile.y && state->tile.width == screen->run.fast_state.tile.width &&
            state->tile.height == screen->run.fast_state.tile.height &&
            words_equal(reinterpret_cast<const uint8_t*>(&screen->run.fast_state) + tail_off,
                        reinterpret_cast<const uint8_t*>(state) + tail_off, tail_bytes);
        if (at + n <= max_run && scene_ok && fast_fields_ok) {
            const bool same_pos = words_equal(&screen->run.fast_state.position, &state->position, sizeof(sl_mat34));
            if (same_pos || !screen->run.fast_scene_space) {
                const bool raw_pos_id = same_pos ? screen->run.fast_raw_pos_identity : is_identity(state->position);
                const bool pos_id = same_pos ? screen->run.fast_pos_identity : raw_pos_id;
                const sl_mat34& m = same_pos ? screen->run.fast_m : state->position;
                const bool may_fill = screen->run.place != Place::backdrop && count == 4 &&
                                      (p == SL_NINJA_SCREEN_QUADS || p == SL_NINJA_SCREEN_TRIANGLE_STRIP ||
                                       p == SL_NINJA_SCREEN_TRIANGLE_FAN);
                if (!may_fill || quad_corner0_interior(screen->run.view, state->position, raw_pos_id, vertices,
                                                       screen->frame_width, screen->frame_height)) {
                    if (!screen->run.vertices.resize_uninitialized(at + n))
                        return SL_ERROR_OUT_OF_MEMORY;
                    sl_ninja_screen_vertex* out = screen->run.vertices.data() + at;
                    auto xform_v = [&](const sl_ninja_screen_vertex& v, sl_ninja_screen_vertex& o) {
                        o.position[0] = m.m[0][0] * v.position[0] + m.m[0][1] * v.position[1] +
                                        m.m[0][2] * v.position[2] + m.m[0][3];
                        o.position[1] = m.m[1][0] * v.position[0] + m.m[1][1] * v.position[1] +
                                        m.m[1][2] * v.position[2] + m.m[1][3];
                        o.position[2] = m.m[2][0] * v.position[0] + m.m[2][1] * v.position[1] +
                                        m.m[2][2] * v.position[2] + m.m[2][3];
                        std::memcpy(o.color, v.color, sizeof o.color);
                        o.uv[0] = v.uv[0];
                        o.uv[1] = v.uv[1];
                    };
                    if (p == SL_NINJA_SCREEN_QUADS) {
                        if (pos_id) {
                            for (uint32_t q = 0; q < count; q += 4, out += 6) {
                                out[0] = vertices[q + 0];
                                out[1] = vertices[q + 1];
                                out[2] = vertices[q + 2];
                                out[3] = vertices[q + 0];
                                out[4] = vertices[q + 2];
                                out[5] = vertices[q + 3];
                            }
                        } else {
                            for (uint32_t q = 0; q < count; q += 4, out += 6) {
                                sl_ninja_screen_vertex tv[4];
                                for (uint32_t k = 0; k < 4; ++k)
                                    xform_v(vertices[q + k], tv[k]);
                                out[0] = tv[0];
                                out[1] = tv[1];
                                out[2] = tv[2];
                                out[3] = tv[0];
                                out[4] = tv[2];
                                out[5] = tv[3];
                            }
                        }
                    } else if (p == SL_NINJA_SCREEN_TRIANGLE_STRIP) {
                        if (pos_id) {
                            if (count == 4) {
                                out[0] = vertices[0];
                                out[1] = vertices[1];
                                out[2] = vertices[2];
                                out[3] = vertices[2];
                                out[4] = vertices[1];
                                out[5] = vertices[3];
                            } else {
                                sl_ninja_screen_vertex prev0 = vertices[0], prev1 = vertices[1];
                                for (uint32_t i = 2; i < count; ++i, out += 3) {
                                    const sl_ninja_screen_vertex& cur = vertices[i];
                                    if ((i & 1u) == 0) {
                                        out[0] = prev0;
                                        out[1] = prev1;
                                        out[2] = cur;
                                    } else {
                                        out[0] = prev1;
                                        out[1] = prev0;
                                        out[2] = cur;
                                    }
                                    prev0 = prev1;
                                    prev1 = cur;
                                }
                            }
                        } else {
                            sl_ninja_screen_vertex prev0, prev1;
                            xform_v(vertices[0], prev0);
                            xform_v(vertices[1], prev1);
                            for (uint32_t i = 2; i < count; ++i, out += 3) {
                                sl_ninja_screen_vertex cur;
                                xform_v(vertices[i], cur);
                                if ((i & 1u) == 0) {
                                    out[0] = prev0;
                                    out[1] = prev1;
                                    out[2] = cur;
                                } else {
                                    out[0] = prev1;
                                    out[1] = prev0;
                                    out[2] = cur;
                                }
                                prev0 = prev1;
                                prev1 = cur;
                            }
                        }
                    } else if (p == SL_NINJA_SCREEN_TRIANGLE_FAN) {
                        if (pos_id) {
                            if (count == 4) {
                                out[0] = vertices[0];
                                out[1] = vertices[1];
                                out[2] = vertices[2];
                                out[3] = vertices[0];
                                out[4] = vertices[2];
                                out[5] = vertices[3];
                            } else {
                                const sl_ninja_screen_vertex& v0 = vertices[0];
                                sl_ninja_screen_vertex prev = vertices[1];
                                for (uint32_t i = 2; i < count; ++i, out += 3) {
                                    const sl_ninja_screen_vertex& cur = vertices[i];
                                    out[0] = v0;
                                    out[1] = prev;
                                    out[2] = cur;
                                    prev = cur;
                                }
                            }
                        } else {
                            sl_ninja_screen_vertex v0, prev;
                            xform_v(vertices[0], v0);
                            xform_v(vertices[1], prev);
                            for (uint32_t i = 2; i < count; ++i, out += 3) {
                                sl_ninja_screen_vertex cur;
                                xform_v(vertices[i], cur);
                                out[0] = v0;
                                out[1] = prev;
                                out[2] = cur;
                                prev = cur;
                            }
                        }
                    } else if (pos_id) {
                        std::memcpy(out, vertices, size_t{count} * sizeof(sl_ninja_screen_vertex));
                    } else {
                        for (uint32_t i = 0; i < count; ++i)
                            xform_v(vertices[i], out[i]);
                    }
                    ++screen->stats.draws;
                    return SL_OK;
                }
            }
        }
    }

    sl_ninja_screen_state scratch;
    if (!screen || !frame || !state || !vertices || count > max_vertices || !takes(p, count) ||
        !(state = SL_SIZED_READ_GROWN(sl_ninja_screen_state, swapped, state, &scratch)) || !valid(*state) ||
        (state->kind == SL_NINJA_SCREEN_OVER_SCENE && state->scene_view &&
         !screen->scene_inverse_of(*state->scene_view)))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_screen_state& s = *state;
    const bool lines = is_lines(p);

    // What draws nothing records nothing.
    GinjaKey key;
    const bool textured = reads_texture(s);
    if (!makes_one(p, count) || !(s.viewport.width > 0.0f) || !(s.viewport.height > 0.0f) || s.scissor.width == 0 ||
        s.scissor.height == 0 || (!lines && s.cull == SL_GX_CULL_ALL) ||
        screen->cached_key_of(s, textured, lines, key) != sonar::ninja::Outcome::draws) {
        ++screen->stats.empty;
        return SL_OK;
    }

    // The fill rule first, by the view's area alone, then the marks; a backdrop keeps its shape.
    // Reuse the game_2d view_desc when fills is false and place resolves to game_2d so sl_gx_projection_to_core runs
    // once instead of twice per quad.
    const sl_mat44& proj = screen->projection_of(s);
    const bool pos_identity = is_identity(s.position);
    const bool quad_fill_candidate =
        !is_backdrop(s) && count == 4 &&
        (p == SL_NINJA_SCREEN_QUADS || p == SL_NINJA_SCREEN_TRIANGLE_FAN || p == SL_NINJA_SCREEN_TRIANGLE_STRIP);
    const Placed game_2d_where = quad_fill_candidate ? placed(s, Place::game_2d) : Placed{};
    const sl_view_desc game_2d_view = quad_fill_candidate ? view_of(s, game_2d_where, proj) : sl_view_desc{};
    const bool fills = quad_fill_candidate && fills_frame(game_2d_view, s.position, pos_identity, vertices,
                                                          screen->frame_width, screen->frame_height);
    const Place place = place_of(s, fills);
    const Placed where = (quad_fill_candidate && place == Place::game_2d) ? game_2d_where : placed(s, place);
    const sl_view_desc view = (quad_fill_candidate && place == Place::game_2d) ? game_2d_view : view_of(s, where, proj);
    const bool text = s.text != 0;
    const bool unordered = s.unordered != 0;
    sl_texture_binding binding{};
    if (textured) {
        binding.texture = s.texture;
        binding.sampler = s.sampler;
    }

    // GX's transform of each position by the position matrix, into the scene's world for a draw in its eye space, or
    // scaled about the point of the scene the draw is at; the color and coordinate as handed.
    About about;
    if (place == Place::in_scene) {
        screen->display();
        about = about_of(s, s.ui_scale ? s.ui_scale : screen->display_ui, screen->display_reach);
    }
    const bool scene_space = in_scene_space(s, where);
    const sl_mat34 m = scene_space ? sonar::ninja::multiply(screen->scene_inverse, s.position) : s.position;
    const bool m_identity = scene_space ? is_identity(m) : pos_identity;
    const uint32_t n = expanded(p, count);
    const auto transform_vertex = [&](const sl_ninja_screen_vertex& v, sl_ninja_screen_vertex& o) {
        if (m_identity) {
            o.position[0] = v.position[0];
            o.position[1] = v.position[1];
            o.position[2] = v.position[2];
        } else {
            o.position[0] =
                m.m[0][0] * v.position[0] + m.m[0][1] * v.position[1] + m.m[0][2] * v.position[2] + m.m[0][3];
            o.position[1] =
                m.m[1][0] * v.position[0] + m.m[1][1] * v.position[1] + m.m[1][2] * v.position[2] + m.m[1][3];
            o.position[2] =
                m.m[2][0] * v.position[0] + m.m[2][1] * v.position[1] + m.m[2][2] * v.position[2] + m.m[2][3];
        }
        if (about.on) {
            const double z = o.position[2], toward = 1.0 - about.keep;
            o.position[0] = static_cast<float>(about.keep * o.position[0] + toward * (about.x0 + about.xz * z));
            o.position[1] = static_cast<float>(about.keep * o.position[1] + toward * (about.y0 + about.yz * z));
        }
        std::memcpy(o.color, v.color, sizeof o.color);
        o.uv[0] = v.uv[0];
        o.uv[1] = v.uv[1];
    };
    const auto transform_into = [&](sl_ninja_screen_vertex* out) {
        if (p == SL_NINJA_SCREEN_QUADS) {
            if (m_identity && !about.on) {
                for (uint32_t q = 0; q < count; q += 4, out += 6) {
                    out[0] = vertices[q + 0];
                    out[1] = vertices[q + 1];
                    out[2] = vertices[q + 2];
                    out[3] = vertices[q + 0];
                    out[4] = vertices[q + 2];
                    out[5] = vertices[q + 3];
                }
            } else {
                for (uint32_t q = 0; q < count; q += 4, out += 6) {
                    sl_ninja_screen_vertex tv[4];
                    transform_vertex(vertices[q + 0], tv[0]);
                    transform_vertex(vertices[q + 1], tv[1]);
                    transform_vertex(vertices[q + 2], tv[2]);
                    transform_vertex(vertices[q + 3], tv[3]);
                    out[0] = tv[0];
                    out[1] = tv[1];
                    out[2] = tv[2];
                    out[3] = tv[0];
                    out[4] = tv[2];
                    out[5] = tv[3];
                }
            }
            return;
        }
        if (p == SL_NINJA_SCREEN_TRIANGLE_STRIP) {
            sl_ninja_screen_vertex prev0, prev1;
            transform_vertex(vertices[0], prev0);
            transform_vertex(vertices[1], prev1);
            for (uint32_t i = 2; i < count; ++i, out += 3) {
                sl_ninja_screen_vertex cur;
                transform_vertex(vertices[i], cur);
                if ((i & 1u) == 0) {
                    out[0] = prev0;
                    out[1] = prev1;
                    out[2] = cur;
                } else {
                    out[0] = prev1;
                    out[1] = prev0;
                    out[2] = cur;
                }
                prev0 = prev1;
                prev1 = cur;
            }
            return;
        }
        if (p == SL_NINJA_SCREEN_TRIANGLE_FAN) {
            sl_ninja_screen_vertex v0, prev;
            transform_vertex(vertices[0], v0);
            transform_vertex(vertices[1], prev);
            for (uint32_t i = 2; i < count; ++i, out += 3) {
                sl_ninja_screen_vertex cur;
                transform_vertex(vertices[i], cur);
                out[0] = v0;
                out[1] = prev;
                out[2] = cur;
                prev = cur;
            }
            return;
        }
        if (p == SL_NINJA_SCREEN_TRIANGLES || p == SL_NINJA_SCREEN_LINES) {
            if (m_identity && !about.on) {
                std::memcpy(out, vertices, size_t{count} * sizeof(sl_ninja_screen_vertex));
            } else {
                for (uint32_t i = 0; i < count; ++i)
                    transform_vertex(vertices[i], out[i]);
            }
            return;
        }
        for (uint32_t i = 0; i < n; ++i)
            transform_vertex(vertices[source_of(p, i)], out[i]);
    };

    // A backdrop that fills the display's columns past the frame's sides (screen_backdrop.hpp) is made first, its
    // own vertices then what it adds, so that the run takes the whole.
    sonar::ninja::Backdrop reach;
    if (place == Place::backdrop && s.kind != SL_NINJA_SCREEN_BACKDROP) {
        screen->display();
        reach = sonar::ninja::backdrop_of(s.kind, s.orthographic != 0, s.projection, view.viewport, screen->frame_width,
                                          screen->display_reach);
    }
    const uint32_t bound = sonar::ninja::backdrop_bound(reach, lines, n);
    uint32_t total = n;
    if (bound != 0) {
        if (!screen->backdrop.resize_uninitialized(size_t{n} + bound))
            return SL_ERROR_OUT_OF_MEMORY;
        sl_ninja_screen_vertex* made = screen->backdrop.data();
        transform_into(made);
        total = n + sonar::ninja::backdrop_extend(reach, lines, made, n, made + n);
    }

    // A draw of the open run's view, material, texture and kind joins it; any other closes it.
    sl_result result = SL_OK;
    sl_ninja_screen::Run& run = screen->run;
    if (run.open &&
        (run.frame != frame || run.lines != lines || !(run.key == key) || !same_binding(run.binding, binding) ||
         !same_view(run.view, view) || run.place != place || run.anchor != where.draws || run.text != text ||
         run.unordered != unordered || run.vertices.size() + total > max_run))
        result = screen->close_run();
    if (!run.open) {
        if (!run.vertices.reserve(total))
            return SL_ERROR_OUT_OF_MEMORY;
        run.open = true;
        run.frame = frame;
        run.view = view;
        run.key = key;
        run.binding = binding;
        run.lines = lines;
        run.place = place;
        run.anchor = where.draws;
        run.text = text;
        run.unordered = unordered;
        run.fast_ok = ((place == Place::game_2d || place == Place::over_scene || place == Place::backdrop) && !lines &&
                       bound == 0 && !about.on && state->struct_size == sizeof(sl_ninja_screen_state));
        if (run.fast_ok) {
            run.fast_state = s;
            run.fast_pos_identity = m_identity;
            run.fast_raw_pos_identity = pos_identity;
            run.fast_scene_space = scene_space;
            run.fast_m = m;
            if (scene_space)
                run.fast_scene_view = *s.scene_view;
        }
    }
    const size_t at = run.vertices.size();
    if (!run.vertices.resize_uninitialized(at + total)) {
        if (at == 0)
            run.open = false;
        return SL_ERROR_OUT_OF_MEMORY;
    }
    if (bound != 0)
        std::memcpy(run.vertices.data() + at, screen->backdrop.data(), sizeof(sl_ninja_screen_vertex) * total);
    else
        transform_into(run.vertices.data() + at);
    ++screen->stats.draws;
    return result;
}

sl_result sl_ninja_screen_draw_world(sl_ninja_screen* screen, sl_frame* frame, sl_view view,
                                     const sl_ninja_screen_world* world, const sl_ninja_screen_state* state,
                                     sl_ninja_screen_primitive primitive, const sl_ninja_screen_vertex* vertices,
                                     uint32_t count) {
    sl_ninja_screen_state scratch;
    sl_ninja_screen_world world_scratch;
    sl_ninja_screen_tev tev_scratch;
    const sl_ninja_screen_tev* tev = nullptr;
    sonar::ninja::Given given;
    const uint32_t p = primitive_of(primitive);
    if (!screen || !frame || !world || !state || !vertices || view.id == 0 || count > max_vertices ||
        !takes(p, count) || !(state = SL_SIZED_READ_GROWN(sl_ninja_screen_state, swapped, state, &scratch)) ||
        !valid(*state) || !(world = SL_SIZED_READ_GROWN(sl_ninja_screen_world, tev, world, &world_scratch)) ||
        class_of(world->cls) > SL_DRAW_CLASS_HUD ||
        (world->tev &&
         (!(tev = SL_SIZED_READ(sl_ninja_screen_tev, world->tev, &tev_scratch)) || !valid_tev(*tev, given))))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_mat34 inverse = sl_mat34_identity();
    if (world->view && !sonar::ninja::invert(*world->view, inverse))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_screen_state& s = *state;
    const bool lines = is_lines(p);

    // What draws nothing records nothing, as sl_ninja_screen_draw's; with a tev, also a map it samples without a
    // texture.
    GinjaKey key;
    WorldTev* drawn = nullptr;
    if (!makes_one(p, count) || !(s.viewport.width > 0.0f) || !(s.viewport.height > 0.0f) || s.scissor.width == 0 ||
        s.scissor.height == 0 || (!lines && s.cull == SL_GX_CULL_ALL) ||
        key_of(s, reads_texture(s), lines, key) != sonar::ninja::Outcome::draws ||
        (tev && !tev_of(*tev, given, s, key, *(drawn = &screen->tev)))) {
        ++screen->stats.empty;
        return SL_OK;
    }
    if (tev) {
        // The world as read, its tev the copy read.
        sl_ninja_screen_world w = *world;
        w.tev = tev;
        return screen->record_world(frame, view, w, inverse, s, key, drawn, p, vertices, count);
    }
    return screen->record_world(frame, view, *world, inverse, s, key, nullptr, p, vertices, count);
}

sl_result sl_ninja_screen_flush(sl_ninja_screen* screen) {
    if (!screen)
        return SL_ERROR_INVALID_ARGUMENT;
    return screen->flush();
}

void sl_ninja_screen_end_frame(sl_ninja_screen* screen) {
    if (!screen)
        return;
    (void)screen->flush();
    screen->end_frame();
    sl_ninja_draw_advance(screen->draw);
}

sl_result sl_ninja_screen_get_stats(const sl_ninja_screen* screen, sl_ninja_screen_stats* out) {
    if (!out || !SL_SIZED_CHECK(sl_ninja_screen_stats, out))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_screen_stats stats = screen ? screen->stats : sl_ninja_screen_stats{};
    SL_SIZED_WRITE(sl_ninja_screen_stats, out, stats);
    return screen ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}
