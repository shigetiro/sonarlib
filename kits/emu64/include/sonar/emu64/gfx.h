/* A display-list command as emu64 reads it (rendering.md, Retained models). The port widens the N64's 64-bit Gfx so
   that its second word holds a host pointer: a command is its first word, with the command byte in its top 8 bits,
   and its second, address-sized. The kit compiles lists of these commands into programs, as emu64's dispatch loop
   reads them. */
#ifndef SONAR_EMU64_GFX_H
#define SONAR_EMU64_GFX_H

#include <sonar/base/config.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/* A command as the port's widened Gfx holds it. */
typedef struct sl_emu64_gfx {
    uint32_t w0;
    uintptr_t w1;
} sl_emu64_gfx;

/* An owner marker: a G_NOOP whose tag (w0 bits 16 to 23, as Gnoop reads it) is this opens the owner in its w1, and
   one with w1 0 closes the innermost (render.h, sl_owner_begin). emu64's dl_G_NOOP only logs an unknown tag, so a
   marker changes nothing it draws. */
#define SL_EMU64_TAG_OWNER 0x53u

/* A part marker: a G_NOOP of this tag whose w1 is from 0 to 2^24 - 1 opens part w1 of the innermost owner, as the
   owner sl_emu64_part(owner, w1); an owner marker with w1 0 closes it. Parts nest, a part opened inside a part
   being the enclosing part's: sl_emu64_part(sl_emu64_part(owner, outer), inner). A part marker outside every
   owner, or with w1 from 2^24, opens nothing: what it holds keeps the enclosing owner's ids and counts, and its
   close closes nothing; each counts in strays. emu64's dl_G_NOOP only logs an unknown tag. */
#define SL_EMU64_TAG_PART 0x54u

SL_EXTERN_C_END

#endif
