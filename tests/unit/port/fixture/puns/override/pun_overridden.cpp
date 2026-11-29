// sonar-override: fixture .text:0x80003740 portability
// The console's byte 0 of a word is its high byte: built by value. Its half-word read is the fixture's: the check
// walks this body, not the original's.
#include "game/puns.h"

u32 pun_overridden(u32 word)
{
    return (u8)(word >> 24) + *(u16 *)&word;
}
