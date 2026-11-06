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

SL_EXTERN_C_END

#endif
