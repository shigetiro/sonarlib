// sl-schema (roadmap.md, M6 step 6b): the converters it writes from schema_test.schema into schema_test.h's
// structures, its parser's errors, and its output's determinism.
#include "schema.hpp"

#include "schema_test.schema.h"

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
    if (sizeof(uintptr_t) > 4) {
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

TEST_CASE("sl-schema writes the same bytes on every run and nothing on an error") {
    TempDir tmp("determinism");
    // Runs sl-schema into <dir>/out.c and <dir>/out.h.
    const auto run = [&](const std::string& schema, const char* dir) {
        std::filesystem::create_directories(tmp.path() / dir);
        const std::string out = (tmp.path() / dir / "out").string();
        const std::string command = "\"" + std::string(SL_TEST_SCHEMA_TOOL) + "\" \"" + schema + "\" -o \"" + out +
                                    ".c\" -H \"" + out + ".h\" --prefix test --include schema_test.h";
        return std::system(command.c_str());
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
