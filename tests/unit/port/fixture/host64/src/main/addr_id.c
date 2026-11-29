#include "game/types.h"

/* Slots an address reaches that nothing reads as one: they keep their 32 bits. */
static saddr addr_id_count;
u32 addr_id_keep;
u32 addr_id_seen;
u32 addr_id_held;
saddr addr_id_out;

/* A handle from a getter of an address type, kept as an id. */
saddr addr_id_handle(void)
{
    return ++addr_id_count;
}

void addr_id_take(void)
{
    addr_id_keep = addr_id_handle();
}

/* An id carried in a pointer, by the decompilation's cast through an address type's integer, and back. */
void *addr_id_wrap(u32 id)
{
    return (void *)(saddr)id;
}

u32 addr_id_unwrap(void *p)
{
    return (s32)(saddr)p;
}

/* A pointer's low bits, kept as a key. */
void addr_id_note(void *p)
{
    addr_id_seen = (u32)p;
}

/* An address stored into an integer of an address type is used as one. */
void addr_id_store(void *p)
{
    addr_id_held = (u32)p;
    addr_id_out = addr_id_held;
}

/* Defined as integers, and declared as pointers in addr_use.c, which stores addresses in them: they hold addresses,
   though nothing here reads them as addresses. */
u32 addr_id_table;

int addr_id_put(u32 p)
{
    return p != 0;
}
