/* The types header before the header that includes it too: as the pass parses this unit first, that header's
 * facts hold no inclusion of it, and addr_use.c, which reads only that header, has the type's name all the same. */
#include "game/types.h"
#include "game/addr.h"

int printf(const char *format, ...);
int sprintf(char *buffer, const char *format, ...);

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

static const char addr_number[] = "%d";

/* A text's address kept in an integer and printed by %s, by a literal format and by one that is not: the callee
 * reads an address, so each integer widens. The numbers by %d, of a literal and of a constant's, are not addresses. */
int addr_text(void *p)
{
    char *text = p;
    char out[24];
    const char *format = "%s";
    s32 t = (s32)text;
    s32 n = 7;
    s32 k = (s32)text;
    sprintf(out, addr_number, k);
    text[0] = 'a';
    text[1] = 0;
    sprintf(out, "%d%s", n, t);
    if (out[0] != '7' || out[1] != 'a' || out[2] != 0)
        return 0;
    {
        s32 u = (s32)text;
        sprintf(out, format, u);
    }
    return out[0] == 'a' && out[1] == 0;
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
