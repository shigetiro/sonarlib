#ifndef GAME_CONVERT_H
#define GAME_CONVERT_H

/* The console's typedefs at fixed width, as a port reads them: its s32 and u32 are the console's long. */
#include <sonar/legacy/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CodeWarrior's runtime conversion of a double to an unsigned 32-bit integer, which its code calls. */
u32 __cvt_fp2unsigned(f64 value);

#ifdef __cplusplus
}
#endif

/* A conversion in a header's inline function, which each unit that reads the header holds. */
static inline u32 cvt_header(f32 value)
{
    return value;
}

#endif
