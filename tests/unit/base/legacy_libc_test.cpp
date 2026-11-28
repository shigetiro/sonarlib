// SPDX-License-Identifier: GPL-3.0-or-later
// sonar/legacy/libc.h, forced into this file and legacy_libc_c.c by sonar::legacy, as into a port's game units: rand
// and srand take MSL's names, and memcpy is memmove. legacy_libc_msl.c stands in for a port's MSL, its rand.c.
#include "sl_test.hpp"

#include <algorithm>
#include <cstring>
// Again, after the forced header: the renames stay.
#include <stdlib.h>
#include <string.h>

#define SL_TEST_STRING(x) #x
#define SL_TEST_NAME(x) SL_TEST_STRING(x)

extern "C" int sl_test_legacy_libc_c(void);

TEST_CASE("rand is MSL's sl_legacy_rand, 0 to 32767, in C and C++") {
    CHECK_EQ(std::strcmp(SL_TEST_NAME(rand), "sl_legacy_rand"), 0);
    CHECK_EQ(std::strcmp(SL_TEST_NAME(srand), "sl_legacy_srand"), 0);
    CHECK_EQ(RAND_MAX, 32767);
    // MSL's sequence from the seed 1, the ANSI C sample generator's.
    srand(1);
    CHECK_EQ(rand(), 16838);
    CHECK_EQ(rand(), 5758);
    CHECK_EQ(rand(), 10113);
    CHECK_EQ(sl_test_legacy_libc_c(), 0);
    // std::rand is MSL's too, as a header included after the forced one, such as <algorithm>, spells it.
    std::srand(1);
    CHECK_EQ(std::rand(), 16838);
}

TEST_CASE("memcpy moves overlapping bytes as the console's did") {
    CHECK_EQ(std::strcmp(SL_TEST_NAME(memcpy), "memmove"), 0);
    char up[] = "abcdefgh";
    std::memcpy(up + 1, up, 6);
    CHECK_EQ(std::strcmp(up, "aabcdefh"), 0);
    char down[] = "abcdefgh";
    memcpy(down, down + 1, 6);
    CHECK_EQ(std::strcmp(down, "bcdefggh"), 0);
}
