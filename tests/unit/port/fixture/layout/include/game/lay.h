#ifndef GAME_LAY_H
#define GAME_LAY_H

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

/* The first class of its hierarchy with a virtual function declares it after two fields: the console's vtable
 * pointer follows them, at 0x8. */
class LayBase {
public:
    const char *m_name;
    u16 m_flags;
    virtual ~LayBase();
    virtual int kind();
};

/* The console's: count at 0xC, link 0x10, bytes 0x14, pos 0x18, size 0x24. */
class LayLeaf : public LayBase {
public:
    u32 count;
    LayBase *link;
    u8 bytes[4];
    float pos[3];
    int kind();
};

/* The console's vtable pointer at 0, where the class declares its first virtual function, before its field. */
class LayFront {
public:
    virtual int kind();
    u32 a;
};

struct LayPair {
    u32 a;
    u32 b;
};

struct LayHolder {
    LayPair pairs[2];
    u8 tail;
};

struct LayBits {
    u32 x : 3;
    u32 y : 5;
    u16 z;
};

/* A class whose key function, its destructor, the unit defines inline outside it, where CodeWarrior placed a weak copy
   and the vtable with it. */
class LayKeyed {
public:
    u32 value;
    virtual ~LayKeyed();
    virtual u32 get();
};

void *lay_alloc(u32 size);
void *lay_other(u32 size);

#endif
