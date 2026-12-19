// SPDX-License-Identifier: GPL-3.0-or-later
// sl-schema: the converters it writes from schema_test.schema into schema_test.h's structures, its parser's errors,
// its description of targets, counts and order, and its output's determinism, unchanged for a schema without a
// target. schema_walk_test.cpp walks regions through the visitors it writes. docs/file-formats.md describes the
// schema files under "Schema files".
#include "schema.hpp"

#include "schema_test.schema.h"

#include <sonar/base/sha1.h>

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#ifndef SL_TEST_SCHEMA_TOOL
#error "SL_TEST_SCHEMA_TOOL must name the sl-schema executable"
#endif
#ifndef SL_TEST_SCHEMA_FILE
#error "SL_TEST_SCHEMA_FILE must name schema_test.schema"
#endif
#ifndef SL_TEST_TESTS_DIR
#error "SL_TEST_TESTS_DIR must name the tests directory"
#endif

using sonar::test::read_host_file;
using sonar::test::TempDir;

extern "C" int sl_test_schema_c(void);

namespace {

// The console's bytes, junk in the padding.
const uint8_t scalars_bytes[TEST_SCALARS_CONSOLE_SIZE] = {
    0xFE, 0x80, 0xBE, 0xEF, 0xFF, 0xFE, 0xAA, 0xAA, // a_u8, a_s8, a_u16, a_s16, padding
    0xDE, 0xAD, 0xBE, 0xEF, 0x80, 0x00, 0x00, 0x00, // a_u32, a_s32
    0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, // a_u64
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, // a_s64
    0x3F, 0xC0, 0x00, 0x00, 0xAA, 0xAA, 0xAA, 0xAA, // a_f32, padding
    0xC0, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // a_f64
    0x80, 0x01, 0x7F, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, // kind, widened, padding
};

const uint8_t arrays_bytes[TEST_ARRAYS_CONSOLE_SIZE] = {
    0x00, 0x01, 0x02, 0x03, 0xFF, 0xFF,             // values
    0x01, 0xFF, 0x7F, 0x80, 0x02, 0xFE,             // grid
    0x00, 0x10, 0xFF, 0xF0, 0x7F, 0xFF, 0x80, 0x00, // points
    0x00, 0x01, 0x00, 0x02, 0x00, 0x03, 0x00, 0x04, // lines[0]
    0x00, 0x05, 0x00, 0x06, 0x00, 0x07, 0x00, 0x08, // lines[1]
    'F',  'o',  'r',  'e',  's',  't',  0x00, 0xFF, // name
    0x80, 0x01, 0x7F, 0xFF,                         // tag
    0xAA, 0xAA, 0xAA, 0xAA,                         // padding
};

const uint8_t bits_bytes[TEST_BITS_CONSOLE_SIZE] = {
    0xA1, 0x23, 0xBE, 0xEF,                         // kind 0xA, count 0x123, index 0xBEEF
    0xB7, 0xAA, 0xAA, 0xAA,                         // high 5, low 2, padding bits 111; padding
    0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, // top 1, rest 5
};

const uint8_t pointers_bytes[TEST_POINTERS_CONSOLE_SIZE] = {
    0x80, 0x00, 0x12, 0x34, // data
    0x00, 0x00, 0x00, 0x40, // table
    0x80, 0x00, 0x56, 0x78, // owner, which the game sets
    0x00, 0x00, 0x00, 0x03, // count
};

std::vector<uint8_t> node_bytes() {
    std::vector<uint8_t> bytes = {0x00, 0x01, 0xFF, 0xFF, 0xAA, 0xAA, 0xAA, 0xAA}; // origin, padding
    bytes.insert(bytes.end(), pointers_bytes, pointers_bytes + sizeof pointers_bytes);
    bytes.insert(bytes.end(), bits_bytes, bits_bytes + sizeof bits_bytes);
    bytes.insert(bytes.end(), {0x12, 0x34, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA}); // id, padding
    return bytes;
}

// The bytes to_console writes back: the console's, with the padding, padding bits and null pointers 0.
std::vector<uint8_t> cleared(const uint8_t* bytes, size_t size, std::initializer_list<std::pair<size_t, size_t>> zero) {
    std::vector<uint8_t> out(bytes, bytes + size);
    for (const auto& [at, count] : zero)
        std::memset(out.data() + at, 0, count);
    return out;
}

template <class T>
T filled() {
    T value;
    std::memset(&value, 0xCD, sizeof value);
    return value;
}

} // namespace

TEST_CASE("scalars convert at every width, signed and unsigned, and back") {
    test_scalars s = filled<test_scalars>();
    test_Scalars_from_console(&s, scalars_bytes);
    CHECK_EQ(s.a_u8, uint8_t{254});
    CHECK_EQ(s.a_s8, int8_t{-128});
    CHECK_EQ(s.a_u16, uint16_t{0xBEEF});
    CHECK_EQ(s.a_s16, int16_t{-2});
    CHECK_EQ(s.a_u32, uint32_t{0xDEADBEEF});
    CHECK_EQ(s.a_s32, INT32_MIN);
    CHECK_EQ(s.a_u64, uint64_t{0x0123456789ABCDEF});
    CHECK_EQ(s.a_s64, int64_t{-1});
    CHECK_EQ(s.a_f32, 1.5f);
    CHECK_EQ(s.a_f64, -2.5);
    CHECK_EQ(s.kind, TEST_KIND_TREE);
    CHECK_EQ(s.widened, uint32_t{127});
    CHECK_EQ(s.unnamed, 0);

    uint8_t out[TEST_SCALARS_CONSOLE_SIZE];
    std::memset(out, 0xCD, sizeof out);
    REQUIRE_EQ(test_Scalars_to_console(out, &s), 1);
    const std::vector<uint8_t> expected = cleared(scalars_bytes, sizeof scalars_bytes, {{6, 2}, {0x24, 4}, {0x33, 5}});
    CHECK(std::memcmp(out, expected.data(), sizeof out) == 0);
}

TEST_CASE("arrays, nested arrays, structures inside them and bytes convert and back") {
    test_arrays a = filled<test_arrays>();
    test_Arrays_from_console(&a, arrays_bytes);
    CHECK_EQ(a.values[0], uint16_t{1});
    CHECK_EQ(a.values[1], uint16_t{0x203});
    CHECK_EQ(a.values[2], uint16_t{0xFFFF});
    const int8_t grid[2][3] = {{1, -1, 127}, {-128, 2, -2}};
    for (size_t i = 0; i < 2; ++i)
        for (size_t j = 0; j < 3; ++j)
            CHECK_EQ(a.grid[i][j], grid[i][j]);
    CHECK_EQ(a.points[0].x, int16_t{16});
    CHECK_EQ(a.points[0].y, int16_t{-16});
    CHECK_EQ(a.points[1].x, int16_t{32767});
    CHECK_EQ(a.points[1].y, int16_t{-32768});
    for (size_t i = 0; i < 2; ++i) {
        for (size_t j = 0; j < 2; ++j) {
            CHECK_EQ(a.lines[i][j].x, static_cast<int16_t>(4 * i + 2 * j + 1));
            CHECK_EQ(a.lines[i][j].y, static_cast<int16_t>(4 * i + 2 * j + 2));
        }
    }
    CHECK(std::memcmp(a.name, "Forest\0\xFF", 8) == 0);
    CHECK_EQ(a.tag[0], int8_t{-128});
    CHECK_EQ(a.tag[1], int8_t{1});
    CHECK_EQ(a.tag[2], int8_t{127});
    CHECK_EQ(a.tag[3], int8_t{-1});
    CHECK_EQ(a.unnamed, 0.0);

    uint8_t out[TEST_ARRAYS_CONSOLE_SIZE];
    std::memset(out, 0xCD, sizeof out);
    REQUIRE_EQ(test_Arrays_to_console(out, &a), 1);
    const std::vector<uint8_t> expected = cleared(arrays_bytes, sizeof arrays_bytes, {{0x30, 4}});
    CHECK(std::memcmp(out, expected.data(), sizeof out) == 0);
}

TEST_CASE("bits go to their members from the most significant bit and back") {
    test_bits b = filled<test_bits>();
    test_Bits_from_console(&b, bits_bytes);
    CHECK_EQ(b.kind, uint8_t{0xA});
    CHECK_EQ(b.count, uint16_t{0x123});
    CHECK_EQ(b.index, uint16_t{0xBEEF});
    CHECK_EQ(b.high, uint8_t{5});
    CHECK_EQ(b.low, uint8_t{2});
    CHECK_EQ(b.top, uint8_t{1});
    CHECK_EQ(b.rest, uint64_t{5});

    uint8_t out[TEST_BITS_CONSOLE_SIZE];
    std::memset(out, 0xCD, sizeof out);
    REQUIRE_EQ(test_Bits_to_console(out, &b), 1);
    std::vector<uint8_t> expected = cleared(bits_bytes, sizeof bits_bytes, {{5, 3}});
    expected[4] = 0xB0; // the padding bits after low
    CHECK(std::memcmp(out, expected.data(), sizeof out) == 0);

    // Each member gives the field only its own bits.
    b.high = 0xFF;
    REQUIRE_EQ(test_Bits_to_console(out, &b), 1);
    CHECK_EQ(out[4], uint8_t{0xF0});
}

TEST_CASE("pointers keep their offsets widened, null pointers stay 0, and back") {
    test_pointers p = filled<test_pointers>();
    test_Pointers_from_console(&p, pointers_bytes);
    CHECK_EQ(reinterpret_cast<uintptr_t>(p.data), uintptr_t{0x80001234});
    CHECK_EQ(p.table, uintptr_t{0x40});
    CHECK(p.owner == nullptr);
    CHECK_EQ(p.count, uint32_t{3});

    uint8_t out[TEST_POINTERS_CONSOLE_SIZE];
    p.owner = &p; // set by the game at run time, never written back
    REQUIRE_EQ(test_Pointers_to_console(out, &p), 1);
    const std::vector<uint8_t> expected = cleared(pointers_bytes, sizeof pointers_bytes, {{8, 4}});
    CHECK(std::memcmp(out, expected.data(), sizeof out) == 0);

    // An offset past 32 bits has no console form, in the structure or one around it.
    if constexpr (sizeof(uintptr_t) > 4) {
        test_pointers wide = p;
        wide.table = UINTPTR_MAX;
        CHECK_EQ(test_Pointers_to_console(out, &wide), 0);
        wide = p;
        wide.data = reinterpret_cast<const void*>(UINTPTR_MAX);
        CHECK_EQ(test_Pointers_to_console(out, &wide), 0);
        test_node node{};
        node.links.table = UINTPTR_MAX;
        uint8_t node_out[TEST_NODE_CONSOLE_SIZE];
        CHECK_EQ(test_Node_to_console(node_out, &node), 0);
    }
}

TEST_CASE("a structure of structures converts, padding and unnamed members 0, and back") {
    const std::vector<uint8_t> bytes = node_bytes();
    REQUIRE_EQ(bytes.size(), size_t{TEST_NODE_CONSOLE_SIZE});
    test_node n = filled<test_node>();
    test_Node_from_console(&n, bytes.data());
    CHECK(n.unnamed == nullptr);
    CHECK_EQ(n.origin.x, int16_t{1});
    CHECK_EQ(n.origin.y, int16_t{-1});
    CHECK_EQ(n.links.table, uintptr_t{0x40});
    CHECK(n.links.owner == nullptr);
    CHECK_EQ(n.links.count, uint32_t{3});
    CHECK_EQ(n.flags.index, uint16_t{0xBEEF});
    CHECK_EQ(n.flags.rest, uint64_t{5});
    CHECK_EQ(n.id, uint16_t{0x1234});

    uint8_t out[TEST_NODE_CONSOLE_SIZE];
    std::memset(out, 0xCD, sizeof out);
    REQUIRE_EQ(test_Node_to_console(out, &n), 1);
    std::vector<uint8_t> expected =
        cleared(bytes.data(), bytes.size(), {{4, 4}, {0x08 + 8, 4}, {0x18 + 5, 3}, {0x2A, 6}});
    expected[0x18 + 4] = 0xB0;
    CHECK(std::memcmp(out, expected.data(), sizeof out) == 0);
}

namespace {

const uint8_t paths_bytes[TEST_PATHS_CONSOLE_SIZE] = {
    0x12, 0x34, 0x7F, 0xAA, 0xFF, 0x85, 0xAA, 0xAA, // id, inner.a, padding, inner.b, padding
    0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x2A, 0xAA, 0xAA, // info.chain.used, info.chain.count, padding
};

const uint8_t town_bytes[TEST_TOWNMEMORY_CONSOLE_SIZE] = {0x01, 0xAA, 0x12, 0x34, 'A', 'B', 'C', 'D'};
const uint8_t island_bytes[TEST_ISLANDMEMORY_CONSOLE_SIZE] = {0x02, 0xAA, 0xAA, 0xAA, 0x00, 0x01, 0x23, 0x45};

// Choice's bytes with `kind` at 0: the union's 8 bytes at 4, tail at 0x0C.
std::vector<uint8_t> choice_bytes(uint8_t kind) {
    return {kind, 0xAA, 0xAA, 0xAA, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0, 0xBE, 0xEF, 0xAA, 0xAA};
}

// SignedChoice's bytes: mode and flag in the first byte, the union's 4 bytes at 4.
std::vector<uint8_t> signed_choice_bytes(uint8_t mode_flag) {
    return {mode_flag, 0xAA, 0xAA, 0xAA, 0x12, 0x34, 0xFF, 0xFE};
}

// Quest's bytes: base.kind and base.level, padding, then the union's 8 bytes, SignedChoice's for kind 2.
std::vector<uint8_t> quest_bytes(uint8_t kind) {
    std::vector<uint8_t> bytes = {kind, 0x03, 0xAA, 0xAA};
    const std::vector<uint8_t> choice = signed_choice_bytes(0xF3);
    bytes.insert(bytes.end(), choice.begin(), choice.end());
    return bytes;
}

// SignedBits at -1, the most negative values, the most positive and 0: its console bytes, with the padding byte and
// padding bits set, and its members.
struct SignedVector {
    uint8_t bytes[TEST_SIGNEDBITS_CONSOLE_SIZE];
    test_signed_bits values;
};
const SignedVector signed_vectors[] = {
    {{0xFF, 0xAA, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
      0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
     {-1, -1, -1, -1, -1, -1, -1}},
    {{0x90, 0xAA, 0xC0, 0x07, 0x80, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x01, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
     {-4, -16, -1, -2048, INT32_MIN, -(int64_t{1} << 62), INT64_MIN}},
    {{0x6F, 0xAA, 0x3F, 0xF8, 0x7F, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF,
      0xFF, 0xFF, 0xFF, 0xFE, 0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF},
     {3, 15, 0, 2047, INT32_MAX, (int64_t{1} << 62) - 1, INT64_MAX}},
    {{0x00, 0xAA, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
     {0, 0, 0, 0, 0, 0, 0}},
};

const uint8_t packed_bytes[TEST_PACKED_CONSOLE_SIZE] = {
    0xBD, 0xAA, // high 5, delta -3; padding
    0xDF, 0xFE, // flag 1, shape 5, wide -2
    0xBE, 0xEF, // index
    0x12, 0x34, // padding bits
};

const uint8_t calendar_bytes[TEST_CALENDAR_CONSOLE_SIZE] = {0x01, 0x0F, 0x0C, 0x19, 0x07, 0x04, 0x07, 0xE8};

const uint8_t same_bytes[TEST_SAME_CONSOLE_SIZE] = {
    0x00, 0x07, 0x01, 0x05, // id, kind, level
    0x00, 0x03, 0xFF, 0xFD, // origin
    0x12, 0x34, 0x56, 0x78, // u.pair
    'D',  'E',  'F',  0x00, // name
};

// Runs a structure's to_console into bytes filled with 0xCD first.
template <size_t N, class T>
std::vector<uint8_t> to_bytes(int (*to_console)(void*, const T*), const T& value) {
    std::vector<uint8_t> out(N, 0xCD);
    REQUIRE_EQ(to_console(out.data(), &value), 1);
    return out;
}

} // namespace

TEST_CASE("member paths reach an unnamed structure's members and one member of a union") {
    test_paths p = filled<test_paths>();
    test_Paths_from_console(&p, paths_bytes);
    CHECK_EQ(p.id, uint16_t{0x1234});
    CHECK_EQ(p.inner.a, uint8_t{127});
    CHECK_EQ(p.inner.b, int16_t{-123});
    CHECK_EQ(p.info.chain.used, uint32_t{0xDEADBEEF});
    CHECK_EQ(p.info.chain.count, uint16_t{42});
    CHECK(to_bytes<TEST_PATHS_CONSOLE_SIZE>(test_Paths_to_console, p) ==
          cleared(paths_bytes, sizeof paths_bytes, {{3, 1}, {6, 2}, {0x0E, 2}}));
}

TEST_CASE("one C type takes two schemas, each converting its own member of the type's union") {
    test_memory town = filled<test_memory>();
    test_TownMemory_from_console(&town, town_bytes);
    CHECK_EQ(town.kind, uint8_t{1});
    CHECK_EQ(town.place.land.land_id, uint16_t{0x1234});
    CHECK(std::memcmp(town.place.land.name, "ABCD", 4) == 0);
    CHECK(to_bytes<TEST_TOWNMEMORY_CONSOLE_SIZE>(test_TownMemory_to_console, town) ==
          cleared(town_bytes, sizeof town_bytes, {{1, 1}}));

    test_memory island = filled<test_memory>();
    test_IslandMemory_from_console(&island, island_bytes);
    CHECK_EQ(island.kind, uint8_t{2});
    CHECK_EQ(island.place.island.furniture, uint32_t{0x12345});
    CHECK(to_bytes<TEST_ISLANDMEMORY_CONSOLE_SIZE>(test_IslandMemory_to_console, island) ==
          cleared(island_bytes, sizeof island_bytes, {{1, 3}}));
}

TEST_CASE("a union a u8 field decides converts the case its value names and copies a value no case names") {
    // Case 1 names the union's first 4 bytes: the other 4 are 0 on the host and in to_console.
    std::vector<uint8_t> bytes = choice_bytes(1);
    test_choice c = filled<test_choice>();
    test_Choice_from_console(&c, bytes.data());
    CHECK_EQ(c.kind, uint8_t{1});
    CHECK_EQ(c.u.point.x, uint16_t{0x1234});
    CHECK_EQ(c.u.point.y, uint16_t{0x5678});
    CHECK_EQ(c.u.raw[4] | c.u.raw[5] | c.u.raw[6] | c.u.raw[7], 0);
    CHECK_EQ(c.tail, uint16_t{0xBEEF});
    CHECK(to_bytes<TEST_CHOICE_CONSOLE_SIZE>(test_Choice_to_console, c) ==
          cleared(bytes.data(), bytes.size(), {{1, 3}, {8, 4}, {0x0E, 2}}));

    // Case 2,0x10 reads a u32 over the same bytes.
    for (const uint8_t kind : {uint8_t{2}, uint8_t{0x10}}) {
        bytes = choice_bytes(kind);
        c = filled<test_choice>();
        test_Choice_from_console(&c, bytes.data());
        CHECK_EQ(c.u.word, uint32_t{0x12345678});
        CHECK(to_bytes<TEST_CHOICE_CONSOLE_SIZE>(test_Choice_to_console, c) ==
              cleared(bytes.data(), bytes.size(), {{1, 3}, {8, 4}, {0x0E, 2}}));
    }

    // A value no case names: the union's 8 bytes as they are, both ways.
    bytes = choice_bytes(3);
    c = filled<test_choice>();
    test_Choice_from_console(&c, bytes.data());
    CHECK(std::memcmp(c.u.raw, bytes.data() + 4, 8) == 0);
    CHECK(to_bytes<TEST_CHOICE_CONSOLE_SIZE>(test_Choice_to_console, c) ==
          cleared(bytes.data(), bytes.size(), {{1, 3}, {0x0E, 2}}));

    // The port's member picks the case both ways.
    c.kind = 1;
    c.u.point.x = 0x0102;
    c.u.point.y = 0x0304;
    const std::vector<uint8_t> out = to_bytes<TEST_CHOICE_CONSOLE_SIZE>(test_Choice_to_console, c);
    CHECK(std::vector<uint8_t>(out.begin() + 4, out.begin() + 12) ==
          std::vector<uint8_t>({0x01, 0x02, 0x03, 0x04, 0x00, 0x00, 0x00, 0x00}));
}

TEST_CASE("a union a signed bits member decides takes negative values and an else") {
    // Case -1: an s16 at the union's offset 2.
    std::vector<uint8_t> bytes = signed_choice_bytes(0xF3);
    test_signed_choice c = filled<test_signed_choice>();
    test_SignedChoice_from_console(&c, bytes.data());
    CHECK_EQ(c.mode, int8_t{-1});
    CHECK_EQ(c.flag, uint8_t{3});
    CHECK_EQ(c.u.value, int16_t{-2});
    CHECK(to_bytes<TEST_SIGNEDCHOICE_CONSOLE_SIZE>(test_SignedChoice_to_console, c) ==
          cleared(bytes.data(), bytes.size(), {{1, 3}, {4, 2}}));

    // Case -8,7: the union's bytes as bytes.
    for (const uint8_t mode_flag : {uint8_t{0x80}, uint8_t{0x7F}}) {
        bytes = signed_choice_bytes(mode_flag);
        c = filled<test_signed_choice>();
        test_SignedChoice_from_console(&c, bytes.data());
        CHECK_EQ(c.mode, mode_flag == 0x80 ? int8_t{-8} : int8_t{7});
        CHECK(std::memcmp(c.u.bytes, bytes.data() + 4, 4) == 0);
        CHECK(to_bytes<TEST_SIGNEDCHOICE_CONSOLE_SIZE>(test_SignedChoice_to_console, c) ==
              cleared(bytes.data(), bytes.size(), {{1, 3}}));
    }

    // Any other value: the else's two u16s.
    bytes = signed_choice_bytes(0x25);
    c = filled<test_signed_choice>();
    test_SignedChoice_from_console(&c, bytes.data());
    CHECK_EQ(c.mode, int8_t{2});
    CHECK_EQ(c.u.halves[0], uint16_t{0x1234});
    CHECK_EQ(c.u.halves[1], uint16_t{0xFFFE});
    CHECK(to_bytes<TEST_SIGNEDCHOICE_CONSOLE_SIZE>(test_SignedChoice_to_console, c) ==
          cleared(bytes.data(), bytes.size(), {{1, 3}}));
}

TEST_CASE("a union a structure field's member decides holds a structure with a union of its own") {
    std::vector<uint8_t> bytes = quest_bytes(0);
    test_quest q = filled<test_quest>();
    test_Quest_from_console(&q, bytes.data());
    CHECK_EQ(q.base.kind, uint8_t{0});
    CHECK_EQ(q.base.level, uint8_t{3});
    CHECK_EQ(q.info.deliver.item, uint16_t{0xFFFE});
    CHECK(to_bytes<TEST_QUEST_CONSOLE_SIZE>(test_Quest_to_console, q) ==
          cleared(bytes.data(), bytes.size(), {{2, 2}, {4, 6}}));

    bytes = quest_bytes(1);
    q = filled<test_quest>();
    test_Quest_from_console(&q, bytes.data());
    CHECK_EQ(q.info.find.target, uint32_t{0xF3AAAAAA});
    CHECK(to_bytes<TEST_QUEST_CONSOLE_SIZE>(test_Quest_to_console, q) ==
          cleared(bytes.data(), bytes.size(), {{2, 2}, {8, 4}}));

    // Case 2: SignedChoice's own union, decided by its own member.
    bytes = quest_bytes(2);
    q = filled<test_quest>();
    test_Quest_from_console(&q, bytes.data());
    CHECK_EQ(q.info.nested.mode, int8_t{-1});
    CHECK_EQ(q.info.nested.flag, uint8_t{3});
    CHECK_EQ(q.info.nested.u.value, int16_t{-2});
    CHECK(to_bytes<TEST_QUEST_CONSOLE_SIZE>(test_Quest_to_console, q) ==
          cleared(bytes.data(), bytes.size(), {{2, 2}, {5, 3}, {8, 2}}));

    // The empty else converts nothing: the union is 0 both ways.
    bytes = quest_bytes(9);
    q = filled<test_quest>();
    test_Quest_from_console(&q, bytes.data());
    const test_quest zero{};
    CHECK(std::memcmp(&q.info, &zero.info, sizeof q.info) == 0);
    CHECK(to_bytes<TEST_QUEST_CONSOLE_SIZE>(test_Quest_to_console, q) ==
          cleared(bytes.data(), bytes.size(), {{2, 2}, {4, 8}}));
}

TEST_CASE("signed bits of every width sign-extend from their top bit, and back") {
    for (const SignedVector& v : signed_vectors) {
        test_signed_bits b = filled<test_signed_bits>();
        test_SignedBits_from_console(&b, v.bytes);
        CHECK_EQ(b.s3, v.values.s3);
        CHECK_EQ(b.s5, v.values.s5);
        CHECK_EQ(b.s1, v.values.s1);
        CHECK_EQ(b.s12, v.values.s12);
        CHECK_EQ(b.s32, v.values.s32);
        CHECK_EQ(b.s63, v.values.s63);
        CHECK_EQ(b.s64, v.values.s64);

        // The members written by hand give the bytes, padding and padding bits 0.
        std::vector<uint8_t> expected = cleared(v.bytes, sizeof v.bytes, {{1, 1}});
        expected[3] &= 0xF8;
        expected[15] &= 0xFE;
        CHECK(to_bytes<TEST_SIGNEDBITS_CONSOLE_SIZE>(test_SignedBits_to_console, v.values) == expected);
    }
}

TEST_CASE("bits members may be C bit-fields, signed or not, and enums") {
    test_packed p = filled<test_packed>();
    test_Packed_from_console(&p, packed_bytes);
    CHECK_EQ(p.high, 5u);
    CHECK_EQ(p.delta, -3);
    CHECK_EQ(p.flag, 1u);
    CHECK_EQ(p.shape, TEST_SHAPE_SQUARE);
    CHECK_EQ(p.wide, -2);
    CHECK_EQ(p.index, 0xBEEFu);
    CHECK(to_bytes<TEST_PACKED_CONSOLE_SIZE>(test_Packed_to_console, p) ==
          cleared(packed_bytes, sizeof packed_bytes, {{1, 1}, {6, 2}}));

    // The most negative and most positive values of the signed bit-fields.
    p.high = 0;
    p.delta = -16;
    p.flag = 0;
    p.shape = TEST_SHAPE_ROUND;
    p.wide = 2047;
    p.index = 0;
    const std::vector<uint8_t> out = to_bytes<TEST_PACKED_CONSOLE_SIZE>(test_Packed_to_console, p);
    CHECK(out == std::vector<uint8_t>({0x10, 0x00, 0x07, 0xFF, 0x00, 0x00, 0x00, 0x00}));
    test_packed back = filled<test_packed>();
    test_Packed_from_console(&back, out.data());
    CHECK_EQ(back.delta, -16);
    CHECK_EQ(back.wide, 2047);
}

TEST_CASE("a union type whose member is always the same converts as an array of structure fields") {
    test_calendar c = filled<test_calendar>();
    test_Calendar_from_console(&c, calendar_bytes);
    const uint8_t days[3][2] = {{1, 15}, {12, 25}, {7, 4}};
    for (size_t i = 0; i < 3; ++i) {
        CHECK_EQ(c.days[i].md.month, days[i][0]);
        CHECK_EQ(c.days[i].md.day, days[i][1]);
    }
    CHECK_EQ(c.year, uint16_t{2024});
    CHECK(to_bytes<TEST_CALENDAR_CONSOLE_SIZE>(test_Calendar_to_console, c) ==
          std::vector<uint8_t>(calendar_bytes, calendar_bytes + sizeof calendar_bytes));
}

namespace {

// Runs a structure's update_console over bytes filled with 0xA5.
template <size_t N, class T>
std::vector<uint8_t> update_bytes(int (*update_console)(void*, const T*), const T& value) {
    std::vector<uint8_t> out(N, 0xA5);
    REQUIRE_EQ(update_console(out.data(), &value), 1);
    return out;
}

// `bytes` with each range set to 0xA5.
std::vector<uint8_t> kept(const std::vector<uint8_t>& bytes, std::initializer_list<std::pair<size_t, size_t>> ranges) {
    std::vector<uint8_t> out = bytes;
    for (const auto& [at, count] : ranges)
        std::memset(out.data() + at, 0xA5, count);
    return out;
}

} // namespace

TEST_CASE("update_console writes the fields a schema names and keeps every other byte") {
    // Padding, and the union's bytes case 1 does not name; to_console zeroes them.
    const std::vector<uint8_t> choice = choice_bytes(1);
    test_choice c;
    test_Choice_from_console(&c, choice.data());
    CHECK(update_bytes<TEST_CHOICE_CONSOLE_SIZE>(test_Choice_update_console, c) ==
          kept(choice, {{1, 3}, {8, 4}, {0x0E, 2}}));
    CHECK(to_bytes<TEST_CHOICE_CONSOLE_SIZE>(test_Choice_to_console, c) ==
          cleared(choice.data(), choice.size(), {{1, 3}, {8, 4}, {0x0E, 2}}));

    // A union in a structure field's case, and an empty else.
    const std::vector<uint8_t> nested = quest_bytes(2);
    test_quest q;
    test_Quest_from_console(&q, nested.data());
    CHECK(update_bytes<TEST_QUEST_CONSOLE_SIZE>(test_Quest_update_console, q) ==
          kept(nested, {{2, 2}, {5, 3}, {8, 2}}));
    const std::vector<uint8_t> other = quest_bytes(9);
    test_Quest_from_console(&q, other.data());
    CHECK(update_bytes<TEST_QUEST_CONSOLE_SIZE>(test_Quest_update_console, q) == kept(other, {{2, 2}, {4, 8}}));

    // The bits no member names, and a padding byte.
    test_packed p;
    test_Packed_from_console(&p, packed_bytes);
    const std::vector<uint8_t> packed(packed_bytes, packed_bytes + sizeof packed_bytes);
    CHECK(update_bytes<TEST_PACKED_CONSOLE_SIZE>(test_Packed_update_console, p) == kept(packed, {{1, 1}, {6, 2}}));
    std::vector<uint8_t> expected = cleared(bits_bytes, sizeof bits_bytes, {});
    expected[4] = 0xB5; // high and low, and the padding bits after them as they were
    std::memset(expected.data() + 5, 0xA5, 3);
    test_bits b;
    test_Bits_from_console(&b, bits_bytes);
    CHECK(update_bytes<TEST_BITS_CONSOLE_SIZE>(test_Bits_update_console, b) == expected);

    // A null pointer is not written; structure fields keep theirs too.
    const std::vector<uint8_t> node = node_bytes();
    test_node n;
    test_Node_from_console(&n, node.data());
    std::vector<uint8_t> node_expected = kept(node, {{4, 4}, {0x08 + 8, 4}, {0x18 + 5, 3}, {0x2A, 6}});
    node_expected[0x18 + 4] = 0xB5;
    CHECK(update_bytes<TEST_NODE_CONSOLE_SIZE>(test_Node_update_console, n) == node_expected);

    // An offset past 32 bits fails it as it fails to_console.
    if constexpr (sizeof(uintptr_t) > 4) {
        n.links.table = UINTPTR_MAX;
        uint8_t out[TEST_NODE_CONSOLE_SIZE];
        CHECK_EQ(test_Node_update_console(out, &n), 0);
    }
}

TEST_CASE("a same structure's port type has the console's layout, asserted in the generated source") {
    test_same s = filled<test_same>();
    test_Same_from_console(&s, same_bytes);
    CHECK_EQ(s.id, uint16_t{7});
    CHECK_EQ(s.kind, uint8_t{1});
    CHECK_EQ(s.level, uint8_t{5});
    CHECK_EQ(s.origin.x, int16_t{3});
    CHECK_EQ(s.origin.y, int16_t{-3});
    CHECK_EQ(s.u.pair.a, uint16_t{0x1234});
    CHECK_EQ(s.u.pair.b, uint16_t{0x5678});
    CHECK(std::memcmp(s.name, "DEF", 4) == 0);
    CHECK(to_bytes<TEST_SAME_CONSOLE_SIZE>(test_Same_to_console, s) ==
          std::vector<uint8_t>(same_bytes, same_bytes + sizeof same_bytes));

    sonar::schema::Schema schema;
    sonar::schema::Error error;
    REQUIRE(sonar::schema::parse(read_host_file(SL_TEST_SCHEMA_FILE), schema, error));
    const std::string source = sonar::schema::generate(schema, "test", "schema_test.schema.h", {}).source;
    CHECK(source.find("#include <stddef.h>") != std::string::npos);
    CHECK(source.find("TEST_SCHEMA_ASSERT(sizeof(test_same) == 16u, ") != std::string::npos);
    // Each member's offset and element size, a case's lines at the union's offset plus theirs.
    const struct {
        const char* member;
        const char* offset;
        const char* element;
        const char* size;
    } members[] = {
        {"id", "0", "id", "2"},
        {"kind", "2", "kind", "1"},
        {"level", "3", "level", "1"},
        {"origin", "4", "origin", "4"},
        {"u", "8", "u", "4"},
        {"u.pair.a", "8", "u.pair.a", "2"},
        {"u.pair.b", "10", "u.pair.b", "2"},
        {"u.word", "8", "u.word", "4"},
        {"name", "12", "name[0]", "1"},
    };
    for (const auto& m : members) {
        CHECK(source.find("TEST_SCHEMA_ASSERT(offsetof(test_same, " + std::string(m.member) + ") == " + m.offset +
                          "u, ") != std::string::npos);
        CHECK(source.find("TEST_SCHEMA_ASSERT(sizeof dst->" + std::string(m.element) + " == " + m.size + "u, ") !=
              std::string::npos);
    }
    // Only a same structure's.
    CHECK(source.find("offsetof(test_choice") == std::string::npos);
    CHECK(source.find("sizeof(test_choice)") == std::string::npos);

    // A schema without one includes no stddef.h.
    REQUIRE(sonar::schema::parse("struct A size 4 type \"a\"\n    u32 x 0\nend\n", schema, error));
    CHECK(sonar::schema::generate(schema, "test", "a.h", {}).source.find("stddef") == std::string::npos);
}

TEST_CASE("the converters build and run as C") { CHECK_EQ(sl_test_schema_c(), 0); }

namespace {

// The line of the first error in a schema, or 0 when it parses.
int error_line(const char* text) {
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    if (sonar::schema::parse(text, schema, error))
        return 0;
    CHECK(!error.message.empty());
    return error.line;
}

} // namespace

TEST_CASE("each schema error names its line") {
    // A field past the size.
    CHECK_EQ(error_line("# a comment\n"
                        "struct A size 4 type \"a\"\n"
                        "    u32 x 2\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 4 type \"a\"\n"
                        "    u8 x[5] 0 bytes\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 4 type \"a\"\n"
                        "end\n"
                        "struct B size 4 type \"b\"\n"
                        "    A a 1\n"
                        "end\n"),
             4);
    // Two fields over one byte.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u32 x 0\n"
                        "\n"
                        "    u16 y 3\n"
                        "end\n"),
             4);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u16 y 4\n"
                        "    bits u32 2 { a:1 }\n"
                        "end\n"),
             3);
    // A type or structure not declared before.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    B b 0\n"
                        "end\n"
                        "struct B size 4 type \"b\"\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u24 b 0\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    A self 0\n"
                        "end\n"),
             2);
    // A policy on the wrong type.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u16 x[2] 0 bytes\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x 0 bytes\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u32 x 0 null\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    ptr x 0 bytes\n"
                        "end\n"),
             2);
    // Bits past their field's width, or of a type that is not an integer.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits u8 0 { a:5 b:4 }\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits f32 0 { a:5 }\n"
                        "end\n"),
             2);
    // A member named twice.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x 0\n"
                        "    u8 x 1\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x 0\n"
                        "    bits u8 1 { y:1 x:1 }\n"
                        "end\n"),
             3);
    // A structure named twice.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "end\n"
                        "struct A size 8 type \"b\"\n"
                        "end\n"),
             3);
    // Malformed lines.
    CHECK_EQ(error_line("struct A size\n"), 1);
    CHECK_EQ(error_line("struct A size 8 type a\n"
                        "end\n"),
             1);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x 0x\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x[0] 0\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 x 0 widened\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits u8 0 { a:0 }\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("u8 x 0\n"), 1);
    CHECK_EQ(error_line("end\n"), 1);
    CHECK_EQ(error_line("\n"
                        "struct A size 8 type \"a\"\n"
                        "    u8 x 0\n"),
             2);

    // The test's own schema parses.
    CHECK_EQ(error_line(read_host_file(SL_TEST_SCHEMA_FILE).c_str()), 0);
}

TEST_CASE("each error in paths, unions, signed bits and same names its line") {
    // A path with an empty or invalid part, or a count before its last part.
    for (const char* member : {"a..b", ".a", "a.", "a.1b", "a.b-c", "a[2].b"}) {
        CHECK_EQ(error_line(("struct A size 8 type \"a\"\n"
                             "    u8 " +
                             std::string(member) +
                             " 0\n"
                             "end\n")
                                .c_str()),
                 2);
    }
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits u8 0 { a..b:1 }\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits u8 0 { a.b:1 c.d:2s }\n"
                        "end\n"),
             0);
    // Two lines naming one path, in one case or in two.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 a.b 0\n"
                        "    u8 a.b 1\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u8 x 0\n"
                        "    case 2\n"
                        "        u8 x 1\n"
                        "    end\n"
                        "end\n"),
             7);

    // by naming a member below the union, an unknown member, an array, a ptr, a structure, a member of an array of
    // structures, or a member that is not an integer.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u8 x 0\n"
                        "    end\n"
                        "    u8 kind 0\n"
                        "end\n"),
             2);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by mode\n"
                        "    end\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind[2] 0\n"
                        "    union u 4 4 by kind\n"
                        "    end\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    ptr kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    end\n"
                        "end\n"),
             3);
    const std::string base = "struct B size 2 type \"b\"\n"
                             "    u8 kind 0\n"
                             "end\n";
    CHECK_EQ(error_line((base + "struct A size 8 type \"a\"\n"
                                "    B base 0\n"
                                "    union u 4 4 by base\n"
                                "    end\n"
                                "end\n")
                            .c_str()),
             6);
    CHECK_EQ(error_line((base + "struct A size 8 type \"a\"\n"
                                "    B base[2] 0\n"
                                "    union u 4 4 by base.kind\n"
                                "    end\n"
                                "end\n")
                            .c_str()),
             6);
    CHECK_EQ(error_line((base + "struct A size 8 type \"a\"\n"
                                "    B base 0\n"
                                "    union u 4 4 by base.level\n"
                                "    end\n"
                                "end\n")
                            .c_str()),
             6);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    f32 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    end\n"
                        "end\n"),
             3);
    // ...or a member converted inside a union.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 2 2 by kind\n"
                        "    case 1\n"
                        "        u8 inner 0\n"
                        "    end\n"
                        "    union v 4 4 by u.inner\n"
                        "    end\n"
                        "end\n"),
             7);
    // by a member of a structure field, or a signed one, parses.
    CHECK_EQ(error_line((base + "struct A size 8 type \"a\"\n"
                                "    B base 0\n"
                                "    union u 4 4 by base.kind\n"
                                "    case 1\n"
                                "        u8 x 0\n"
                                "    end\n"
                                "end\n")
                            .c_str()),
             0);

    // A negative value for an unsigned member, a value past a signed member's range, or a value twice.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case -1\n"
                        "    end\n"
                        "end\n"),
             4);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits u8 0 { kind:4 }\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "    case 2,-3\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    s32 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case -0x8000000000000000,0x7FFFFFFFFFFFFFFF\n"
                        "    case 0x8000000000000000\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    s32 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case -0x8000000000000001\n"
                        "    end\n"
                        "end\n"),
             4);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "    case 2,0x1\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    s8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case -2,-2\n"
                        "    end\n"
                        "end\n"),
             4);
    // A malformed value list.
    for (const char* values : {"1,", ",1", "1,,2", "-", "x", "1 2"}) {
        CHECK_EQ(error_line(("struct A size 8 type \"a\"\n"
                             "    s8 kind 0\n"
                             "    union u 4 4 by kind\n"
                             "    case " +
                             std::string(values) +
                             "\n"
                             "    end\n"
                             "end\n")
                                .c_str()),
                 4);
    }

    // A case line past the union's size, before the union, or over the line before it in its case; lines in two
    // cases may overlap.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u32 x 2\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        bits u16 3 { x:1 }\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u16 x 0\n"
                        "        u16 y 1\n"
                        "    end\n"
                        "end\n"),
             6);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u16 x 0\n"
                        "    case 2\n"
                        "        u16 y 1\n"
                        "    else\n"
                        "        u32 z 0\n"
                        "    end\n"
                        "end\n"),
             0);
    // The union over a line before it, or a line after it over the union.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u16 kind 0\n"
                        "    union u 1 4 by kind\n"
                        "    end\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 2 by kind\n"
                        "    end\n"
                        "    u16 tail 5\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 8 by kind\n"
                        "    end\n"
                        "end\n"),
             3);

    // A union inside a case, a union whose member has a count, and a malformed union line.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        union v 0 2 by kind\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u[2] 4 2 by kind\n"
                        "    end\n"
                        "end\n"),
             3);
    for (const char* line : {"union u 4 4 kind", "union u 4 4 with kind", "union u 4 by kind", "union u 4 4 by",
                             "union u 4 4 by kind more", "union u 4 4 by kind..x"}) {
        CHECK_EQ(error_line(("struct A size 8 type \"a\"\n"
                             "    u8 kind 0\n"
                             "    " +
                             std::string(line) +
                             "\n"
                             "    end\n"
                             "end\n")
                                .c_str()),
                 3);
    }

    // case or else outside a union, a case after the else, and a second else.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    case 1\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    else\n"
                        "end\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    end\n"
                        "    case 1\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("case 1\n"), 1);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    else\n"
                        "    case 1\n"
                        "    end\n"
                        "end\n"),
             5);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    else\n"
                        "    else\n"
                        "    end\n"
                        "end\n"),
             5);
    // A line in a union before its first case.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "        u8 x 0\n"
                        "    case 1\n"
                        "    end\n"
                        "end\n"),
             4);
    // A union with no end: at the end of the file, or with only its structure's end after it.
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u8 x 0\n"),
             3);
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    u8 kind 0\n"
                        "    union u 4 4 by kind\n"
                        "    case 1\n"
                        "        u8 x 0\n"
                        "end\n"),
             1);
    // union, case and else name no structure.
    for (const char* name : {"union", "case", "else"}) {
        CHECK_EQ(error_line(("struct " + std::string(name) +
                             " size 8 type \"a\"\n"
                             "end\n")
                                .c_str()),
                 1);
    }

    // A malformed signed bits member.
    for (const char* member : {"a:3x", "a:s", "a:0s", "a:3ss", "a:3S", "a:-3"}) {
        CHECK_EQ(error_line(("struct A size 8 type \"a\"\n"
                             "    bits u8 0 { " +
                             std::string(member) +
                             " }\n"
                             "end\n")
                                .c_str()),
                 2);
    }
    CHECK_EQ(error_line("struct A size 8 type \"a\"\n"
                        "    bits u8 0 { a:5s b:4s }\n"
                        "end\n"),
             2);

    // same on a structure with its size or type missing, or a word after it.
    for (const char* line :
         {"struct A size 8 same", "struct A type \"a\" same", "struct A same", "struct A size 8 type same",
          "struct A size 8 type \"a\" same more", "struct A size 8 type \"a\" equal"}) {
        CHECK_EQ(error_line((std::string(line) + "\n"
                                                 "end\n")
                                .c_str()),
                 1);
    }
}

namespace {

// The first error in a schema as "LINE: message", or "ok" when it parses.
std::string error_of(const std::string& text) {
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    if (sonar::schema::parse(text, schema, error))
        return "ok";
    return std::to_string(error.line) + ": " + error.message;
}

// Structures Inner and Leaf, then structure A's lines 20 to 25 and `lines` from line 26, then A's end. Leaf has each
// kind of member an until may name or refuse, A each kind a by may count by or refuse.
std::string targets_schema(const std::string& lines) {
    return "struct Inner size 4 type \"inner\"\n" // 1
           "    u16 a 0\n"
           "    u16 b 2\n"
           "end\n"
           "struct Leaf size 0x24 type \"leaf\"\n" // 5
           "    u32 id 0\n"
           "    s16 tag 4\n"
           "    bits u8 6 { last:1 kind:7 }\n"
           "    f32 weight 8\n"
           "    u8 code[2] 0xC\n" // 10
           "    ptr next 0x10\n"
           "    union u 0x14 4 by id\n"
           "    case 1\n"
           "        u32 word 0\n"
           "    end\n" // 15
           "    Inner in 0x18\n"
           "    Inner ins[2] 0x1C\n"
           "end\n"
           "struct A size 0x40 type \"a\"\n"
           "    u16 count 0\n" // 20
           "    u16 list[2] 2\n"
           "    f32 weight 8\n"
           "    Inner in 0xC\n"
           "    Inner ins[2] 0x10\n"
           "    ptr p 0x18\n" // 25
           + lines + "end\n";
}

// Line 26 of targets_schema: ptr x at 0x1C with `targets` after it.
std::string target_line(const std::string& targets) { return targets_schema("    ptr x 0x1C " + targets + "\n"); }

} // namespace

TEST_CASE("each error in targets and counts names its line") {
    // The forms that parse: each count, a structure declared later or the structure itself, 4 levels.
    for (const char* targets : {"-> Leaf",
                                "-> Leaf [1]",
                                "-> Leaf [0x10]",
                                "-> Leaf [ 2 ]",
                                "-> A",
                                "-> Later",
                                "-> u16 [by count]",
                                "-> Leaf [by in.a]",
                                "-> s8 [until == -128]",
                                "-> u64 [until == 0xFFFFFFFFFFFFFFFF]",
                                "-> Leaf [extent]",
                                "-> Leaf [call leaves]",
                                "-> string",
                                "-> ptr [3] -> string",
                                "-> ptr [until == 0] -> Leaf [by count]",
                                "-> ptr -> ptr -> ptr -> Leaf",
                                "offset -> Leaf",
                                "-> Leaf [until id == 7]",
                                "-> Leaf [until tag == -1]",
                                "-> Leaf [until tag == 32767]",
                                "-> Leaf [until last == 1]",
                                "-> Leaf [until kind == 127]",
                                "-> Leaf [until next == 0]",
                                "-> Leaf [until in.b == 3]"}) {
        CHECK_EQ(error_of(targets_schema("    ptr x 0x1C " + std::string(targets) +
                                         "\n"
                                         "end\n"
                                         "struct Later size 4 type \"later\"\n"
                                         "    u32 v 0\n"))
                     .c_str(),
                 "ok");
    }

    // Targets on a field that is not a ptr or is null, and levels that cannot be.
    CHECK_EQ(error_of(targets_schema("    u32 x 0x1C -> Leaf\n")).c_str(), "26: only a ptr has a target, not u32");
    CHECK_EQ(error_of(target_line("null -> Leaf")).c_str(), "26: a null ptr has no target: the game sets it");
    CHECK_EQ(error_of(target_line("-> Leaf -> Leaf")).c_str(), "26: a further -> follows only a ptr target, not Leaf");
    CHECK_EQ(error_of(target_line("-> string -> u8")).c_str(),
             "26: a further -> follows only a ptr target, not string");
    CHECK_EQ(error_of(target_line("-> ptr -> ptr -> ptr -> ptr -> Leaf")).c_str(),
             "26: a ptr's targets go 4 levels deep at most");
    CHECK_EQ(error_of(target_line("-> ptr [2]")).c_str(),
             "26: a ptr target needs a further -> for what its pointers point to");
    CHECK_EQ(error_of(target_line("-> string [2]")).c_str(), "26: a string's count is its NUL, so it takes none");
    CHECK_EQ(error_of(target_line("-> string [until == 0]")).c_str(),
             "26: a string's count is its NUL, so it takes none");
    // A structure target is found after the last line, so an error on a later line comes first.
    CHECK_EQ(error_of(target_line("-> Missing")).c_str(),
             "26: target Missing is not a structure, a scalar type, string or ptr");
    CHECK_EQ(error_of(target_line("-> ptr -> Missing")).c_str(),
             "26: target Missing is not a structure, a scalar type, string or ptr");
    CHECK_EQ(error_of(targets_schema("    ptr x 0x1C -> Missing\n"
                                     "    u24 y 0x20\n"))
                 .c_str(),
             "27: u24 is not a type or a structure declared before");

    // A by count's member: a line above it in this structure that converts an integer.
    CHECK_EQ(error_of(target_line("-> Leaf [by list]")).c_str(), "26: member x's count by list is an array");
    CHECK_EQ(error_of(target_line("-> Leaf [by p]")).c_str(), "26: member x's count by p is a ptr");
    CHECK_EQ(error_of(target_line("-> Leaf [by in]")).c_str(), "26: member x's count by in is a structure");
    CHECK_EQ(error_of(target_line("-> Leaf [by weight]")).c_str(), "26: member x's count by weight is not an integer");
    CHECK_EQ(error_of(target_line("-> Leaf [by ins.a]")).c_str(),
             "26: member x's count by ins.a is in an array of structures");
    CHECK_EQ(error_of(target_line("-> Leaf [by gone]")).c_str(),
             "26: member x's count by gone is not a member that a line above it converts");
    CHECK_EQ(error_of(target_line("-> Leaf [by in.c]")).c_str(),
             "26: member x's count by in.c is not a member that a line above it converts");
    CHECK_EQ(error_of(targets_schema("    ptr x 0x1C -> Leaf [by later]\n"
                                     "    u16 later 0x20\n"))
                 .c_str(),
             "26: member x's count by later is not a member that a line above it converts");
    // Inside a union, the lines above in its case, by their path from the structure.
    CHECK_EQ(error_of(targets_schema("    union v 0x20 8 by count\n"
                                     "    case 1\n"
                                     "        u16 n 0\n"
                                     "        ptr q 4 -> u16 [by v.n]\n"
                                     "    case 2\n"
                                     "        ptr r 4 -> u16 [by v.n]\n"
                                     "    else\n"
                                     "    end\n"))
                 .c_str(),
             "31: member v.r's count by v.n is not a member that a line above it converts");

    // An until on a structure names an integer, bits or ptr member of it, outside a union and an array.
    CHECK_EQ(error_of(target_line("-> Leaf [until == 0]")).c_str(),
             "26: until on structure Leaf names its member: until PATH == VALUE");
    CHECK_EQ(error_of(target_line("-> Leaf [until weight == 0]")).c_str(), "26: until weight is not an integer");
    CHECK_EQ(error_of(target_line("-> Leaf [until code == 0]")).c_str(), "26: until code is an array");
    CHECK_EQ(error_of(target_line("-> Leaf [until in == 0]")).c_str(), "26: until in is a structure");
    CHECK_EQ(error_of(target_line("-> Leaf [until ins.a == 0]")).c_str(),
             "26: until ins.a is in an array of structures");
    CHECK_EQ(error_of(target_line("-> Leaf [until u == 0]")).c_str(),
             "26: until u is in union u: an until member lies outside a union");
    CHECK_EQ(error_of(target_line("-> Leaf [until u.word == 0]")).c_str(),
             "26: until u.word is in union u: an until member lies outside a union");
    CHECK_EQ(error_of(target_line("-> Leaf [until gone == 0]")).c_str(),
             "26: until gone is not a member of structure Leaf");
    CHECK_EQ(error_of(target_line("-> ptr -> Leaf [until gone == 0]")).c_str(),
             "26: until gone is not a member of structure Leaf");
    // Its value, in its member's range.
    CHECK_EQ(error_of(target_line("-> Leaf [until id == -1]")).c_str(),
             "26: until value -1 of Leaf.id is negative, and its member is unsigned");
    CHECK_EQ(error_of(target_line("-> Leaf [until id == 0x100000000]")).c_str(),
             "26: until value 0x100000000 of Leaf.id is past its member's range");
    CHECK_EQ(error_of(target_line("-> Leaf [until tag == 32768]")).c_str(),
             "26: until value 32768 of Leaf.tag is past its member's range");
    CHECK_EQ(error_of(target_line("-> Leaf [until tag == -32769]")).c_str(),
             "26: until value -32769 of Leaf.tag is past its member's range");
    CHECK_EQ(error_of(target_line("-> Leaf [until last == 2]")).c_str(),
             "26: until value 2 of Leaf.last is past its member's range");
    CHECK_EQ(error_of(target_line("-> Leaf [until id == seven]")).c_str(),
             "26: until value seven of Leaf.id is not a number");
    CHECK_EQ(error_of(target_line("-> Leaf [until next == 1]")).c_str(),
             "26: until value 1 of Leaf.next is not 0: a ptr ends a count as NULL");
    CHECK_EQ(error_of(target_line("-> Leaf [until in.b == 0x10000]")).c_str(),
             "26: until value 0x10000 of Leaf.in.b is past its member's range");
    // An until on a scalar or a ptr target compares the element itself.
    CHECK_EQ(error_of(target_line("-> u16 [until id == 0]")).c_str(),
             "26: until id names a member, which a u16 target has not: it takes until == VALUE");
    CHECK_EQ(error_of(target_line("-> ptr [until id == 0] -> Leaf")).c_str(),
             "26: until id names a member, which a ptr target has not: it takes until == VALUE");
    CHECK_EQ(error_of(target_line("-> f32 [until == 0]")).c_str(), "26: until compares an integer, and f32 is not one");
    CHECK_EQ(error_of(target_line("-> u16 [until == -1]")).c_str(),
             "26: until value -1 of u16 is negative, and its member is unsigned");
    CHECK_EQ(error_of(target_line("-> s8 [until == 128]")).c_str(),
             "26: until value 128 of s8 is past its member's range");
    CHECK_EQ(error_of(target_line("-> ptr [until == 1] -> Leaf")).c_str(),
             "26: until value 1 of ptr is not 0: a ptr ends a count as NULL");

    // Malformed targets and counts.
    for (const char* targets : {"->",
                                "-> Leaf ->",
                                "-> Leaf extra",
                                "-> 1Leaf",
                                "-> Leaf[2]",
                                "-> Leaf [0]",
                                "-> Leaf [x]",
                                "-> Leaf []",
                                "-> Leaf [2",
                                "-> Leaf [2]x",
                                "-> Leaf [2] [3]",
                                "-> Leaf [2 3]",
                                "-> Leaf [by]",
                                "-> Leaf [by a..b]",
                                "-> Leaf [by 1a]",
                                "-> Leaf [by count more]",
                                "-> Leaf [call]",
                                "-> Leaf [call 1x]",
                                "-> Leaf [extent 2]",
                                "-> Leaf [until id = 3]",
                                "-> Leaf [until id == 3 4]",
                                "-> Leaf [until ==]",
                                "-> Leaf [until id ==]",
                                "-> Leaf [until a..b == 0]",
                                "-> Leaf [while id == 0]",
                                "Leaf",
                                "bytes -> Leaf"}) {
        const std::string error = error_of(target_line(targets));
        if (std::string(targets) == "bytes -> Leaf")
            CHECK_EQ(error.c_str(), "26: policy bytes does not apply to ptr");
        else
            CHECK_EQ(error.c_str(), "26: malformed line");
    }
}

TEST_CASE("each error in a structure's order names its line") {
    for (const char* line : {"struct A size 4 type \"a\" order le", "struct A size 4 type \"a\" order be",
                             "struct A size 4 type \"a\" same order le", "struct A size 4 type \"a\" order le same"}) {
        CHECK_EQ(error_of(std::string(line) + "\n"
                                              "    u32 x 0\n"
                                              "end\n")
                     .c_str(),
                 "ok");
    }
    for (const char* line :
         {"struct A size 4 type \"a\" order", "struct A size 4 type \"a\" order little",
          "struct A size 4 type \"a\" order le order be", "struct A size 4 type \"a\" order le order le",
          "struct A size 4 type \"a\" same same", "struct A size 4 type \"a\" le", "struct A size 4 order le",
          "struct string size 4 type \"a\""}) {
        CHECK_EQ(error_of("\n" + std::string(line) +
                          "\n"
                          "    u32 x 0\n"
                          "end\n")
                     .c_str(),
                 "2: malformed line");
    }
}

TEST_CASE("a structure's align raises its console alignment, and a bad one names its line") {
    for (const char* line :
         {"struct A size 0x10 type \"a\" align 16", "struct A size 0x10 type \"a\" align 1",
          "struct A size 0x10 type \"a\" same align 0x10 order le", "struct A size 0x10 type \"a\" align 2 same"}) {
        CHECK_EQ(error_of(std::string(line) + "\n"
                                              "    u32 x 0\n"
                                              "end\n")
                     .c_str(),
                 "ok");
    }
    for (const char* line : {"struct A size 0x10 type \"a\" align", "struct A size 0x10 type \"a\" align 0",
                             "struct A size 0x10 type \"a\" align 3", "struct A size 0x10 type \"a\" align x",
                             "struct A size 0x10 type \"a\" align 4 align 4"}) {
        CHECK_EQ(error_of("\n" + std::string(line) +
                          "\n"
                          "    u32 x 0\n"
                          "end\n")
                     .c_str(),
                 "2: malformed line");
    }
    // An alignment wider than the size places the structure, or the first of an array of it.
    CHECK_EQ(error_of("struct A size 0x0C type \"a\" align 32\n"
                      "    u32 x 0\n"
                      "end\n")
                 .c_str(),
             "ok");

    // A structure field takes its structure's alignment; its holder's type description shows it.
    const char* text = "struct Block size 0x20 type \"x_block\" align 32\n"
                       "    u8 bytes[0x20] 0 bytes\n"
                       "end\n"
                       "struct Outer size 0x40 type \"x_outer\"\n"
                       "    Block block 0x20\n"
                       "    ptr next 0 -> Outer\n"
                       "end\n";
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    REQUIRE(sonar::schema::parse(text, schema, error));
    CHECK(sonar::schema::describe(schema).find("struct Block line 1 size 32 type \"x_block\" align 32\n") == 0);
    const sonar::schema::Output output = sonar::schema::generate(schema, "x", "x.h", {"x_types.h"});
    CHECK(output.source.find("{\"Block\", UINT64_C(32), 32u, sizeof(x_block)") != std::string::npos);
    CHECK(output.source.find("{\"Outer\", UINT64_C(64), 32u, sizeof(x_outer)") != std::string::npos);
}

TEST_CASE("targets, counts and order are described, and only a schema with a target gets walks") {
    const char* text = "struct Link size 8 type \"x_link\" order le\n"
                       "    s16 id 0\n"
                       "    ptr next 4 -> Link [until id == -1]\n"
                       "end\n"
                       "struct A size 0x18 type \"x_a\"\n"
                       "    u16 n 0\n"
                       "    ptr links 4 -> Link [by n]\n"
                       "    ptr deep 8 -> ptr [2] -> ptr [until == 0] -> string\n"
                       "    ptr many 0xC -> u8 [call sizes]\n"
                       "    ptr rest 0x10 offset -> u32 [extent]\n"
                       "    ptr one 0x14 -> A [1]\n"
                       "end\n"
                       "struct B size 4 type \"x_b\" same order le\n"
                       "    u32 v 0\n"
                       "end\n";
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    REQUIRE(sonar::schema::parse(text, schema, error));
    CHECK_EQ(sonar::schema::describe(schema).c_str(),
             "struct Link line 1 size 8 type \"x_link\" order le\n"
             "    2 field id at 0 size 2 s16\n"
             "    3 field next at 4 size 4 ptr policy offset target \"Link [until id == -1]\"\n"
             "struct A line 5 size 24 type \"x_a\"\n"
             "    6 field n at 0 size 2 u16\n"
             "    7 field links at 4 size 4 ptr policy offset target \"Link [by n]\"\n"
             "    8 field deep at 8 size 4 ptr policy offset target \"ptr [2] -> ptr [until == 0] -> string\"\n"
             "    9 field many at 12 size 4 ptr policy offset target \"u8 [call sizes]\"\n"
             "    10 field rest at 16 size 4 ptr policy offset target \"u32 [extent]\"\n"
             "    11 field one at 20 size 4 ptr policy offset target \"A\"\n"
             "struct B line 13 size 4 type \"x_b\" same order le\n"
             "    14 field v at 0 size 4 u32\n");

    const sonar::schema::Output output = sonar::schema::generate(schema, "x", "x.h", {"x_types.h"});
    CHECK(output.header.find("#include <sonar/endian.h>\n#include <sonar/import_walk.h>\n") != std::string::npos);
    for (const char* line : {"extern const sl_schema_type x_Link_type;", "extern const sl_schema_type x_A_type;",
                             "extern const sl_schema_type x_B_type;",
                             "int x_Link_visit(const x_link* host, sl_schema_visit_fn fn, void* user);",
                             "int x_A_visit(const x_a* host, sl_schema_visit_fn fn, void* user);"})
        CHECK(output.header.find(line) != std::string::npos);
    // B holds no ptr, so it has no visitor.
    CHECK(output.header.find("x_B_visit") == std::string::npos);
    CHECK(output.source.find("const sl_schema_type x_A_type = {\"A\", UINT64_C(24), 4u, sizeof(x_a), "
                             "X_SCHEMA_ALIGNOF(x_a), x_A_from_host, x_A_visit_host};") != std::string::npos);
    CHECK(output.source.find("const sl_schema_type x_B_type = {\"B\", UINT64_C(4), 4u, sizeof(x_b), "
                             "X_SCHEMA_ALIGNOF(x_b), x_B_from_host, NULL};") != std::string::npos);
    CHECK(output.source.find("int x_A_visit(const x_a* host, sl_schema_visit_fn fn, void* user) {") !=
          std::string::npos);

    // Without a target, a ptr is converted as before, and nothing of the walk is written.
    REQUIRE(sonar::schema::parse("struct A size 8 type \"x_a\"\n"
                                 "    ptr p 0\n"
                                 "    ptr q 4 null\n"
                                 "end\n",
                                 schema, error));
    const sonar::schema::Output plain = sonar::schema::generate(schema, "x", "x.h", {"x_types.h"});
    for (const char* text_of_walk : {"import_walk", "sl_schema", "_visit", "x_A_type", "ALIGNOF"}) {
        CHECK(plain.header.find(text_of_walk) == std::string::npos);
        CHECK(plain.source.find(text_of_walk) == std::string::npos);
    }
}

TEST_CASE("every schema without a target is written as before targets existed") {
    // The SHA-1 of each output of sl-schema before targets, counts and order existed (sonarlib 94b0495), for each
    // schema in the tests, with the arguments the build gives it, or a fault schema's that dwarf_check.py tests.
    // A change to the generator that is meant to change the output updates these.
    struct Golden {
        const char* schema; // under tests/
        const char* prefix;
        const char* header; // the source includes it by this name
        const char* include;
        const char* source_sha1;
        const char* header_sha1;
        const char* describe_sha1;
    };
    const Golden goldens[] = {
        {"package/package.schema", "pkg", "package.h", "package_schema.h", "b2b1d77e90b4498384012e3367adddc5939da43f",
         "14546aa1f90a2d334645e61e48f89eb82bf044b5", "4aeddd951383a515a1978fbf8aa4a4b9e4cf5f98"},
        {"unit/tools/schema_test.schema", "test", "schema_test.h", "schema_test.h",
         "6a294038289a1b3d39afaa1d0fed991b0591e126", "80852edd7489e995047acd7ee3ed663461f666be",
         "93afeaa24572aa973ff11db34cb901e3c756b69f"},
        {"unit/tools/schema_check.schema", "check", "schema_check.h", "schema_check.h",
         "01126851f3c49ba5e34df0412ac24c44536de25d", "14c9b86de786116a60594f952b24963be2a80ca4",
         "7106f85a93501b7bf3abbd47bfafe682a0d9c78d"},
        {"unit/tools/schema_nested.schema", "nested", "schema_nested.h", "schema_nested.hpp",
         "bab3b68c092e444a2ebb93b817c9d951bde0ba43", "29ed634539f822a478af4d483a00f8f59f781651",
         "bbc7c44b25df9c38a3b6b56e5e07ab7764d05a33"},
        {"unit/tools/schema_faults/bit_width.schema", "fault", "fault_bit_width.h", "fault.h",
         "aaa7c4cae95e821a9e36be50009ad4df2226421c", "64b0b927f64b5c24754a2c0b098519be1d869dd2",
         "16e3b7be69e74db694bc12184ffeb51b8d47973f"},
        {"unit/tools/schema_faults/count.schema", "fault", "fault_count.h", "fault.h",
         "cdea952f52c9a3e36f77c16c52e467f402b7560d", "57500a1456d3e932f0692d4c0523021e27acee81",
         "c32cd826d0f4be6495ad1c75e0cb41e6847c74ad"},
        {"unit/tools/schema_faults/left_out.schema", "fault", "fault_left_out.h", "fault.h",
         "7d8750f6ff58e3a45b8488971440eff1f2a6185e", "ee84539def536994e82ded80fae5331c36245adb",
         "89dcd24f158cd6a47cabf15c72e24b6b72180fc0"},
        {"unit/tools/schema_faults/none_same.schema", "fault", "fault_none_same.h", "fault.h",
         "b2cefe5648e39af6886eb4cf0d29a53a79529b30", "42aa6b6bf20dd385ff16e82c23b603096f9b3086",
         "725a2126e22c9ccf0b4b1b46c42b458ec9a591c0"},
        {"unit/tools/schema_faults/order.schema", "fault", "fault_order.h", "fault.h",
         "141b775d0afa08f98c33748a129bdb7f65ff7ff9", "698b105b1cceb9669894a8125e90b6501d9c09a5",
         "54227b63172bdf5fff5fb5f6eafe5d356f24c6e1"},
        {"unit/tools/schema_faults/signed.schema", "fault", "fault_signed.h", "fault.h",
         "e7006bac64ee9d733fc9b09465f0791ca739f753", "9a5e2fc56c794aeba4d9b8411de9928ef1248ad2",
         "803d981b9a9d6d4a97d81c7d540f76267f461a67"},
        {"unit/tools/schema_faults/struct_type.schema", "fault", "fault_struct_type.h", "fault.h",
         "9970490061aea60d1601b8d249a91d63fc43e8fe", "782b899c4bf8c16955298fd1be1d66c97b37e8b2",
         "423c8fd8f8d9810a3a103b17dbb319483edbf0ee"},
        {"unit/tools/schema_faults/unnamed_left_out.schema", "fault", "fault_unnamed_left_out.h", "fault.h",
         "8e016af13f31c66b78b71fc9edd641306cccb252", "143b2c18413fac18446f3e5272e0f8ca20679f9e",
         "c01eefc9d807bb65a2caeaab629648f84e91845d"},
        {"unit/tools/schema_faults/width.schema", "fault", "fault_width.h", "fault.h",
         "2036e975546152cc3ca7b3dd3fa870c2b6e6e2d8", "c7fc7e4c0dbf8e531e4c08443ae1687ffd363ea7",
         "57911eb1f248bba1ba3b42e0c34f03049ca86936"},
    };
    const auto sha1 = [](const std::string& bytes) {
        unsigned char digest[SL_SHA1_SIZE];
        char text[2 * SL_SHA1_SIZE + 1];
        sl_sha1(bytes.data(), bytes.size(), digest);
        sl_sha1_hex(digest, text);
        return std::string(text);
    };
    for (const Golden& g : goldens) {
        sonar::schema::Schema schema;
        sonar::schema::Error error;
        REQUIRE(sonar::schema::parse(read_host_file(std::string(SL_TEST_TESTS_DIR) + "/" + g.schema), schema, error));
        const sonar::schema::Output output = sonar::schema::generate(schema, g.prefix, g.header, {g.include});
        // Each named for its schema, which a failure prints.
        const std::string name = std::string(g.schema) + " ";
        CHECK_EQ((name + sha1(output.source)).c_str(), (name + g.source_sha1).c_str());
        CHECK_EQ((name + sha1(output.header)).c_str(), (name + g.header_sha1).c_str());
        CHECK_EQ((name + sha1(sonar::schema::describe(schema))).c_str(), (name + g.describe_sha1).c_str());
    }
}

TEST_CASE("sl-schema writes the same bytes on every run and nothing on an error") {
    TempDir tmp("determinism");
    // Runs sl-schema into <dir>/out.c and <dir>/out.h.
    const auto run = [&](const std::string& schema, const char* dir) {
        std::filesystem::create_directories(tmp.path() / dir);
        const std::string out = (tmp.path() / dir / "out").string();
        const std::string command = "\"" + std::string(SL_TEST_SCHEMA_TOOL) + "\" \"" + schema + "\" -o \"" + out +
                                    ".c\" -H \"" + out + ".h\" --prefix test --include schema_test.h";
        return sonar::test::run_shell_command(command);
    };
    REQUIRE_EQ(run(SL_TEST_SCHEMA_FILE, "first"), 0);
    REQUIRE_EQ(run(SL_TEST_SCHEMA_FILE, "second"), 0);
    const std::string source = read_host_file(tmp / "first/out.c");
    const std::string header = read_host_file(tmp / "first/out.h");
    CHECK(source.find("test_Node_to_console") != std::string::npos);
    CHECK(header.find("TEST_NODE_CONSOLE_SIZE") != std::string::npos);
    CHECK(source == read_host_file(tmp / "second/out.c"));
    CHECK(header == read_host_file(tmp / "second/out.h"));

    sonar::test::write_host_file(tmp / "bad.schema", "struct A size 4 type \"a\"\n    u32 x 2\nend\n");
    CHECK(run(tmp / "bad.schema", "bad") != 0);
    CHECK(!sonar::test::host_exists(tmp / "bad/out.c"));
    CHECK(!sonar::test::host_exists(tmp / "bad/out.h"));
}
