#include "game/addr_early.h"

/* Before the types header, the type name the pass writes here is the compiler's own. */
static unsigned int addr_box_mark(void *p)
{
    return (unsigned int)p;
}

#include "game/types.h"
#include "game/addr_box.h"

void *addr_box(void *p)
{
    Box box;
    struct Early early;
    u32 *w = &box.held;
    s32 d;
    box.held = (uaddr)p;
    box.base = (u32)p;
    early.mark = addr_box_mark(p);
    d = box.held - early.mark;
    if ((void *)early.mark != p)
        return 0;
    return (void *)(*w + d) == (void *)box.base ? (void *)*w : 0;
}
