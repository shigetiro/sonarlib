#include "game/align.h"

static void align_none(u32, u32) {}

/* Each aligned to 32 by the rule: a buffer, a record, the larger of a declaration's two, an array of function pointers
 * of two parameters, a class's table, objects constructed from an argument and from braces, one in a namespace, and
 * below, a function's own. */
u8 align_buffer[0x40];
AlignRecord align_record = {{1}};
u32 align_count, align_pair[0x10];
void (*align_handlers[8])(u32, u32) = {align_none};
u32 AlignTable::table[0x10] = {2};
AlignObject align_object(3);
AlignRecord align_braced{{4}};
namespace game {
u8 inner[0x40];
}

/* A template's of one size in each instantiation, aligned by the rule. */
template <class T> u8 AlignHeld<T>::bytes[0x40];

/* Each left as it is: smaller than the rule, aligned by an attribute of its own, declared only, spelled by a macro, and
 * a template's whose size its arguments give. */
u8 align_small[0x10];
u8 align_own[0x40] ATTRIBUTE_ALIGN(8);
extern u8 align_extern[0x40];
ALIGN_DEFINE(align_macro);
template <class T> T AlignHeld<T>::held[0x10];

AlignObject::AlignObject(u32 first)
{
    words[0] = first;
}

static u8 *align_local(void)
{
    static u8 local[0x40];
    return local;
}

static int align_at_32(const void *p)
{
    return ((__UINTPTR_TYPE__)p & 31) == 0;
}

/* 1 when each the rule aligns is at 32 bytes and keeps its value. */
extern "C" int align_run(void)
{
    return align_at_32(align_buffer) && align_at_32(&align_record) && align_at_32(align_pair) &&
           align_at_32(align_handlers) && align_at_32(AlignTable::table) && align_at_32(&align_object) &&
           align_at_32(&align_braced) && align_at_32(game::inner) && align_at_32(align_local()) &&
           align_at_32(AlignHeld<u32>::bytes) &&
           align_record.words[0] == 1 && align_handlers[0] == align_none && AlignTable::table[0] == 2 &&
           align_object.words[0] == 3 && align_braced.words[0] == 4 && AlignHeld<u32>::held[0] == 0;
}
