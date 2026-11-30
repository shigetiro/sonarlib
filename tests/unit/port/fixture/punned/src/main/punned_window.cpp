#include "game/punned.h"

/* Reads a placement's bytes as a descriptor, two calls below the code that passes it. */
static s32 pun_window_init(u8 *descriptor)
{
    PunDescriptor *d = (PunDescriptor *)descriptor;
    if (d->rows != 0) {
        return -1;
    }
    return (s32)d->flags + (d->depth > 0.0f ? 10 : 0);
}

s32 pun_window_open(u8 *descriptor)
{
    return pun_window_init(descriptor);
}

/* Named by sizeof: a walk over rows that steps past each by the console's size of one. */
s32 pun_count_rows(u8 *rows, s32 n)
{
    s32 total = 0;
    while (n-- > 0) {
        PunRow *row = (PunRow *)rows;
        total += (s32)row->color;
        rows += 8;
    }
    return total;
}

static u32 pun_mark_color(u8 *mark)
{
    return ((PunMark *)mark)->color;
}

/* Left as it is: steps past records of either kind, the mark's size the same on both. Named by sizeof: the row's. */
u32 pun_sum_marks(u32 *marks, s32 n)
{
    u32 total = 0;
    while (n-- > 0) {
        switch (*marks) {
        case 0:
            total += pun_mark_color((u8 *)marks);
            marks += 8 / 4;
            break;
        default:
            total += reinterpret_cast<PunRow *>(marks)->color;
            marks += 8 / 4;
            break;
        }
    }
    return total;
}
