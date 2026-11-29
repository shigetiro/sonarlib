#include "game/align.h"

/* Aligned to 32 by the rule: a tentative definition, and the unit's own with a value. */
u8 align_c_buffer[0x40];
static u8 align_c_static[0x40] = {1};
/* Left as it is: declared only. */
extern u8 align_c_extern[0x40];

/* 1 when each the rule aligns is at 32 bytes and keeps its value. */
int align_c_run(void)
{
    return ((__UINTPTR_TYPE__)align_c_buffer & 31) == 0 && ((__UINTPTR_TYPE__)align_c_static & 31) == 0 &&
           align_c_static[0] == 1;
}
