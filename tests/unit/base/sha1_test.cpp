// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/sha1.h>

#include "sl_test.hpp"

#include <cstring>
#include <string>
#include <string_view>

extern "C" int sl_test_sha1_c(void);

namespace {

std::string hex_of(const void* data, size_t size) {
    unsigned char digest[SL_SHA1_SIZE];
    char text[2 * SL_SHA1_SIZE + 1];
    sl_sha1(data, size, digest);
    sl_sha1_hex(digest, text);
    return text;
}

std::string hex_of(std::string_view text) { return hex_of(text.data(), text.size()); }

} // namespace

TEST_CASE("sl_sha1 matches the FIPS 180 examples") {
    // FIPS 180-2 appendix A and the NIST example values for SHA-1.
    CHECK_EQ(hex_of(nullptr, 0), std::string("da39a3ee5e6b4b0d3255bfef95601890afd80709"));
    CHECK_EQ(hex_of("abc"), std::string("a9993e364706816aba3e25717850c26c9cd0d89d"));
    CHECK_EQ(hex_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
             std::string("84983e441c3bd26ebaae4aa1f95129e5e54670f1"));
    CHECK_EQ(hex_of("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnopjklmnopqklmnopqrlmnopqrs"
                    "mnopqrstnopqrstu"),
             std::string("a49b2446a02c645bf419f995b67091253a04a259"));
    const std::string million(1000000, 'a');
    CHECK_EQ(hex_of(million), std::string("34aa973cd4c4daa4f61eeb2bdbad27316534016f"));
}

TEST_CASE("streaming equals one-shot across split points") {
    std::string text;
    for (int i = 0; i < 300; ++i)
        text.push_back(static_cast<char>(i * 37 + 11));
    for (const size_t length : {size_t{0}, size_t{55}, size_t{56}, size_t{63}, size_t{64}, size_t{65}, size_t{300}}) {
        unsigned char expected[SL_SHA1_SIZE];
        sl_sha1(text.data(), length, expected);
        for (size_t split = 0; split <= length; split += length < 70 ? 1 : 13) {
            sl_sha1_state state;
            sl_sha1_reset(&state);
            sl_sha1_update(&state, text.data(), split);
            unsigned char middle[SL_SHA1_SIZE];
            sl_sha1_digest(&state, middle); // a digest leaves the state as it was
            sl_sha1_update(&state, text.data() + split, length - split);
            unsigned char got[SL_SHA1_SIZE];
            sl_sha1_digest(&state, got);
            CHECK(std::memcmp(got, expected, SL_SHA1_SIZE) == 0);
        }
    }
}

TEST_CASE("hex digests read back") {
    unsigned char digest[SL_SHA1_SIZE];
    sl_sha1("abc", 3, digest);
    char text[2 * SL_SHA1_SIZE + 1];
    sl_sha1_hex(digest, text);
    unsigned char parsed[SL_SHA1_SIZE];
    REQUIRE(sl_sha1_parse(text, parsed) == 1);
    CHECK(std::memcmp(parsed, digest, SL_SHA1_SIZE) == 0);
    REQUIRE(sl_sha1_parse("A9993E364706816ABA3E25717850C26C9CD0D89D", parsed) == 1);
    CHECK(std::memcmp(parsed, digest, SL_SHA1_SIZE) == 0);

    std::memset(parsed, 0x55, sizeof parsed);
    CHECK_EQ(sl_sha1_parse("a9993e364706816aba3e25717850c26c9cd0d89", parsed), 0);   // one digit short
    CHECK_EQ(sl_sha1_parse("a9993e364706816aba3e25717850c26c9cd0d89dd", parsed), 0); // one too many
    CHECK_EQ(sl_sha1_parse("a9993e364706816aba3e25717850c26c9cd0d89g", parsed), 0);
    CHECK_EQ(sl_sha1_parse("", parsed), 0);
    CHECK_EQ(parsed[0], 0x55); // untouched on failure
}

TEST_CASE("sha1.h compiles as C") { CHECK_EQ(sl_test_sha1_c(), 0); }
