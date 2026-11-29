// A test of the puns fixture: the port's tests are not walked.
#include "game/puns.h"

u8 pun_test(u32 *word)
{
    return ((u8 *)word)[1];
}
