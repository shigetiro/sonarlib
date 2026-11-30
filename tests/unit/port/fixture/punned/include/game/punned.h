#ifndef GAME_PUNNED_H
#define GAME_PUNNED_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef short s16;
typedef int s32;
typedef float f32;

/* A window's placement as its unit declares it: 0x14 bytes on the console and on the host. */
struct PunPlacement {
    f32 x, y, depth;
    s32 entry_count;
    s32 flags;
};

/* What the window's code reads a placement as: rows at 0xC and flags at 0x10 on the console, at 0x10 and 0x18 on the
 * host, after the pointer's alignment. */
struct PunDescriptor {
    f32 size[2];
    f32 depth;
    const void *rows;
    u32 flags;
    u32 flag_bits();
};

/* A row of a window's text: 8 bytes on the console, 0x10 on the host. And a mark, which holds no pointer: 8 bytes on
 * both. */
struct PunRow {
    const char *text;
    u32 color;
};
struct PunMark {
    u32 kind;
    u32 color;
};

/* Two kinds of model and the node that points at either. The chunk kind's radius is at 0x14 on the console and 0x1C
 * on the host, after its two pointers; the scene kind's center[0], the same word on the console, is at 0x28 on the
 * host, after its model's four. */
struct PunChunk {
    void *vertices;
    s16 *polygons;
    f32 center[3];
    f32 r;
};
struct PunGinja {
    void *vertices;
    u32 reserved;
    void *primary;
    void *secondary;
    u16 primary_count, secondary_count;
};
struct PunScene {
    PunGinja model;
    f32 center[3];
    f32 radius;
};
struct PunNode {
    u32 flags;
    union {
        void *model;
        PunChunk *chunk;
        PunGinja *ginja;
    };
};

/* A table's entry as the code that walks it reads it: its id at 0 and its function at 4 on the console, at 0 and 8 on
 * the host, where a table of functions has its second. No code names the id. */
struct PunHandler {
    u32 id;
    void (*fn)(void);
};

/* A value of any of three kinds, read as the word it holds. */
union PunValue {
    f32 real;
    s32 word;
    void *pointer;
};

/* A header, and a tool whose methods take their object as one: the tool's id, at 4 on the console and 8 on the host,
 * meets the header's origin[1] on the console and its origin[2] on the host. */
struct PunHeader {
    f32 origin[3];
    u32 count;
};
struct PunTool {
    void *owner;
    u32 id;
    u32 tool_id();
    u32 header_count();
};

/* Two kinds of actor: a walker's frame count and a flyer's height, both at 0xC on the console, at 0x14 and 0x18 on the
 * host. */
struct PunActor {
    void *data;
    u32 id;
};
struct PunWalker : PunActor {
    u32 steps;
    u32 frames;
};
struct PunFlyer : PunActor {
    void *wings;
    u32 height;
};

/* A window whose layout its unit declares as words, the descriptor's on the console: on the host each word is a
 * pointer's eight bytes. */
struct PunStatus {
    static void *layout[5];
    s32 open();
};

/* Two kinds of node a pool's cells hold, and the cell, a union of them and a free link: a cell given back is a node
 * of either kind, the union's member at its start. A text node's length, at 6 on both, meets an item node's tag[2] on
 * the console only. */
struct PunFreeLink {
    PunFreeLink *next;
};
struct PunTextNode {
    u32 id;
    u16 kind;
    u8 length;
    u8 pad;
};
struct PunItemNode {
    PunItemNode *next;
    u8 tag[4];
};
union PunCell {
    PunFreeLink free;
    PunTextNode text;
    PunItemNode item;
};

/* A set's row, and a lobby whose method reads the rows that follow a record as rows: the lobby's flags, at 4 on the
 * console and 8 on the host, meet the row's count on the console only. */
struct PunSetRow {
    s16 kind;
    s16 index;
    u32 count;
};
struct PunLobby {
    void *owner;
    u32 flags;
    u32 row_count();
};

/* An entry whose flags come first on the console, where CodeWarrior puts the vtable pointer after them, at its first
 * virtual function, and second on the host, after its vtable pointer. */
struct PunEntry {
    u16 flags;
    s16 client;
    virtual ~PunEntry();
};

/* An entry that marks it, and a badge laid out as an entry is but of no entry's hierarchy. */
struct PunMarkedEntry : PunEntry {
    u32 mark;
};
struct PunBadge {
    u16 kind;
    s16 level;
    virtual ~PunBadge();
};

s32 pun_window_open(u8 *descriptor);
s32 pun_count_rows(u8 *rows, s32 n);
u32 pun_sum_marks(u32 *marks, s32 n);

#endif
