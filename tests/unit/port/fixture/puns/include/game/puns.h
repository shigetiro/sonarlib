/* The puns fixture's types: values whose bytes a little-endian host reads in another order than the console. */
#ifndef GAME_PUNS_H
#define GAME_PUNS_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef float f32;

/* A word and its bytes: the console's c[0] is the word's high byte, the host's its low one. */
typedef union PunColor {
    u32 word;
    u8 c[4];
} PunColor;

/* A float and a word of its size: their bytes line up whatever the order. */
typedef union PunFloat {
    f32 f;
    u32 u;
} PunFloat;

/* A word and its bytes that the port lays out in the host's order, by the union's name (port.toml's [puns]). */
typedef union PunHostColor {
    u32 word;
    u8 c[4];
} PunHostColor;

/* Bytes the port lays out in the host's order, by the struct's name, and a union holding them beside a word. */
typedef struct PunRgba {
    u8 r, g, b, a;
} PunRgba;

typedef union PunPixel {
    u32 word;
    PunRgba rgba;
} PunPixel;

/* A file's header, read from its bytes. */
typedef struct PunHeader {
    u32 magic;
    u16 count;
    u16 flags;
} PunHeader;

#endif
