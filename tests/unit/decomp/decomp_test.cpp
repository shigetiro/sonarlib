// SPDX-License-Identifier: GPL-3.0-or-later
// sonar_decomp_read_units and sonar_decomp_add_units (cmake/SonarDecomp.cmake) on fixture/objdiff.json: the units
// in this test were added with their own char signedness and macros, and what was read is passed in as macros.
#include "decomp_read.h"
#include "sl_test.hpp"

#include <string_view>

extern "C" {
int sl_decomp_signed_char_is_signed(void);
int sl_decomp_signed_char_version(void);
int sl_decomp_signed_char_must_match(void);
int sl_decomp_unsigned_char_is_signed(void);
int sl_decomp_unsigned_char_version(void);
int sl_decomp_unsigned_char_greeting(void);
int sl_decomp_unit_is_cxx(void);
int sl_decomp_unit_is_signed(void);
}

TEST_CASE("each unit's char signedness is the last the original build gave it") {
    CHECK(sl_decomp_signed_char_is_signed());
    CHECK(!sl_decomp_unsigned_char_is_signed());
    CHECK(sl_decomp_unit_is_signed());
}

TEST_CASE("each unit's macros apply in order, without the dropped ones") {
    CHECK_EQ(sl_decomp_signed_char_version(), 1);
    CHECK_EQ(sl_decomp_signed_char_must_match(), 0);
    CHECK_EQ(sl_decomp_unsigned_char_version(), 3);
    CHECK(sl_decomp_unsigned_char_greeting());
}

TEST_CASE("a .cp unit builds as C++") { CHECK(sl_decomp_unit_is_cxx()); }

TEST_CASE("what is read: languages, sources, contraction and completion") {
    CHECK_EQ(std::string_view(SL_TEST_UNITS), "main/signed_char;main/unsigned_char;module/unit;main/stub;"
                                              "main/not_decompiled");
    CHECK_EQ(std::string_view(SL_TEST_STUB_LANGUAGE), "ASM");
    CHECK_EQ(std::string_view(SL_TEST_MISSING_SOURCE), "");
    CHECK_EQ(std::string_view(SL_TEST_UNIT_FP_CONTRACT), "ON");
    CHECK_EQ(std::string_view(SL_TEST_SIGNED_FP_CONTRACT), "");
    CHECK_EQ(std::string_view(SL_TEST_SIGNED_COMPLETE), "TRUE");
    CHECK_EQ(std::string_view(SL_TEST_UNSIGNED_COMPLETE), "FALSE");
    CHECK_EQ(std::string_view(SL_TEST_UNSIGNED_DEFINES), "VERSION=2;-VERSION;VERSION=3;GREETING=hi there");
}
