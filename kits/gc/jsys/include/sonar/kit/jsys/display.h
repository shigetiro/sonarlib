// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JSystem's JFWDisplay on the kit: the clear of the EFB that the frame draws into, recorded as core's view, for any
   JSystem game. JFWDisplay clears the whole EFB in two ways: its copy to the XFB clears it for the next frame, to the
   copy's clear color and z, and clearEfb clears it when there is no copy. A port's seam file, which substitutes
   JFWDisplay.cpp, keeps JFWDisplay's frame logic and members and hands the kit the values GX was handed; the game's
   code calls no kit.

   The clear is a view of its own on the frame's main target with no draws: an identity view and projection, no
   viewport and no scissor (the whole target), id 0, anchored SL_ANCHOR_STRETCH so a wider display is cleared to its
   edges, which clears color and depth (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH) to the values the EFB holds after
   the clear at its pixel format's precision (sl_gx_efb_values). Record it before the frame's other views. Game
   thread, as the render module's frames are. */
#ifndef SONAR_KIT_JSYS_DISPLAY_H
#define SONAR_KIT_JSYS_DISPLAY_H

#include <sonar/config.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Clears frame's main target to color (red, green, blue and alpha) and z (24 bits; the bits above are ignored) at
    pixel_format's precision, the EFB's format at the clear. SL_ERROR_BUSY when the render module refuses the view,
    with nothing recorded. SL_ERROR_INVALID_ARGUMENT for a NULL frame or color, or a pixel format other than
    SL_GX_PF_RGB8_Z24, SL_GX_PF_RGBA6_Z24 and SL_GX_PF_RGB565_Z16, the formats of an EFB a frame draws into. Game
    thread. */
SL_API sl_result sl_jsys_display_clear(sl_frame* frame, sl_gx_pixel_format pixel_format, const uint8_t color[4],
                                       uint32_t z);

SL_EXTERN_C_END

#endif
