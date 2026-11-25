// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/string.hpp>

#include "sl_test.hpp"

#include <cstring>
#include <string_view>
#include <utility>

using sonar::String;

TEST_CASE("String starts empty with a valid c_str") {
    String text;
    CHECK(text.empty());
    CHECK_EQ(text.size(), size_t{0});
    REQUIRE(text.c_str() != nullptr);
    CHECK_EQ(text.c_str()[0], '\0');
    CHECK(text == "");
}

TEST_CASE("String assigns, appends and stays NUL-terminated") {
    String text;
    REQUIRE(text.assign("hello"));
    CHECK(text == "hello");
    CHECK_EQ(std::strlen(text.c_str()), size_t{5});
    REQUIRE(text.append(", world"));
    REQUIRE(text.push_back('!'));
    CHECK(text == "hello, world!");
    REQUIRE(text.assign(""));
    CHECK(text.empty());
    CHECK_EQ(text.c_str()[0], '\0');
    REQUIRE(text.append(""));
    CHECK(text.empty());

    // Many small appends grow geometrically and keep every byte.
    String many;
    for (int i = 0; i < 1000; ++i)
        REQUIRE(many.push_back(static_cast<char>('a' + i % 26)));
    CHECK_EQ(many.size(), size_t{1000});
    CHECK_EQ(many.c_str()[999], static_cast<char>('a' + 999 % 26));
    CHECK_EQ(many.c_str()[1000], '\0');
}

TEST_CASE("String assign accepts a view of itself") {
    String text;
    REQUIRE(text.assign("abcdef"));
    REQUIRE(text.assign(text.view().substr(2, 3)));
    CHECK(text == "cde");
    REQUIRE(text.assign(text.view()));
    CHECK(text == "cde");
}

TEST_CASE("String moves, swaps, clears and resets") {
    String a;
    REQUIRE(a.assign("first"));
    String b(std::move(a));
    CHECK(b == "first");
    CHECK(a.empty()); // NOLINT(bugprone-use-after-move): a moved-from String is empty
    CHECK_EQ(a.c_str()[0], '\0');
    REQUIRE(a.assign("second"));
    a.swap(b);
    CHECK(a == "first");
    CHECK(b == "second");
    b = std::move(a);
    CHECK(b == "first");
    REQUIRE(b.reserve(100));
    CHECK(b == "first");
    b.clear();
    CHECK(b.empty());
    b.reset();
    CHECK(b.empty());
    CHECK_EQ(b.c_str()[0], '\0');
    const std::string_view view = String{};
    CHECK(view.empty());
}
