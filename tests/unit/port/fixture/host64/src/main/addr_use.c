#include "game/addr.h"

/* Defined in addr_id.c as integers. */
extern char *addr_id_table;
int addr_id_put(void *p);

int addr_run(void *p)
{
    Slot slot;
    u32 a = addr_of(p);
    int ok = 1;
    addr_store(&slot, p);
    ok &= addr_back(a) == p;
    ok &= addr_back(addr_last) == p;
    ok &= addr_load(&slot) == p;
    ok &= addr_offset(&slot, 2) == (char *)p + 2;
    ok &= addr_span((char *)p, (char *)p + 6) == 6;
    ok &= addr_slots(p) == p;
    ok &= addr_implicit(p) == p;
    ok &= addr_signed(p) == p;
    ok &= addr_override(p) == p;
    ok &= addr_box(p) == p;
    ok &= addr_print(p);
    ok &= addr_text(p);
    ok &= addr_class_print(p);
    addr_id_table = p;
    ok &= addr_id_table == p;
    ok &= addr_id_put(p);
    return ok;
}
