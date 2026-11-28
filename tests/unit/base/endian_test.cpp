// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>

#include "sl_test.hpp"

TEST_CASE("bswap reverses bytes") {
    CHECK_EQ(sl_bswap16(0x1234), 0x3412);
    CHECK_EQ(sl_bswap32(0x12345678u), 0x78563412u);
    CHECK_EQ(sl_bswap64(0x0102030405060708ull), 0x0807060504030201ull);
}

TEST_CASE("big-endian loads read console order at any alignment") {
    const unsigned char bytes[] = {0xff, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc, 0xde, 0xf0};
    CHECK_EQ(sl_load_be16(bytes + 1), 0x1234);
    CHECK_EQ(sl_load_be32(bytes + 1), 0x12345678u);
    CHECK_EQ(sl_load_be64(bytes + 1), 0x123456789abcdef0ull);
    CHECK_EQ(sl_load_le16(bytes + 1), 0x3412);
    CHECK_EQ(sl_load_le32(bytes + 1), 0x78563412u);
}

TEST_CASE("stores round-trip through loads") {
    unsigned char buffer[9] = {};
    sl_store_be32(buffer + 1, 0xdeadbeefu);
    CHECK_EQ(buffer[1], 0xde);
    CHECK_EQ(buffer[4], 0xef);
    CHECK_EQ(sl_load_be32(buffer + 1), 0xdeadbeefu);
    sl_store_be64(buffer + 1, 0x0011223344556677ull);
    CHECK_EQ(sl_load_be64(buffer + 1), 0x0011223344556677ull);
    sl_store_le16(buffer, 0xabcd);
    CHECK_EQ(buffer[0], 0xcd);
}

TEST_CASE("floats keep their bits") {
    // 1.5f is 0x3fc00000 on every IEEE host; the console stores it big-endian.
    const unsigned char one_and_half[] = {0x3f, 0xc0, 0x00, 0x00};
    CHECK_EQ(sl_load_be_f32(one_and_half), 1.5f);
    unsigned char out[8];
    sl_store_be_f64(out, -2.0);
    CHECK_EQ(out[0], 0xc0);
    CHECK_EQ(sl_load_be_f64(out), -2.0);
    // Little-endian: the same bits, the bytes the other way round.
    const unsigned char one_and_half_le[] = {0x00, 0x00, 0xc0, 0x3f};
    CHECK_EQ(sl_load_le_f32(one_and_half_le), 1.5f);
    sl_store_le_f32(out + 1, -1.5f);
    CHECK_EQ(out[4], 0xbf);
    CHECK_EQ(sl_load_le_f32(out + 1), -1.5f);
    sl_store_le_f64(out, -2.0);
    CHECK_EQ(out[7], 0xc0);
    CHECK_EQ(out[0], 0x00);
    CHECK_EQ(sl_load_le_f64(out), -2.0);
}

TEST_CASE("array swaps convert in place") {
    uint32_t words[3] = {0x11223344u, 0xaabbccddu, 0};
    sl_bswap32_array(words, 3);
    CHECK_EQ(words[0], 0x44332211u);
    CHECK_EQ(words[1], 0xddccbbaau);
    uint16_t halves[2] = {0x0102, 0x0304};
    sl_bswap16_array(halves, 2);
    CHECK_EQ(halves[1], 0x0403);
}
