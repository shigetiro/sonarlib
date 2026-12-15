// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JSystem's JUTResFont on the kit: glyphs on a page of the font's texture, in its GX encoding, drawn under J2D's
   current port (jsys/j2d.h) in the font's two colors, for any JSystem game. A port's seam file, which substitutes
   JUTResFont.cpp, keeps the font's members and arithmetic and hands the kit each glyph's corners, its page and the
   position matrix GX was handed; the game's code calls no kit.

   Runs. Glyphs recorded one after another into the same frame, on the same page, in the same colors and under the
   same port make a run, which the kit holds and records only when it closes: one view, as a J2D quad's (the game's
   2D, SL_VIEW_2D anchored SL_ANCHOR_CENTER, never the fill rule), one frame mesh with id 0 of position, color and
   texture coordinates, four vertices and six 16-bit indices a glyph, and one draw in the font's material, white,
   SL_DRAW_CLASS_UNKNOWN, SL_DRAW_TEXT, anchored at 0, with the page's texture in slot 0. The run closes when a J2D quad
   or lines is drawn, when the port or the colors change, when a glyph comes on another page (by its data pointer,
   format and size) or for another frame, when it holds 16384 glyphs, and at sl_jsys_j2d_flush and
   sl_jsys_j2d_end_frame. It must close before its frame is submitted.

   The material is setGX(color0, color1)'s two stages, at the object's output: stage 0 gives the lerp of the colors
   by the page's texel, black at 0 and white at 255, in color and alpha (C0, C1, TEXC and A0, A1, TEXA, the colors in
   REG0 and REG1); stage 1 multiplies it by the vertex color (ZERO, CPREV, RASC and ZERO, APREV, RASA). No cull, no
   depth test or write, unlit, and GX's blend of source alpha and one less source alpha, for alpha as for color.
   With black 0, 0, 0, 0 and white 255, 255, 255, 255, setGX()'s, it gives GX_MODULATE's texel times vertex color bit
   for bit, as core's lerp of 0 to 255 by c is c.

   The page is sampled as JUTResFont's texture object: clamped in both directions, linear in both filters, one
   level. The kit makes its native texture through a GX texture cache (sonar/fmt/gx/texture_cache.h), once per content
   hash, when a run first takes it. Game thread, as the render module's frames are. */
#ifndef SONAR_KIT_JSYS_FONT_H
#define SONAR_KIT_JSYS_FONT_H

#include <sonar/config.h>
#include <sonar/fmt/gx/texture.h>
#include <sonar/kit/jsys/j2d.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** A glyph's corner as JUTResFont hands it to GX. */
typedef struct sl_jsys_glyph_vertex {
    float x /**< the font's x, before the position matrix */, y /**< its y */, z; /**< its z */
    uint8_t color[4];                                                             /**< red, green, blue, alpha */
    float s /**< on the page: 0 to 1 across its width */, t; /**< on the page: 0 to 1 across its height */
} sl_jsys_glyph_vertex;

/** The colors the page's 0 and 255 become, setGX(color0, color1)'s, red, green, blue and alpha; setGX()'s are 0, 0,
    0, 0 and 255, 255, 255, 255, which the object starts with. A change closes the open run; the same colors leave it
    open. A NULL j2d, black or white is ignored. Game thread. */
SL_API void sl_jsys_font_colors(sl_jsys_j2d* j2d, const uint8_t black[4], const uint8_t white[4]);

/** A glyph of four corners in the font's order, the triangles 0-1-2 and 0-2-3, transformed by position, on page: one
    level of the font's texture in its GX encoding, the console's bytes. SL_OK when it joins a run, and when the port
    draws nothing (counted in empty, no run opened). SL_ERROR_INVALID_ARGUMENT for a NULL j2d, frame, position, page or
    corners, and for a page without data, of an unknown or a palette format (CI4, CI8 and CI14X2), of a size out of
    range, or of fewer bytes than sl_gx_texture_size gives; nothing recorded. SL_ERROR_BUSY, counted in refused, when
    the render module refuses the page's texture. SL_ERROR_OUT_OF_MEMORY when the kit cannot hold the run's vertices,
    nothing of the glyph recorded. A run the glyph closes that core refuses is counted in refused, and the glyph
    gives its own result, as a quad or lines that close one do. Game thread. */
SL_API sl_result sl_jsys_font_glyph(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                                    const sl_gx_texture* page, const sl_jsys_glyph_vertex corners[4]);

SL_EXTERN_C_END

#endif
