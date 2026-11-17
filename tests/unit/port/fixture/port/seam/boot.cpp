// The port's own boot, in place of the decompilation's fixture/main/boot: it prints what the units return.

#include <cstdio>

extern "C" int calc_value(void);
int actor_total();
int obj_value();

int main()
{
    std::printf("calc_value %d\n", calc_value());
    std::printf("actor_total %d\n", actor_total());
    std::printf("obj_value %d\n", obj_value());
    return 0;
}
