#include "game/convert.h"

#define CVT_MACRO(value) ((u32)(value))

struct CvtHolder {
    f32 scale;
    u32 total;
    u32 scaled(f32 value) const;
    void add(f32 value);
};

/* An implicit conversion in a return, and the three casts. */
u32 cvt_return(f32 value)
{
    return value;
}

u32 cvt_casts(f64 value)
{
    return (u32)value + static_cast<u32>(value * 2.0) + u32(value * 3.0);
}

/* Constants, which the compiler folds, as the console's did. */
u32 cvt_constant(void)
{
    return (u32)2.5f + (u32)(1.5 * 2);
}

/* A conversion a macro spells, listed. */
u32 cvt_macro(f32 value)
{
    return CVT_MACRO(value);
}

/* Compound assignments: to a variable, written out, and through a pointer, listed. */
u32 cvt_compound(u32 start, f32 value, u32 *out)
{
    u32 n = start;
    n += value;
    n -= value * 0.5f;
    *out += value;
    return n;
}

/* A compound assignment to a member, written out. */
void CvtHolder::add(f32 value)
{
    total *= value;
}

u32 CvtHolder::scaled(f32 value) const
{
    return value * scale;
}

/* A call to the conversion by name. */
u32 cvt_by_name(f64 value)
{
    return __cvt_fp2unsigned(value);
}

/* A function of internal linkage and an inline one, which the console's compiler inlined into their caller, with their
   conversions. */
static u32 cvt_static(f32 value)
{
    return value;
}

u32 cvt_inlined(f32 value)
{
    return cvt_static(value) + cvt_header(value);
}

/* An inline function whose argument the console's inliner converts at each use of value: twice, for the one
   conversion here. */
static inline u32 cvt_clip(u32 value)
{
    return value > 0x3fff ? 0x3fff : value;
}

u32 cvt_reviewed(f32 value)
{
    return cvt_clip(value * 2.0f);
}

/* A function the console's object does not hold. */
u32 cvt_absent(f32 value)
{
    return value;
}

/* The port's override of it calls the conversion by name. */
u32 cvt_overridden(f32 value)
{
    return value;
}
