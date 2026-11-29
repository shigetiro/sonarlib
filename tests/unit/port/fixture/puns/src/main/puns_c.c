/* The puns fixture's C unit: a static function's pun through void *, and a union initialized and read as bytes. */
#include "game/puns.h"

static u8 pun_static(u32 *word)
{
    u8 *bytes = (void *)word;
    return bytes[0];
}

u8 pun_c_union(void)
{
    PunColor color = {0x11223344};
    return color.c[0] + pun_static(&color.word);
}
