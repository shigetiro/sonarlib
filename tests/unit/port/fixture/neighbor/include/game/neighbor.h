#ifndef GAME_NEIGHBOR_H
#define GAME_NEIGHBOR_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

/* 0x20 bytes: the two halves the console's linker placed one after the other. */
struct NeighborPair {
    u32 first[4];
    u32 second[4];
};

/* 8 bytes. */
struct NeighborDate {
    u8 day;
    u8 month;
    u16 year;
    u32 rest;
};

/* 8 bytes, of which clear touches the first word alone. */
class NeighborBox {
public:
    void clear();
    u32 peek();
    u32 word;
    u32 spare;
};

#endif
