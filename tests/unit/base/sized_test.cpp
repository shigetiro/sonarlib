// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/sized.h>

#include "sl_test.hpp"

#include <cstring>

namespace {

// One sized struct as first published, and the same struct after it grew by a field. No C++ default for
// struct_size, so a C caller's mistakes can be made.
struct Old {
    uint32_t struct_size;
    int32_t a;
};
struct Grown {
    uint32_t struct_size;
    int32_t a;
    int32_t b;
};

} // namespace

TEST_CASE("a sized struct of the library's size is read in place") {
    const Grown in{SL_SIZE(Grown), .a = 3, .b = 4};
    Grown scratch;
    CHECK_EQ(SL_SIZED_READ(Grown, &in, &scratch), &in);
}

TEST_CASE("a struct from before the struct grew reads its missing fields as zero") {
    const Old in{SL_SIZE(Old), .a = 7};
    Grown scratch;
    std::memset(&scratch, 0xab, sizeof scratch);
    const auto* read = static_cast<const Grown*>(sl_sized_read(&in, &scratch, sizeof(Old), sizeof(Grown), "Grown"));
    REQUIRE(read == &scratch);
    CHECK_EQ(read->struct_size, uint32_t{sizeof(Grown)});
    CHECK_EQ(read->a, 7);
    CHECK_EQ(read->b, 0);
}

TEST_CASE("a struct_size of zero, below the first size or above the library's is refused") {
    Grown in{};
    Grown scratch;
    CHECK(SL_SIZED_READ(Grown, &in, &scratch) == nullptr);
    in.struct_size = sizeof(Grown) + 4;
    CHECK(SL_SIZED_READ(Grown, &in, &scratch) == nullptr);
    Old old{SL_SIZE(Old), .a = 1};
    old.struct_size = 2;
    CHECK(sl_sized_read(&old, &scratch, sizeof(Old), sizeof(Grown), "Grown") == nullptr);
}

TEST_CASE("a sized write fills what the caller's struct_size covers and keeps it") {
    const Grown value{SL_SIZE(Grown), .a = 5, .b = 6};
    Grown full{SL_SIZE(Grown), .a = 0, .b = 0};
    CHECK(SL_SIZED_WRITE(Grown, &full, value));
    CHECK_EQ(full.a, 5);
    CHECK_EQ(full.b, 6);

    struct {
        Old old;
        int32_t after;
    } caller{{SL_SIZE(Old), .a = 0}, 99};
    CHECK(sl_sized_write(&caller.old, &value, sizeof(Old), sizeof(Grown), "Grown"));
    CHECK_EQ(caller.old.struct_size, uint32_t{sizeof(Old)});
    CHECK_EQ(caller.old.a, 5);
    CHECK_EQ(caller.after, 99);

    Grown unsized{};
    CHECK(!SL_SIZED_WRITE(Grown, &unsized, value));
    CHECK_EQ(unsized.a, 0);
}

TEST_CASE("a sized check passes the sizes a read or write takes") {
    Grown grown{SL_SIZE(Grown), .a = 0, .b = 0};
    CHECK(SL_SIZED_CHECK(Grown, &grown));
    Old old{SL_SIZE(Old), .a = 0};
    CHECK(sl_sized_check(&old, sizeof(Old), sizeof(Grown), "Grown"));
    grown.struct_size = 0;
    CHECK(!SL_SIZED_CHECK(Grown, &grown));
}
