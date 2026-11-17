#include "game/bonus.h"
#include "calc_local.h"

int calc_add(int a, int b)
{
    return a + b;
}

static int helper(int x)
{
    return x + CALC_LOCAL_STEP;
}

int fn_800030C0(int x)
{
    return x * 3;
}

int calc_value(void)
{
    return helper(10) + BONUS_VALUE;
}

int calc_table[4] = {1, 2, 3, 4};
