// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/legacy/types.h>

#include "sl_test.hpp"

#include <climits>
#include <cstdint>
#include <type_traits>

extern "C" int sl_test_legacy_types_c(void);

TEST_CASE("the console typedefs keep their widths and signedness on every host") {
    static_assert(sizeof(s8) == 1 && sizeof(u8) == 1);
    static_assert(sizeof(s16) == 2 && sizeof(u16) == 2);
    static_assert(sizeof(s32) == 4 && sizeof(u32) == 4);
    static_assert(sizeof(s64) == 8 && sizeof(u64) == 8);
    static_assert(std::is_signed_v<s8> && std::is_signed_v<s16> && std::is_signed_v<s32> && std::is_signed_v<s64>);
    static_assert(std::is_unsigned_v<u8> && std::is_unsigned_v<u16> && std::is_unsigned_v<u32> &&
                  std::is_unsigned_v<u64>);
    // s8 is signed char on every host, whatever plain char is.
    static_assert(std::is_same_v<s8, signed char>);
    static_assert(std::is_same_v<vu32, volatile u32> && std::is_same_v<vf32, volatile f32>);
    static_assert(sizeof(f32) == 4 && sizeof(f64) == 8);
    CHECK_EQ(static_cast<u32>(-1), UINT32_MAX);
    CHECK_EQ(static_cast<s32>(UINT32_MAX), -1);
    u32 wide = 0x12345u;
    CHECK_EQ(static_cast<u16>(wide), 0x2345u);
}

TEST_CASE("size_t stays the host's") {
    static_assert(std::is_same_v<decltype(sizeof(int)), size_t>);
    CHECK_EQ(sizeof(size_t), sizeof(void*));
}

TEST_CASE("sonar/legacy/types.h compiles as C") { CHECK_EQ(sl_test_legacy_types_c(), 0); }
