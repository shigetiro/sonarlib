// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/hash.h>
#include <sonar/base/hash.hpp>

#include "sl_test.hpp"

#include <cstring>
#include <string_view>
#include <vector>

extern "C" int sl_test_hash_c(void);

namespace {

constexpr uint64_t prime32 = 2654435761u;
constexpr uint64_t prime64 = 11400714785074694797ull;

// xxHash's sanity-test buffer (cli/xsum_sanity_check.c): the top byte of successive powers of PRIME64.
std::vector<unsigned char> sanity_buffer(size_t size) {
    std::vector<unsigned char> buffer(size);
    uint64_t generator = prime32;
    for (unsigned char& byte : buffer) {
        byte = static_cast<unsigned char>(generator >> 56);
        generator *= prime64;
    }
    return buffer;
}

struct Expected {
    size_t length;
    uint64_t seed0;
    uint64_t seed_prime64;
};

// XXH3_64bits results from xxHash's sanity tests; the lengths cover every size class of the algorithm.
constexpr Expected vectors[] = {
    {0, 0x2D06800538D394C2ull, 0xA8A6B918B2F0364Aull},    {1, 0xC44BDFF4074EECDBull, 0x032BE332DD766EF8ull},
    {6, 0x27B56A84CD2D7325ull, 0x84589C116AB59AB9ull},    {12, 0xA713DAF0DFBB77E7ull, 0xE7303E1B2336DE0Eull},
    {24, 0xA3FE70BF9D3510EBull, 0x850E80FC35BDD690ull},   {48, 0x397DA259ECBA1F11ull, 0xADC2CBAA44ACC616ull},
    {80, 0xBCDEFBBB2C47C90Aull, 0xC6DD0CB699532E73ull},   {195, 0xCD94217EE362EC3Aull, 0xBA68003D370CB3D9ull},
    {2048, 0xDD59E2C3A5F038E0ull, 0x66F81670669ABABCull},
};

// XXH64 results from xxHash's sanity tests, the seed PRIME32 where given.
struct Expected64 {
    size_t length;
    uint64_t seed;
    uint64_t hash;
};
constexpr Expected64 vectors64[] = {
    {0, 0, 0xEF46DB3751D8E999ull},        {0, prime32, 0xAC75FDA2929B17EFull}, {1, 0, 0xE934A84ADB052768ull},
    {1, prime32, 0x5014607643A9B4C3ull},  {4, 0, 0x9136A0DCA57457EEull},       {14, 0, 0x8282DCC4994E35C8ull},
    {14, prime32, 0xC3BD6BF63DEB6DF0ull}, {222, 0, 0xB641AE8CB691C174ull},     {222, prime32, 0x20CB8AB7AE10C14Aull},
    {2048, 0, 0x5940F2752BC04387ull},
};

} // namespace

TEST_CASE("sl_hash_xxh64 matches XXH64 reference vectors") {
    CHECK_EQ(sl_hash_xxh64(nullptr, 0, 0), uint64_t{0xEF46DB3751D8E999ull});
    const std::vector<unsigned char> buffer = sanity_buffer(2048);
    for (const Expected64& v : vectors64)
        CHECK_EQ(sl_hash_xxh64(buffer.data(), v.length, v.seed), v.hash);
}

TEST_CASE("sl_hash_xxh3 matches XXH3 reference vectors") {
    CHECK_EQ(sl_hash_xxh3(nullptr, 0, 0), uint64_t{0x2D06800538D394C2ull});
    const std::vector<unsigned char> buffer = sanity_buffer(2048);
    for (const Expected& v : vectors) {
        CHECK_EQ(sl_hash_xxh3(buffer.data(), v.length, 0), v.seed0);
        CHECK_EQ(sl_hash_xxh3(buffer.data(), v.length, prime64), v.seed_prime64);
    }
}

TEST_CASE("streaming equals one-shot across split points") {
    const std::vector<unsigned char> buffer = sanity_buffer(2048);
    const size_t lengths[] = {0, 1, 17, 240, 241, 1000, 2048};
    for (const size_t length : lengths) {
        for (const uint64_t seed : {uint64_t{0}, prime64}) {
            const uint64_t expected = sl_hash_xxh3(buffer.data(), length, seed);
            // Every split into two pieces for short inputs, and a spread of them for long ones.
            const size_t step = length > 300 ? 37 : 1;
            for (size_t split = 0; split <= length; split += step) {
                sl_hash_state state;
                sl_hash_reset(&state, seed);
                sl_hash_update(&state, buffer.data(), split);
                sl_hash_update(&state, buffer.data() + split, length - split);
                CHECK_EQ(sl_hash_digest(&state), expected);
            }
            // Uneven pieces, including empty ones.
            sl_hash_state state;
            sl_hash_reset(&state, seed);
            size_t offset = 0;
            for (size_t piece = 0; offset < length; piece = (piece * 7 + 3) % 97) {
                const size_t take = piece < length - offset ? piece : length - offset;
                sl_hash_update(&state, buffer.data() + offset, take);
                offset += take;
            }
            CHECK_EQ(sl_hash_digest(&state), expected);
        }
    }
}

TEST_CASE("digest leaves the state usable, and a copy continues independently") {
    const std::vector<unsigned char> buffer = sanity_buffer(600);
    sl_hash_state state;
    sl_hash_reset(&state, 0);
    sl_hash_update(&state, buffer.data(), 300);
    CHECK_EQ(sl_hash_digest(&state), sl_hash_xxh3(buffer.data(), 300, 0));
    sl_hash_state fork = state;
    sl_hash_update(&state, buffer.data() + 300, 300);
    CHECK_EQ(sl_hash_digest(&state), sl_hash_xxh3(buffer.data(), 600, 0));
    CHECK_EQ(sl_hash_digest(&fork), sl_hash_xxh3(buffer.data(), 300, 0));
    sl_hash_reset(&state, 5);
    CHECK_EQ(sl_hash_digest(&state), sl_hash_xxh3(nullptr, 0, 5));
}

TEST_CASE("the C header compiles as C11 and works") { CHECK_EQ(sl_test_hash_c(), 0); }

TEST_CASE("C++ key hashes: integers mix, bytes and strings use XXH3") {
    const sonar::Hash<uint32_t> h32;
    CHECK(h32(1) != h32(2));
    CHECK(h32(0) != h32(1));
    // Keys a power of two apart still differ in their low bits.
    CHECK((h32(1u << 20) & 0xFFFF) != (h32(2u << 20) & 0xFFFF));
    CHECK_EQ(sonar::Hash<int64_t>{}(-1), sonar::hash_mix(~uint64_t{0}));

    enum class Kind : uint8_t { a = 3 };
    CHECK_EQ(sonar::Hash<Kind>{}(Kind::a), sonar::Hash<uint8_t>{}(3));

    const std::string_view text = "kits/jsys";
    CHECK_EQ(sonar::Hash<std::string_view>{}(text), sl_hash_xxh3(text.data(), text.size(), 0));

    struct Pair {
        uint32_t a, b;
        bool operator==(const Pair&) const = default;
    };
    const Pair pair{1, 2};
    CHECK_EQ(sonar::Hash<Pair>{}(pair), sonar::hash_bytes(&pair, sizeof pair));

    const uint64_t ab = sonar::hash_combine(sonar::hash_combine(0, 1), 2);
    const uint64_t ba = sonar::hash_combine(sonar::hash_combine(0, 2), 1);
    CHECK(ab != ba);
    static_assert(sonar::hash_combine(1, 2) == sonar::hash_combine(1, 2));
}
