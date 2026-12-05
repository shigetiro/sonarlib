// SPDX-License-Identifier: GPL-3.0-or-later
// A backdrop's reach past the console's frame on a wider display (ninja/screen.h, SL_NINJA_SCREEN_BACKDROP and the
// kinds after it): the frame's columns the display shows, through a draw's orthographic projection and viewport, and
// the triangles that fill them, each copied a frame's width over or mirrored about the frame's side, or its edges on
// the frame's sides swept to the display's. The screen draws (screen.cpp) append them to the draw's own; tested apart.
#pragma once

#include <sonar/kit/ninja/screen.h>
#include <sonar/math.h>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::ninja {

// How a backdrop fills the display's columns past the frame's sides: as drawn, copied a frame's width over, mirrored
// about each side, or its edges on the sides swept to the display's.
enum class Reach : uint8_t { as_drawn, repeated, mirrored, held };

// A backdrop draw's reach: the frame's column of the eye's x, offset + scale x, the frame's width, and the frame's
// columns low to high that the display shows. Its reach is Reach::as_drawn where there is nothing to fill.
struct Backdrop {
    Reach reach = Reach::as_drawn;
    double scale = 1.0, offset = 0.0;
    double width = 0.0;
    double low = 0.0, high = 0.0;
};

// The reach of a draw of kind (an sl_ninja_screen_kind) through GX's projection, of the orthographic type or not, and
// the view's viewport, on a frame width columns wide whose display shows display_reach of its width: a stretched view
// draws the frame's column f at the display's display_reach c + f - c, c the viewport's middle, within the viewport's
// clip x of -display_reach to display_reach. As drawn for a kind of no reach, a perspective projection, one that puts
// no x on the screen, and a display no wider than the frame.
Backdrop backdrop_of(uint32_t kind, bool orthographic, const sl_mat44& projection, const sl_viewport& viewport,
                     uint32_t width, double display_reach);

// At most the vertices backdrop_extend adds to n vertices of triangles, or of lines.
uint32_t backdrop_bound(const Backdrop& b, bool lines, uint32_t n);

// Appends to out, which holds backdrop_bound's, what fills the display's columns past the frame's sides for the n
// vertices in, triangles or lines in the eye's space, and returns how many it appended:
// - repeated: each primitive again at each whole frame's width over, f + k width, where it shows;
// - mirrored: each copy k an odd one mirrored about the frame's side between it and the frame, (k + 1) width - f,
//   its winding kept, and an even one moved, where it shows;
// - held: of triangles, each edge on the draw's leftmost or rightmost column, within a column of it, where the draw
//   reaches that side of the frame, swept to the display's side as two triangles of its two vertices' colours and
//   coordinates, their winding the triangle's; lines add nothing.
// The added vertices are the triangle's or line's but for the eye's x.
uint32_t backdrop_extend(const Backdrop& b, bool lines, const sl_ninja_screen_vertex* in, uint32_t n,
                         sl_ninja_screen_vertex* out);

} // namespace sonar::ninja
