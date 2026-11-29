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

// Followed into the callee: a byte or void pointer parameter is judged at each call by how the callee reads it.
static u32 pun_word_of(const u8 *data)
{
    return *(const u32 *)data;
}

static u32 pun_word_any(const u8 *data)
{
    return *(const u32 *)data;
}

static u8 pun_byte_of(const void *data, int at)
{
    return ((const u8 *)data)[at];
}

static u32 pun_forward(const u8 *data)
{
    return pun_word_of(data + 4);
}

static void pun_read_word(u32 *out, const void *data)
{
    memcpy(out, data, 4);
}

void pun_elsewhere(const u8 *data);

static const u8 *pun_kept;

static void pun_keep(const u8 *data)
{
    pun_kept = data;
}

u32 pun_callers(u32 word, u8 *bytes, f32 f)
{
    u32 pair[2] = {word, word};
    u16 halves[4] = {1, 2, 3, 4};
    u32 sum = pun_word_of((const u8 *)&word);
    sum += pun_forward((const u8 *)pair);
    sum += pun_byte_of(&word, 3);
    sum += pun_forward((const u8 *)halves);
    sum += pun_word_any(bytes);
    pun_read_word(&sum, &f);
    pun_read_word(&sum, halves);
    pun_elsewhere((const u8 *)&word);
    pun_keep((const u8 *)&word);
    return sum;
}

// A union's writes of bytes that are the same in either order: neither is an access another member's meets.
union PunMask {
    u32 word;
    u8 c[4];
};

u8 pun_masks(u8 alpha)
{
    PunMask mask;
    mask.word = 0;
    mask.c[3] = alpha;
    PunMask full = {0xFFFFFFFF};
    return mask.c[0] + full.c[1];
}

// A macro the port has made the host's ([puns] macros) and one it has not.
#define PUN_HI(x) (*(1 + (u32 *)&x))
#define PUN_LO(x) (*(u32 *)&x)

u32 pun_macros(double value)
{
    return PUN_HI(value) + PUN_LO(value);
}

// A class whose own members overlap (a union's) read back as itself, or as its base, through a void pointer: no pun.
// A byte parameter read by its own subscript is named by the type the callee spells.
struct PunBase {
    u32 tag;
};

struct PunShape : PunBase {
    union {
        u32 word;
        u16 half[2];
    } u;
};

static u32 pun_shape_tag(void *data)
{
    return ((PunBase *)data)->tag;
}

static u32 pun_shape_word(void *data)
{
    return ((PunShape *)data)->u.word;
}

static u8 pun_byte_at(const u8 *data)
{
    return data[2];
}

u32 pun_shapes(PunShape *shape, u32 word)
{
    return pun_shape_tag(shape) + pun_shape_word(shape) + pun_byte_at((const u8 *)&word);
}
