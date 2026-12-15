// SPDX-License-Identifier: GPL-3.0-or-later
// Where a display puts a view: its anchor's columns and rows and the UI scale, and the render scale and target a
// window asks for, as functions of numbers alone. The GPU sink draws by them.
#pragma once

#include "runtime/letterbox.hpp"

#include <sonar/render.h>

#include <algorithm>
#include <cstdint>

namespace sonar::render {

constexpr uint32_t min_ui_scale = 50; // percent
constexpr uint32_t max_ui_scale = 150;
// The game's own size, which only what stands at a corner is drawn past.
constexpr uint32_t game_ui_scale = 100;
constexpr uint32_t max_size = 16384; // the main target's largest side, which every backend can make

// An anchor's column, SL_ANCHOR_CENTER to SL_ANCHOR_STRETCH in a valid one, and its rows.
constexpr uint32_t anchor_column(uint32_t anchor) { return anchor & 0xFu; }
constexpr uint32_t anchor_rows = SL_ANCHOR_TOP | SL_ANCHOR_BOTTOM;
// A column anchor, with at most one row and no other bit.
constexpr bool anchor_valid(uint32_t anchor) {
    return anchor_column(anchor) <= SL_ANCHOR_STRETCH && !(anchor & ~(0xFu | anchor_rows)) &&
           (anchor & anchor_rows) != anchor_rows;
}
// Whether a valid anchor is a corner: left or right, and top or bottom.
constexpr bool anchor_corner(uint32_t anchor) {
    const uint32_t column = anchor_column(anchor);
    return (column == SL_ANCHOR_LEFT || column == SL_ANCHOR_RIGHT) && (anchor & anchor_rows) != 0;
}

// The logical width of a display of aspect ratio aspect_width : aspect_height at the logical height: the logical
// width plus the nearest even number of columns, or the logical width when the ratio is not wider (or 0 : 0).
constexpr uint64_t display_width(uint32_t width, uint32_t height, uint32_t aspect_width, uint32_t aspect_height) {
    if (!aspect_width || !aspect_height)
        return width;
    const uint64_t wide = uint64_t{height} * aspect_width, narrow = uint64_t{width} * aspect_height;
    if (wide <= narrow)
        return width;
    return width + (wide - narrow + aspect_height) / (2 * uint64_t{aspect_height}) * 2;
}

// The render scale a followed window asks for, of a logical frame `height` rows tall whose letterbox in the window
// is `rows` pixels tall. With the supersampling factor at 1, or 0, it is the render scale setting, or for 0 the
// smallest at which the target's rows cover the letterbox's, held to `most`, the most the logical size allows.
// Above 1 the setting is not read: it is the smallest at which they cover the factor times the letterbox's rows,
// held to `most` and to `fits`, the most at which the display's columns fit a target, and never below the scale
// the window takes with the factor off, where the aspect gives way as it does then.
constexpr uint32_t window_scale(uint32_t height, uint32_t rows, uint32_t render_scale, uint32_t supersampling,
                                uint32_t most, uint32_t fits) {
    const auto covering = [height, most](uint64_t covered) {
        return static_cast<uint32_t>(std::clamp<uint64_t>((covered + height - 1) / height, 1, most));
    };
    if (supersampling <= 1)
        return render_scale ? std::clamp(render_scale, uint32_t{1}, most) : covering(rows);
    return std::max(std::min(covering(uint64_t{supersampling} * rows), fits), covering(rows));
}

// The main target a followed window asks for at the render scale 0 or with supersampling, of a display of `display`
// logical columns and `height` rows at the whole scale `scale` window_scale gave: the window's box, the display
// letterboxed in it, at the box's own size, or with supersampling the largest whole multiple of it, from the factor
// down, whose rows are within the scale's and whose columns are within max_size. The whole-scale target,
// display * scale by height * scale, when the box is smaller than the display on either side or no multiple fits.
// The box is the target's letterbox in the window as well, at the same place.
struct TargetSize {
    uint32_t width = 0, height = 0;
    bool operator==(const TargetSize&) const = default;
};
inline TargetSize followed_target(uint32_t display, uint32_t height, uint32_t window_width, uint32_t window_height,
                                  uint32_t supersampling, uint32_t scale) {
    const TargetSize whole{display * scale, height * scale};
    const Letterbox box = letterbox(display, height, window_width, window_height);
    if (box.width < display || box.height < height)
        return whole;
    for (uint32_t f = std::max(supersampling, uint32_t{1}); f >= 1; --f)
        if (uint64_t{f} * box.height <= uint64_t{height} * scale && uint64_t{f} * box.width <= max_size)
            return {f * box.width, f * box.height};
    return whole;
}

// The display a view is placed on, in logical pixels.
struct Display {
    uint32_t width = 0, height = 0; // the logical size
    uint32_t columns = 0;           // the display's: the logical width plus an even number
    uint32_t ui_scale = 100;        // percent, min_ui_scale to max_ui_scale
};

// The UI scale what is placed by an anchor takes: the display's at a corner, and elsewhere at most the game's own size,
// so that centered menus and dialogs never grow past the console's share of the height, nor edges into the corners.
constexpr uint32_t anchor_ui_scale(const Display& on, uint32_t anchor) {
    return anchor_corner(anchor) ? on.ui_scale : std::min(on.ui_scale, game_ui_scale);
}

// Where a view's logical frame stands on the display. Stretched, its columns are the display's over the logical
// width as wide. Otherwise the frame is drawn at `percent` about a point of it held on the display, each given
// doubled so that a middle is whole: a logical column x is drawn at the display's column
// (held_x2 * 100 + (2 x - pivot_x2) * percent) / 200, and rows alike. At 100 that is x + offset().
struct Place {
    bool stretched = false;
    uint32_t percent = 100;
    int64_t held_x2 = 0, pivot_x2 = 0;
    int64_t held_y2 = 0, pivot_y2 = 0;

    // Where a logical column and row stand, in 200ths of a logical pixel.
    constexpr int64_t column200(int64_t x) const { return held_x2 * 100 + (2 * x - pivot_x2) * percent; }
    constexpr int64_t row200(int64_t y) const { return held_y2 * 100 + (2 * y - pivot_y2) * percent; }
    // The columns the frame moves right at 100: whole, since the display adds an even number and a view's offset
    // is whole.
    constexpr int64_t offset() const { return (held_x2 - pivot_x2) / 2; }
    // At 100 a column and a row are moved by exact half-pixel steps (whole numbers for the whole frame).
    constexpr double column(double x) const {
        return percent == 100 ? x + static_cast<double>(held_x2 - pivot_x2) * 0.5
                              : (static_cast<double>(held_x2) * 100.0 +
                                 (2.0 * x - static_cast<double>(pivot_x2)) * static_cast<double>(percent)) /
                                    200.0;
    }
    constexpr double row(double y) const {
        return percent == 100 ? y + static_cast<double>(held_y2 - pivot_y2) * 0.5
                              : (static_cast<double>(held_y2) * 100.0 +
                                 (2.0 * y - static_cast<double>(pivot_y2)) * static_cast<double>(percent)) /
                                    200.0;
    }
};

// Whether a view's own UI scale (sl_view_desc::ui_scale) is one it is drawn at: 0, the display's rule, or the
// setting's range.
constexpr bool view_ui_scale_valid(uint32_t percent) {
    return percent == 0 || (percent >= min_ui_scale && percent <= max_ui_scale);
}

// A view of the game's 2D's own UI scale and offset (sl_view_desc::ui_scale, ui_offset_x and ui_offset_y): a scale of
// 0, or one out of range, is the display's rule, and the offset moves it by whole logical pixels after its scale.
struct ViewScale {
    uint32_t percent = 0;
    int32_t x = 0, y = 0;
};

// Whether a view's tile is a non-empty sub-rectangle of the logical frame (sl_view_desc::tile).
constexpr bool tile_valid(const sl_rect& tile) { return tile.width > 0 && tile.height > 0; }

// The place of a view of a valid anchor: a left or right one against the display's edge (or its tile's proportionally
// widened edge), a centered one in its middle. A view of the game's 2D (SL_VIEW_2D) is drawn at the UI scale about its
// anchor's column and row, above 100 only at a corner (anchor_ui_scale), or at its own (`own`), then moved by its
// offset. Any other is at its size, its rows where they are.
constexpr Place place(const Display& on, uint32_t anchor, bool two_d, ViewScale own = {}, sl_rect tile = {}) {
    const uint32_t column = anchor_column(anchor);
    Place at;
    if (column == SL_ANCHOR_STRETCH) {
        at.stretched = true;
        return at;
    }
    const bool tiled = tile_valid(tile) && on.width > 0;
    const int64_t tx0 = tiled ? int64_t{tile.x} : 0;
    const int64_t tw = tiled ? int64_t{tile.width} : int64_t{on.width};
    const int64_t ty0 = tiled ? int64_t{tile.y} : 0;
    const int64_t th = tiled ? int64_t{tile.height} : int64_t{on.height};
    const int64_t left_x2 = tiled ? (2 * tx0 * int64_t{on.columns} + int64_t{on.width} / 2) / int64_t{on.width} : 0;
    const int64_t right_x2 = tiled ? (2 * (tx0 + tw) * int64_t{on.columns} + int64_t{on.width} / 2) / int64_t{on.width}
                                   : 2 * int64_t{on.columns};
    const int64_t mid_x2 = tiled ? ((2 * tx0 + tw) * int64_t{on.columns} + int64_t{on.width} / 2) / int64_t{on.width}
                                 : int64_t{on.columns};
    if (column == SL_ANCHOR_RIGHT) {
        at.held_x2 = right_x2;
        at.pivot_x2 = 2 * (tx0 + tw);
    } else if (column == SL_ANCHOR_LEFT) {
        at.held_x2 = left_x2;
        at.pivot_x2 = 2 * tx0;
    } else {
        at.held_x2 = mid_x2;
        at.pivot_x2 = 2 * tx0 + tw;
    }
    if (!two_d)
        return at;
    at.percent = own.percent && view_ui_scale_valid(own.percent) ? own.percent : anchor_ui_scale(on, anchor);
    // The display adds no rows, so a row is held where it is.
    at.held_y2 = at.pivot_y2 = (anchor & SL_ANCHOR_TOP)      ? 2 * ty0
                               : (anchor & SL_ANCHOR_BOTTOM) ? 2 * (ty0 + th)
                                                             : 2 * ty0 + th;
    at.held_x2 += 2 * int64_t{own.x};
    at.held_y2 += 2 * int64_t{own.y};
    return at;
}

// How a draw in a stretched view is moved in clip space, where x from -1 to 1 spans the view's widened viewport
// and y from 1 down to -1 its rows: x' = a x + b w, and with `rows` y' = s y + r w, w times so perspective draws
// move on screen alike. Stretched, the draw is left as the game drew it.
struct DrawPlace {
    bool stretched = false;
    float a = 1.0f, b = 0.0f;
    bool rows = false;
    float s = 1.0f, r = 0.0f;
};

// The place of a draw of a valid anchor in a stretched view. Centered, it is the widened projection's: its shape
// kept, in the viewport's middle. Left or right, it keeps its shape at the UI scale against that edge of the
// widened viewport, which is the display's where the viewport is the frame's whole width, above 100 only at a corner
// (anchor_ui_scale). The scale holds the viewport's top, middle or bottom row, as the anchor's row says.
constexpr DrawPlace draw_place(const Display& on, uint32_t anchor) {
    const uint32_t column = anchor_column(anchor);
    DrawPlace to;
    if (column == SL_ANCHOR_STRETCH) {
        to.stretched = true;
        return to;
    }
    // The logical width is the middle `a` of the widened viewport's.
    const float a = static_cast<float>(on.width) / static_cast<float>(on.columns);
    to.a = a;
    if (column == SL_ANCHOR_CENTER)
        return to;
    const bool left = column == SL_ANCHOR_LEFT;
    const uint32_t percent = anchor_ui_scale(on, anchor);
    if (percent == 100) {
        to.b = left ? a - 1.0f : 1.0f - a;
        return to;
    }
    const float s = static_cast<float>(percent) / 100.0f;
    to.a = a * s;
    to.b = left ? to.a - 1.0f : 1.0f - to.a;
    to.rows = true;
    to.s = s;
    to.r = (anchor & SL_ANCHOR_TOP) ? 1.0f - s : (anchor & SL_ANCHOR_BOTTOM) ? s - 1.0f : 0.0f;
    return to;
}

// Where a view of the game's 2D whose content reaches the frame's left or right edge (SL_VIEW_EDGES) is drawn on a
// display wider than the logical frame, at its place `at`, of a viewport from logical column x0 to x1. Its viewport
// is the display's columns, where a clip x from -1 to 1 lands on columns 0 to on.columns, and `fold` moves its draws'
// clip x there as `at` places them, as draw_place's does a stretched view's draws. In that clip x, `left` and `right`
// are the frame's edges and `pixel` a logical pixel, by which edge_x moves the vertices at the edges.
struct EdgesPlace {
    DrawPlace fold;
    float left = -1.0f, right = 1.0f, pixel = 0.0f;
};
constexpr EdgesPlace edges_place(const Display& on, const Place& at, double x0, double x1, sl_rect tile = {}) {
    const bool tiled = tile_valid(tile) && on.width > 0;
    const double tx0 = tiled ? static_cast<double>(tile.x) : 0.0;
    const double tx1 =
        tiled ? static_cast<double>(tile.x) + static_cast<double>(tile.width) : static_cast<double>(on.width);
    const double dx0 = tiled ? tx0 * static_cast<double>(on.columns) / static_cast<double>(on.width) : 0.0;
    const double dx1 =
        tiled ? tx1 * static_cast<double>(on.columns) / static_cast<double>(on.width) : static_cast<double>(on.columns);
    const double span = dx1 - dx0;
    const double p0 = at.column(x0), p1 = at.column(x1);
    EdgesPlace e;
    e.fold.a = static_cast<float>((p1 - p0) / span);
    e.fold.b = static_cast<float>(((p0 + p1) - (dx0 + dx1)) / span);
    e.left = static_cast<float>(2.0 * (at.column(tx0) - dx0) / span - 1.0);
    e.right = static_cast<float>(2.0 * (at.column(tx1) - dx0) / span - 1.0);
    e.pixel = static_cast<float>(2.0 * at.percent / 100.0 / span);
    return e;
}
// A folded clip x at w of an edges view's vertex as its vertex shader moves it (ShaderVariant::edges): within one
// logical pixel of the frame's left or right edge, or past it, moved as far as that edge moves to the display's,
// and any other as it is. The shader's steps, in its order.
constexpr float edge_x(const EdgesPlace& e, float x, float w) {
    const float reach = e.pixel * w;
    const float from_left = x - e.left * w, from_right = x - e.right * w;
    const float at_left = std::min(from_left, 0.0f) - w, at_right = std::max(from_right, 0.0f) + w;
    return from_left <= reach ? at_left : from_right >= -reach ? at_right : x;
}

// Where the display's logical pixels land in a target being drawn: column c of the display at x0 + c * x_num / x_den,
// row r at y0 + r * y_num / y_den. What is placed in it is held to columns bound_x0 to bound_x1 and rows bound_y0 to
// bound_y1, the pixels the display covers there.
struct Mapping {
    int64_t x0 = 0, y0 = 0;
    int64_t x_num = 1, x_den = 1, y_num = 1, y_den = 1;
    int64_t bound_x0 = 0, bound_y0 = 0, bound_x1 = INT32_MAX, bound_y1 = INT32_MAX;
    bool operator==(const Mapping&) const = default;
};

// Pixels of a target: columns x to x + width, rows y to y + height.
struct PixelRect {
    int64_t x = 0, y = 0, width = 0, height = 0;
    bool operator==(const PixelRect&) const = default;
};

// Columns x0 to x1 and rows y0 to y1 of the logical size, at a place on a display, mapped: outward to whole pixels,
// then held to the mapping's bounds, which a corner drawn above 100 runs past on its far sides. A scissor must lie
// in its target: Vulkan refuses one that begins before it. In whole numbers: a place's columns and rows in 200ths of
// a logical pixel, which a UI scale's are whole in, and a stretched view's columns in display columns times the
// logical width.
constexpr PixelRect placed_rect(const Display& on, const Place& at, const Mapping& map, int64_t x0, int64_t y0,
                                int64_t x1, int64_t y1) {
    const int64_t a = at.stretched ? x0 * on.columns : at.column200(x0);
    const int64_t b = at.stretched ? x1 * on.columns : at.column200(x1);
    const int64_t x_den = map.x_den * (at.stretched ? int64_t{on.width} : 200), y_den = map.y_den * 200;
    const int64_t left = map.x0 + a * map.x_num / x_den, right = map.x0 + (b * map.x_num + x_den - 1) / x_den;
    const int64_t top = map.y0 + at.row200(y0) * map.y_num / y_den,
                  bottom = map.y0 + (at.row200(y1) * map.y_num + y_den - 1) / y_den;
    const int64_t l = std::clamp(left, map.bound_x0, map.bound_x1), r = std::clamp(right, l, map.bound_x1);
    const int64_t t = std::clamp(top, map.bound_y0, map.bound_y1), u = std::clamp(bottom, t, map.bound_y1);
    return {l, t, r - l, u - t};
}

// Whether two views' drawn logical areas (each viewport intersected with its scissor, when non-empty) overlap.
// Whole-frame viewports (width or height <= 0) with no scissor overlap everything.
inline bool view_bounds_overlap(const sl_view_desc& a, const sl_view_desc& b) {
    const auto span = [](const sl_view_desc& v, double& x0, double& y0, double& x1, double& y1) {
        const bool has_vp = v.viewport.width > 0.0f && v.viewport.height > 0.0f;
        x0 = has_vp ? double{v.viewport.x} : -1e12;
        y0 = has_vp ? double{v.viewport.y} : -1e12;
        x1 = has_vp ? double{v.viewport.x} + double{v.viewport.width} : 1e12;
        y1 = has_vp ? double{v.viewport.y} + double{v.viewport.height} : 1e12;
        if (v.scissor.width > 0) {
            const double sx0 = static_cast<double>(v.scissor.x), sy0 = static_cast<double>(v.scissor.y);
            const double sx1 = sx0 + static_cast<double>(v.scissor.width),
                         sy1 = sy0 + static_cast<double>(v.scissor.height);
            x0 = std::max(x0, sx0);
            y0 = std::max(y0, sy0);
            x1 = std::min(x1, sx1);
            y1 = std::min(y1, sy1);
        }
        return x0 < x1 && y0 < y1;
    };
    double ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
    if (!span(a, ax0, ay0, ax1, ay1) || !span(b, bx0, by0, bx1, by1))
        return false;
    return ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1;
}

} // namespace sonar::render
