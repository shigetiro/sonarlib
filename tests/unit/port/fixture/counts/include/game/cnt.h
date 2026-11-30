#ifndef GAME_CNT_H
#define GAME_CNT_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef __SIZE_TYPE__ size_t;

#ifdef __cplusplus
extern "C" {
#endif
void *memcpy(void *dst, const void *src, size_t n);
void *memmove(void *dst, const void *src, size_t n);
void *memset(void *dst, int value, size_t n);
int memcmp(const void *a, const void *b, size_t n);
#ifdef __cplusplus
}
#endif

struct CntItem {
    u32 id;
};

/* 8 bytes on the console, 16 on a host of 64 bits. */
struct CntNode {
    CntNode *next;
    u32 id;
};

/* 8 bytes on both. */
struct CntPair {
    u32 a;
    u32 b;
};

/* 0x1c bytes on the console, with head at 4, mode at 8, tail at 0xc, flags at 0x10 and kept at 0x18; 48 on a host of
   64 bits, where they are at 8, 16, 24, 32 and 40. */
struct CntState {
    u32 id;
    CntItem *head;
    u32 mode;
    CntItem *tail;
    u32 flags[2];
    u32 kept;
};

/* 12 bytes on the console and 16 on the host, its first three members at the same bytes on both. */
struct CntHeader {
    u16 kind;
    u16 size;
    u32 count;
    CntItem *first;
};

/* The game's own functions that take a count of bytes: the port's table names all but cnt_clear. */
void cnt_copy(void *dst, const void *src, u32 bytes);
void cnt_clear(void *dst, u32 bytes);
void cnt_copy_nodes(CntNode *dst, const CntNode *src, u32 bytes);
void cnt_copy_rows(CntNode *dst, const CntNode *src, u32 size);

#endif
