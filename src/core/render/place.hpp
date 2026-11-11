// Where a display puts a view: its anchor's columns and rows, the safe area and the UI scale, and the render scale
// and target a window asks for, as functions of numbers alone (docs/rendering.md, Logical coordinates, resolution
// and widescreen). The GPU sink draws by them.
#pragma once

#include "runtime/letterbox.hpp"

#include <sonar/render.h>

#include <algorithm>
#include <cstdint>

namespace sonar::render {

constexpr uint32_t min_ui_scale = 50; // percent
constexpr uint32_t max_ui_scale = 100;
constexpr uint32_t max_size = 16384; // the main target's largest side, which every backend can make

// An anchor's column, SL_ANCHOR_CENTER to SL_ANCHOR_STRETCH in a valid one, and its rows.
constexpr uint32_t anchor_column(uint32_t anchor) { return anchor & 0xFu; }
constexpr uint32_t anchor_rows = SL_ANCHOR_TOP | SL_ANCHOR_BOTTOM;
// A column anchor, with at most one row and no other bit.
constexpr bool anchor_valid(uint32_t anchor) {
    return anchor_column(anchor) <= SL_ANCHOR_STRETCH && !(anchor & ~(0xFu | anchor_rows)) &&
           (anchor & anchor_rows) != anchor_rows;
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

// The safe area's logical columns on a display of `display` columns: a display's of its ratio, at most this
// display's, which 0 : 0 asks for. Like the display it adds an even number to the logical width, so it is centered
// on whole columns.
constexpr uint32_t safe_columns(uint32_t width, uint32_t height, uint32_t display, uint32_t aspect_width,
                                uint32_t aspect_height) {
    if (!aspect_width || !aspect_height)
        return display;
    return static_cast<uint32_t>(
        std::min<uint64_t>(display_width(width, height, aspect_width, aspect_height), display));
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
    uint32_t safe = 0;              // the safe area's, from the logical width to the display's
    uint32_t ui_scale = 100;        // percent, min_ui_scale to max_ui_scale
};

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
    // The columns the frame moves right at 100: whole, since the display and the safe area add even numbers.
    constexpr int64_t offset() const { return (held_x2 - pivot_x2) / 2; }
    // At 100 a column is moved by a whole number and a row stays, with no arithmetic that could round.
    constexpr double column(double x) const {
        return percent == 100 ? x + static_cast<double>(offset())
                              : (static_cast<double>(held_x2) * 100.0 +
                                 (2.0 * x - static_cast<double>(pivot_x2)) * static_cast<double>(percent)) /
                                    200.0;
    }
    constexpr double row(double y) const {
        return percent == 100 ? y
                              : (static_cast<double>(held_y2) * 100.0 +
                                 (2.0 * y - static_cast<double>(pivot_y2)) * static_cast<double>(percent)) /
                                    200.0;
    }
};

// The place of a view of a valid anchor. A view of the game's 2D (SL_VIEW_2D) is drawn at the UI scale about its
// anchor's column and row, a left or right one held at the safe area's edge. Any other is at its size, a left or
// right one against the display's edge, its rows where they are.
constexpr Place place(const Display& on, uint32_t anchor, bool two_d) {
    const uint32_t column = anchor_column(anchor);
    Place at;
    if (column == SL_ANCHOR_STRETCH) {
        at.stretched = true;
        return at;
    }
    const int64_t width2 = 2 * int64_t{on.width}, display2 = 2 * int64_t{on.columns};
    // Twice the safe area's left edge, or the display's for a view that is not 2D.
    const int64_t left2 = two_d ? int64_t{on.columns} - on.safe : 0;
    if (column == SL_ANCHOR_LEFT) {
        at.held_x2 = left2;
    } else if (column == SL_ANCHOR_RIGHT) {
        at.held_x2 = display2 - left2;
        at.pivot_x2 = width2;
    } else {
        at.held_x2 = on.columns;
        at.pivot_x2 = on.width;
    }
    if (!two_d)
        return at;
    at.percent = on.ui_scale;
    // The display adds no rows, so a row is held where it is.
    at.held_y2 = at.pivot_y2 = (anchor & SL_ANCHOR_TOP)      ? 0
                               : (anchor & SL_ANCHOR_BOTTOM) ? 2 * int64_t{on.height}
                                                             : int64_t{on.height};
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

// The place of a draw of a valid anchor in a stretched view whose viewport is view_width logical columns from
// view_x. Centered, it is the widened projection's: its shape kept, in the viewport's middle. Left or right, it
// keeps its shape at the UI scale against that edge of the viewport, where the frame stretched across the safe
// area in place of the display puts the edge: one at the frame's side is in by the safe area's whole margin, and
// one at the frame's middle by none. The scale holds the viewport's top, middle or bottom row, as the anchor's row
// says. With the safe area at the display and the scale at 100 the arithmetic is a display's that has neither.
constexpr DrawPlace draw_place(const Display& on, uint32_t anchor, float view_x, float view_width) {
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
    if (on.ui_scale == 100 && on.safe == on.columns) {
        to.b = left ? a - 1.0f : 1.0f - a;
        return to;
    }
    const float s = static_cast<float>(on.ui_scale) / 100.0f;
    // The safe area's two margins, of the display, over the viewport's share of the frame's width: what the frame's
    // own edge moves in by, in clip x. An edge e columns into the frame moves by 1 - 2 e / width of it.
    const float width = static_cast<float>(on.width);
    const float margin = view_width > 0.0f
                             ? static_cast<float>(on.columns - on.safe) / (static_cast<float>(on.columns) * view_width)
                             : 0.0f;
    to.a = a * s;
    to.b = left ? to.a - 1.0f + margin * (width - 2.0f * view_x)
                : 1.0f - to.a - margin * (2.0f * (view_x + view_width) - width);
    if (on.ui_scale != 100) {
        to.rows = true;
        to.s = s;
        to.r = (anchor & SL_ANCHOR_TOP) ? 1.0f - s : (anchor & SL_ANCHOR_BOTTOM) ? s - 1.0f : 0.0f;
    }
    return to;
}

} // namespace sonar::render
