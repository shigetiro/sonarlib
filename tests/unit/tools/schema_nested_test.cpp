// SPDX-License-Identifier: GPL-3.0-or-later
// sonar_add_schema's LANGUAGE CXX: converters into a class's nested structure, compiled as C++, convert field by field
// and back.
#include "schema_nested.schema.h"

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>

namespace {

// The console's bytes, worked out by hand: no padding, so they come back whole.
const uint8_t inner_bytes[NESTED_INNER_CONSOLE_SIZE] = {
    0x12, 0x34, 0xFF, 0xFE, // id, delta
    0x80, 0x00, 0x00, 0x2A, // flag
    0x00, 0x00, 0x00, 0x00, // data, which the game sets
    0x00, 0x00, 0x01, 0x00, // offset
};

} // namespace

TEST_CASE("a nested structure with a member function converts field by field and back") {
    Outer::Inner inner;
    std::memset(&inner, 0xCD, sizeof inner);
    nested_Inner_from_console(&inner, inner_bytes);
    CHECK_EQ(inner.id, uint16_t{0x1234});
    CHECK_EQ(inner.delta, int16_t{-2});
    CHECK_EQ(inner.flag, uint32_t{0x8000002A});
    CHECK(inner.data == nullptr);
    CHECK_EQ(inner.offset, uintptr_t{0x100});
    CHECK_EQ(inner.attributes(), uint32_t{0x80});

    uint8_t out[NESTED_INNER_CONSOLE_SIZE];
    std::memset(out, 0xCD, sizeof out);
    REQUIRE_EQ(nested_Inner_to_console(out, &inner), 1);
    CHECK(std::memcmp(out, inner_bytes, sizeof out) == 0);
}
