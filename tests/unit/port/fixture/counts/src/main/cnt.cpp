#include "game/cnt.h"

#define CNT_BYTES 0x20

static CntItem cnt_items[8];
static CntItem *cnt_table[8];
static u32 cnt_count;

void cnt_copy(void *dst, const void *src, u32 bytes)
{
    memcpy(dst, src, bytes);
}

void cnt_clear(void *dst, u32 bytes)
{
    memset(dst, 0, bytes);
}

void cnt_copy_nodes(CntNode *dst, const CntNode *src, u32 bytes)
{
    memcpy(dst, src, bytes);
}

/* Its count reaches the call through a variable set by the parameter alone, and counts records too. */
void cnt_copy_rows(CntNode *dst, const CntNode *src, u32 size)
{
    u32 sz = size;
    u32 n = sz / sizeof(CntNode);
    if (n != 0) {
        memcpy(dst, src, sz);
    }
}

/* A table of pointers kept in order, as a registry's: its entries move by the console's four bytes each. */
static void cnt_insert(u32 lo, CntItem *item)
{
    CntItem **slot = &cnt_table[lo];
    memmove(&cnt_table[lo + 1], slot, (cnt_count - lo) * 4);
    *slot = item;
    cnt_count++;
}

static void cnt_remove(u32 lo)
{
    CntItem **slot = &cnt_table[lo];
    memmove(slot, &cnt_table[lo + 1], 4 * (cnt_count - (lo + 1)));
    cnt_count--;
}

static int cnt_filled(void)
{
    u32 i;
    for (i = 0; i < 8; i++) {
        if (cnt_table[i] == 0) {
            return 0;
        }
    }
    return 1;
}

static void cnt_fill(void)
{
    u32 i;
    for (i = 0; i < 8; i++) {
        cnt_table[i] = &cnt_items[i];
    }
}

/* Each count of the console's bytes, run on the host: it reaches every object it reached on the console. */
extern "C" int cnt_run(void)
{
    CntItem *copy[8];
    CntNode nodes[3];
    CntNode one;
    CntPair pairs[2];
    CntPair pairs_copy[2];
    u8 bytes[16];
    u8 raw[64];
    void *out = raw;
    CntState state;
    CntState *sp = &state;
    CntHeader header;
    CntHeader *hp = &header;
    u32 i;
    u32 n = 5;
    int ok = 1;

    /* A whole number of the console's pointers. */
    cnt_fill();
    memset(cnt_table, 0, 0x20);
    for (i = 0; i < 8; i++) {
        ok = ok && cnt_table[i] == 0;
    }

    /* A count times the console's size of one, either way round. */
    cnt_count = 0;
    for (i = 0; i < 6; i++) {
        cnt_insert(0, &cnt_items[i]);
    }
    cnt_remove(1);
    ok = ok && cnt_count == 5 && cnt_table[0] == &cnt_items[5] && cnt_table[1] == &cnt_items[3] &&
         cnt_table[4] == &cnt_items[0];

    /* A count shifted to bytes. */
    memset(copy, 0, sizeof(copy));
    memcpy(copy, cnt_table, n << 2);
    ok = ok && copy[4] == &cnt_items[0];

    /* A count that reaches the call through a variable set once. */
    u32 size = cnt_count * 4;
    memset(copy, 0, sizeof(copy));
    memcpy(copy, cnt_table, size);
    ok = ok && copy[4] == &cnt_items[0] && memcmp(copy, cnt_table, size) == 0;

    /* Through a condition's two values. */
    memset(copy, 0, sizeof(copy));
    memcpy(copy, cnt_table, n > 4 ? 0x14 : n * 4);
    ok = ok && copy[4] == &cnt_items[0];

    /* A record that holds a pointer, one and an array of them. */
    one.id = 7;
    memset(&one, 0, 8);
    ok = ok && one.id == 0;
    nodes[2].id = 7;
    memset(nodes, 0, 0x18);
    ok = ok && nodes[2].id == 0;
    nodes[0].id = 3;
    cnt_copy_nodes(&nodes[2], nodes, 8);
    ok = ok && nodes[2].id == 3;

    /* Counts built on sizeof stay. */
    cnt_fill();
    memset(cnt_table, 0, sizeof(cnt_table));
    ok = ok && !cnt_filled();
    cnt_fill();
    memcpy(copy, cnt_table, sizeof(CntItem *) * 8);
    ok = ok && copy[7] == &cnt_items[7];

    /* Counts of bytes stay: a buffer of them, and records the host sizes as the console does. */
    memset(bytes, 1, 0x10);
    pairs[1].b = 9;
    memcpy(pairs_copy, pairs, 0x10);
    memcpy(raw, pairs, 0x10);
    ok = ok && bytes[15] == 1 && pairs_copy[1].b == 9 && raw[12] == 9;

    /* The game's own function that takes a count of bytes. */
    memset(copy, 0, sizeof(copy));
    cnt_copy(copy, cnt_table, 8 * 4);
    ok = ok && copy[7] == &cnt_items[7];

    /* Where one pointer shows bytes of no type, the other's objects are counted. */
    memcpy(out, cnt_table, 0x20);
    ok = ok && memcmp(raw, cnt_table, sizeof(cnt_table)) == 0;

    /* A function whose count is its own parameter by a variable: its callers' counts are named. */
    nodes[0].id = 4;
    nodes[1].id = 0;
    cnt_copy_rows(&nodes[1], nodes, 8);
    ok = ok && nodes[1].id == 4;

    /* A run of a record's members, from the address of one and past it: to the member after the run. */
    state.id = 5;
    state.tail = &cnt_items[0];
    state.flags[1] = 3;
    state.kept = 9;
    memset(&state.head, 0, 0x14);
    ok = ok && state.id == 5 && state.tail == 0 && state.flags[1] == 0 && state.kept == 9;

    /* To the record's end. */
    state.mode = 2;
    memset(&state.mode, 0, 0x14);
    ok = ok && state.id == 5 && state.mode == 0 && state.kept == 0;

    /* The members a record begins with, short of the whole of it. */
    state.tail = &cnt_items[1];
    state.mode = 2;
    memset(sp, 0, 0xC);
    ok = ok && state.id == 0 && state.mode == 0 && state.tail == &cnt_items[1];

    /* Runs the host sizes as the console does stay. */
    header.count = 6;
    header.first = &cnt_items[2];
    memset(&header.kind, 0, 8);
    ok = ok && header.count == 0 && header.first == &cnt_items[2];
    header.count = 6;
    memset(hp, 0, 8);
    ok = ok && header.count == 0 && header.first == &cnt_items[2];
    return ok;
}

/* The counts the pass cannot prove count whole objects: none is run. The host's compiler sees one of them run past
   its variable too, which is not this test's. */
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wfortify-source"
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wstringop-overflow"
#endif
extern "C" void cnt_left(CntNode *node, CntPair *pair, u32 *words, u32 n, CntState *state)
{
    CntItem item;
    u8 small[16];
    u8 big[64];
    u32 size = n * 4;
    memset(&state->head, 0, 0x16);
    memset(&item, 0, 8);
    memcpy(small, cnt_table, 0x10);
    memcpy(big, &state->head, 0x14);
    memset(cnt_table, 0, 0x1e);
    memset(cnt_table, 0, CNT_BYTES);
    memset(cnt_table, 0, n);
    memcpy(node, pair, 8);
    memcpy(node, cnt_table, 8);
    memcpy(cnt_table, words, 0x20);
    if (size > 8) {
        memmove(cnt_table, cnt_table + 1, size);
    }
    cnt_clear(cnt_table, 0x20);
}
