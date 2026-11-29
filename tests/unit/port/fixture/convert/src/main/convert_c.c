#include "game/convert.h"

/* C's implicit conversions, to unsigned int and to unsigned long, the console's 32 bits. */
u32 cvt_c_return(f32 value)
{
    return value;
}

unsigned long cvt_c_long(f64 value)
{
    unsigned long n = value;
    return n;
}

/* Conversions to a signed and to a narrow integer, which the console made inline, as a host does: left. */
int cvt_c_signed(f32 value)
{
    u16 narrow = value;
    return (int)value + narrow;
}

/* A compound assignment to a parameter, written out. */
u32 cvt_c_compound(u32 n, f32 value)
{
    n /= value;
    return n;
}
