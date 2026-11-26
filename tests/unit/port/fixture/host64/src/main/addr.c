/* The types header before the header that includes it too: as the pass parses this unit first, that header's
 * facts hold no inclusion of it, and addr_use.c, which reads only that header, has the type's name all the same. */
#include "game/types.h"
#include "game/addr.h"

int printf(const char *format, ...);

#define TO_U32(p) ((u32)(p))

u32 addr_last;

u32 addr_of(void *p)
{
    addr_last = (u32)p;
    return addr_last;
}

void *addr_back(u32 a)
{
    return (void *)a;
}

void addr_store(Slot *slot, void *p)
{
    slot->addr = (u32)p;
    slot->size = 4;
    slot->table[1] = (u32)p;
}

void *addr_load(Slot *slot)
{
    return (void *)slot->table[1] == (void *)slot->addr ? (void *)slot->addr : 0;
}

void *addr_offset(Slot *slot, int n)
{
    return (void *)(slot->addr + n);
}

u32 addr_span(char *begin, char *end)
{
    return (u32)end - (u32)begin;
}

void *addr_slots(void *p)
{
    void *slots[2];
    u32 *view = (u32 *)slots;
    slots[0] = p;
    return (void *)view[0];
}

void *addr_implicit(void *p)
{
    u32 x = p;
    char *q = x;
    return q;
}

u32 addr_macro(void *p)
{
    return TO_U32(p);
}

int addr_print(void *p)
{
    return printf("%x\n", (u32)p) > 0;
}

void *addr_signed(void *p)
{
    s32 s = (s32)p;
    return (void *)s;
}

void *addr_override(void *p)
{
    return (void *)(u32)p;
}
