// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   A display-list command as emu64 reads it. The port widens the N64's 64-bit Gfx so that its second word holds a host
   pointer: a command is its first word, with the command byte in its top 8 bits, and its second, address-sized. The kit
   compiles lists of these commands into programs, as emu64's dispatch loop reads them. */
#ifndef SONAR_KIT_EMU64_GFX_H
#define SONAR_KIT_EMU64_GFX_H

#include <sonar/config.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** A command as the port's widened Gfx holds it. */
typedef struct sl_emu64_gfx {
    uint32_t w0;  /**< the first word: the command byte in its top 8 bits, then the command's fields */
    uintptr_t w1; /**< the second word, address-sized: the command's fields, or an address, which may be a host one */
} sl_emu64_gfx;

/** An owner marker: a G_NOOP whose tag (w0 bits 16 to 23, as Gnoop reads it) is this opens the owner in its w1, and
    one with w1 0 closes the innermost (render.h, sl_owner_begin). emu64's dl_G_NOOP only logs an unknown tag, so a
    marker changes nothing it draws. */
#define SL_EMU64_TAG_OWNER 0x53u

/** A part marker: a G_NOOP of this tag whose w1 is from 0 to 2^24 - 1 opens part w1 of the innermost owner, as the
    owner sl_emu64_part(owner, w1); an owner marker with w1 0 closes it. Parts nest, a part opened inside a part
    being the enclosing part's: sl_emu64_part(sl_emu64_part(owner, outer), inner). A part marker outside every
    owner, or with w1 from 2^24, opens nothing: what it holds keeps the enclosing owner's ids and counts, and its
    close closes nothing; each counts in strays. emu64's dl_G_NOOP only logs an unknown tag. */
#define SL_EMU64_TAG_PART 0x54u

/** An anchor marker: a G_NOOP of this tag, whose w1 is the task's mark from there to the next one. The word is an
    sl_anchor (render.h), a column and at most one row, with or without SL_EMU64_ANCHOR_FRAME. A task starts at 0,
    SL_ANCHOR_CENTER.
    A draw the kit records under a mark carries its anchor, an instance, a CPU draw or a rectangle. Core reads a
    draw's anchor in a stretched view, as the views of the game's scene are (emu64.h), so a port marks what a game
    draws there that is no part of the scene: SL_ANCHOR_STRETCH for a wipe that covers the frame, which then covers a
    wider display.
    A view of the game's 2D takes the anchor of the mark in force at its first draw, and the first draw after a
    marker of another word starts a new one. So a port marks an element with the edge of the frame it belongs to
    before its first command, and with SL_ANCHOR_CENTER after its last. SL_ANCHOR_STRETCH there stretches the view
    with its draws: a backdrop of the whole frame.
    Any other w1, a column above SL_ANCHOR_STRETCH, both rows or another bit, sets nothing and counts in strays.
    emu64's dl_G_NOOP only logs an unknown tag, so a marker changes nothing it draws. */
#define SL_EMU64_TAG_ANCHOR 0x55u

/** In an anchor marker's w1, beside its anchor: the 2D views under the mark carry no SL_VIEW_2D (render.h). Core
    draws them at their size at the anchor's place whatever the UI scale, as it draws a frame. It is for 2D a game
    places from a point of its scene, which a scale about the display's middle would move away from the point. It
    does nothing to the scene's views, and no draw carries it. */
#define SL_EMU64_ANCHOR_FRAME 0x100u

SL_EXTERN_C_END

#endif
