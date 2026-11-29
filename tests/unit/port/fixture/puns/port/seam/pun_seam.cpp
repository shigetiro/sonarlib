// A seam of the puns fixture: the port's own code, which reads the game's values too, and the check walks.
#include "game/puns.h"

u8 pun_seam(u32 *word)
{
    return ((u8 *)word)[2];
}
