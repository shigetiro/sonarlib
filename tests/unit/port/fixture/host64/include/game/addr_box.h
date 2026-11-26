#ifndef GAME_ADDR_BOX_H
#define GAME_ADDR_BOX_H

/* It includes no header: its unit includes the types header first, so the pass writes the type's name here. */
typedef struct Box {
    uaddr held;
    u32 base;
} Box;

#endif
