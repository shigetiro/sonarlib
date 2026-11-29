#include "game/neighbor.h"

/* Placed one after the other by the console's linker, which the host's need not do. */
u32 first_half[4];
u32 second_half[4];

/* Listed: a cast of a global's address, and of an array that decays to it, to a larger record. */
u32 neighbor_global(void)
{
    NeighborPair *pair = (NeighborPair *)&first_half;
    return pair->second[0];
}

u32 neighbor_array(void)
{
    return ((NeighborPair *)first_half)->second[1];
}

/* Listed: a local's address, through a cast to bytes on the way, and one in a class's function. */
u32 neighbor_through(void)
{
    u32 date = 0;
    NeighborDate *d = (NeighborDate *)(u8 *)&date;
    return d->rest;
}

u32 NeighborBox::peek()
{
    u32 local = word;
    return ((NeighborPair *)&local)->first[1];
}

void NeighborBox::clear()
{
    word = 0;
}

/* Reviewed in port.toml: a function of a class called on a local, which touches only the local's bytes. */
u32 neighbor_member(void)
{
    u32 word = 1;
    ((NeighborBox *)&word)->clear();
    return word;
}

/* Left out: a cast to a smaller type, of a pointer's value, and a function an override replaces. */
u32 neighbor_smaller(void)
{
    return *(u8 *)&first_half;
}

u32 neighbor_pointer(u32 *p)
{
    return ((NeighborPair *)p)->second[0];
}

u32 neighbor_overridden(void)
{
    return ((NeighborPair *)&second_half)->second[0];
}
