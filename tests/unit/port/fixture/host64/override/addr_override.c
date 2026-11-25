// sonar-override: fixture .text:0x800037C0 change
#include "game/types.h"

void *addr_override(void *p)
{
    return p;
}
