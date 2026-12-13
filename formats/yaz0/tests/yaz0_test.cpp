// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/yaz0/yaz0.h>

#include "sl_test.hpp"

#include <cstring>
#include <vector>

extern "C" int sl_test_yaz0_c(void);

TEST_CASE("yaz0 compiles and round-trips in C") { CHECK_EQ(sl_test_yaz0_c(), 0); }

TEST_CASE("yaz0 round-trips overlapping RLE, long matches, and literals") {
    std::vector<uint8_t> raw;
    for (int i = 0; i < 300; ++i)
        raw.push_back(static_cast<uint8_t>('A'));
    for (int i = 0; i < 256; ++i)
        raw.push_back(static_cast<uint8_t>(i));
    for (int i = 0; i < 128; ++i)
        raw.push_back(static_cast<uint8_t>(i & 7));

    std::vector<uint8_t> enc(SL_YAZ0_HEADER_SIZE + raw.size() + raw.size() / 4 + 32);
    size_t enc_size = 0;
    REQUIRE_EQ(sl_yaz0_encode(raw.data(), raw.size(), enc.data(), enc.size(), &enc_size), SL_OK);
    CHECK(enc_size < raw.size());
    CHECK(sl_yaz0_is_compressed(enc.data(), enc_size) == 1);

    size_t decoded_size = 0;
    REQUIRE_EQ(sl_yaz0_decoded_size(enc.data(), enc_size, &decoded_size), SL_OK);
    CHECK_EQ(decoded_size, raw.size());

    std::vector<uint8_t> out(raw.size());
    size_t written = 0;
    REQUIRE_EQ(sl_yaz0_decode(enc.data(), enc_size, out.data(), out.size(), &written), SL_OK);
    CHECK_EQ(written, raw.size());
    CHECK(std::memcmp(out.data(), raw.data(), raw.size()) == 0);
}

TEST_CASE("yaz0 rejects invalid magic, short buffer, and out-of-bounds back-reference") {
    const uint8_t bad_magic[16] = {'N', 'O', 'P', 'E'};
    size_t sz = 0;
    CHECK_EQ(sl_yaz0_decoded_size(bad_magic, sizeof(bad_magic), &sz), SL_ERROR_INVALID_ARGUMENT);

    // Crafted stream with back-reference distance 5 at out_pos == 0.
    const uint8_t bad_ref[19] = {'Y', 'a', 'z', '0', 0, 0, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0x00, 0x10, 0x04};
    uint8_t dst[8]{};
    CHECK_EQ(sl_yaz0_decode(bad_ref, sizeof(bad_ref), dst, sizeof(dst), &sz), SL_ERROR_INVALID_ARGUMENT);
}
