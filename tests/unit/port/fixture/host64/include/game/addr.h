#ifndef GAME_ADDR_H
#define GAME_ADDR_H

#include "types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A record that keeps an address as an integer, as the original's 32-bit code does. */
typedef struct Slot {
    u32 addr;
    u32 size;
    s32 delta;
    u32 table[2];
} Slot;

extern u32 addr_last;
u32 addr_of(void *p);
void *addr_back(u32 a);
void addr_store(Slot *slot, void *p);
void *addr_load(Slot *slot);
void *addr_offset(Slot *slot, int n);
u32 addr_span(char *begin, char *end);
void *addr_slots(void *p);
void *addr_implicit(void *p);
u32 addr_macro(void *p);
int addr_print(void *p);
int addr_text(void *p);
void *addr_signed(void *p);
void *addr_override(void *p);
void *addr_box(void *p);
int addr_class_print(void *p);
int addr_run(void *p);

#ifdef __cplusplus
}
#endif

#endif
