#ifndef GAME_ALIGN_H
#define GAME_ALIGN_H

typedef unsigned char u8;
typedef unsigned int u32;

#define ATTRIBUTE_ALIGN(n) __attribute__((aligned(n)))
/* A definition a macro spells, which the rule lists. */
#define ALIGN_DEFINE(name) u8 name[0x40]

#ifdef __cplusplus
/* 0x28 bytes, aligned to 4. */
struct AlignRecord {
    u32 words[10];
};

class AlignTable {
public:
    static u32 table[0x10];
};

class AlignObject {
public:
    AlignObject(u32 first);
    u32 words[0x10];
};

template <class T> struct AlignHeld {
    static u8 bytes[0x40];
    static T held[0x10];
};

extern "C" int align_run(void);
#else
int align_c_run(void);
#endif

#endif
