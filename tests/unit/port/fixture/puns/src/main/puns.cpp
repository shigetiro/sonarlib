// The puns fixture's C++ unit: one function for each pattern sl_port.py puns finds, and the forms it leaves.
#include "game/puns.h"

extern "C" void *memcpy(void *dst, const void *src, __SIZE_TYPE__ size);
void pun_copy4(void *dst, const void *src);

// cast: a word read from bytes.
u32 pun_cast(u8 *bytes)
{
    return *(u32 *)(bytes + 4);
}

// cast: a header read from a file's bytes, and a byte reference to a word.
u32 pun_header(u8 *data, u32 *word)
{
    PunHeader *header = reinterpret_cast<PunHeader *>(data);
    u8 &low = reinterpret_cast<u8 &>(*word);
    return header->magic + low;
}

// index: a byte of a word, by a C cast and by reinterpret_cast, and through void *.
void pun_index(u32 *color, u32 alpha)
{
    ((u8 *)color)[3] = (u8)alpha;
    reinterpret_cast<u8 *>(color)[0] = 0;
    *((u8 *)(void *)color + 1) = 2;
}

// copy: bytes into a word, by memcpy and by the port's copy helper.
u32 pun_copy(const u8 *bytes)
{
    u32 word;
    u8 rgba[4] = {1, 2, 3, 4};
    memcpy(&word, bytes, 4);
    pun_copy4(&word, rgba);
    return word;
}

// union: the bytes of a word written and the word read.
u32 pun_union(u8 alpha)
{
    PunColor color;
    color.word = 0x11223344;
    color.c[3] = alpha;
    return color.word;
}

// None: a word built from its bytes by value, a float's word, the same type and a union laid out in the host's order.
u32 pun_none(const u8 *b, f32 f, u32 *same)
{
    u32 word = b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3];
    PunFloat both;
    both.f = f;
    word += both.u + *(const u32 *)same;
    PunHostColor host;
    host.word = word;
    host.c[3] = 0;
    PunPixel pixel;
    pixel.word = host.word;
    pixel.rgba.a = 0;
    return pixel.word;
}

// Overridden: its original reads a byte of a word; the override builds the value.
u32 pun_overridden(u32 word)
{
    return ((u8 *)&word)[0];
}

// Two puns of a key, ordered by their places: a listed entry names one by its ordinal.
u32 pun_twice(u32 *word)
{
    return ((u8 *)word)[1] + ((u8 *)word)[2];
}

void pun_copy4(void *dst, const void *src)
{
    memcpy(dst, src, 4);
}
