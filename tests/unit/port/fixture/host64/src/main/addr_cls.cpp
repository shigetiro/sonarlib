#include "game/types.h"

extern "C" int printf(const char *format, ...);

class Holder {
public:
    virtual ~Holder() {}
    virtual void hold(u32 v);
    u32 get() const { return m_held; }

protected:
    u32 m_held;
};

class Twice : public Holder {
public:
    void hold(u32 v);
};

void Holder::hold(u32 v)
{
    m_held = v;
}

void Twice::hold(u32 v)
{
    m_held = v + 1;
}

static u32 pair_first(void *p)
{
    u32 a = (u32)p, b = 2;
    return a + b - 2;
}

extern "C" int addr_class(void *p)
{
    Twice twice;
    Holder &holder = twice;
    holder.hold((u32)p);
    return (void *)(holder.get() - 1) == p && (void *)pair_first(p) == p;
}

extern "C" int addr_class_print(void *p)
{
    return printf("%x\n", (u32)p) > 0;
}

static u32 class_key;

/* A pointer's storage read through a reference: as a key it stays 32 bits, as an address it widens. */
extern "C" int addr_class_ref(void *p)
{
    void *q = p;
    class_key = (u32 &)q;
    u32 back = (u32 &)q;
    return (void *)back == p;
}

static uaddr class_line;

static saddr class_text(void *p)
{
    return (saddr)p;
}

/* An address narrowed by a keyword's cast on its way to a parameter written in keywords: both widen. */
static void class_append(int text, int mode)
{
    class_line = text + mode;
}

extern "C" int addr_class_text(void *p)
{
    class_append((int)(class_text(p)), static_cast<int>(0));
    return (void *)class_line == p;
}
