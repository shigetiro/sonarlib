// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/toml.hpp"

#include "sl_test.hpp"

#include <cmath>
#include <cstring>
#include <string_view>

using namespace sonar;

namespace {

// Parses a single "k = <text>" line and returns its entry, or fails the case.
toml::Entry one(std::string_view text) {
    toml::Entry entry;
    toml::Error error;
    const bool ok = toml::parse_value(text, entry, error);
    if (!ok)
        std::printf("    parse_value(%.*s): %s\n", static_cast<int>(text.size()), text.data(), error.message);
    REQUIRE(ok);
    return entry;
}

// The message parse() fails with, and the line in *line.
const char* failure(std::string_view text, uint32_t* line = nullptr) {
    Vector<toml::Entry> entries;
    toml::Error error;
    if (toml::parse(text, entries, error))
        return "";
    if (line)
        *line = error.line;
    return error.message;
}

bool rejects(std::string_view value) {
    toml::Entry entry;
    toml::Error error;
    return !toml::parse_value(value, entry, error);
}

} // namespace

TEST_CASE("a document flattens to dotted keys in file order") {
    const char* text = "# settings\n"
                       "top.level = 1\n"
                       "\n"
                       "[sonar.video]  # trailing comment\n"
                       "vsync = true\r\n"
                       "scale = 1.5\n"
                       "  window . width = 1280\n"
                       "[ \"port\" . 'game' ]\n"
                       "name = \"Link\"\n"
                       "path = 'C:\\saves'";
    Vector<toml::Entry> entries;
    toml::Error error;
    REQUIRE(toml::parse(text, entries, error));
    REQUIRE_EQ(entries.size(), size_t{6});
    CHECK(entries[0].key == "top.level");
    CHECK(entries[0].type == toml::Type::integer);
    CHECK_EQ(entries[0].integer, int64_t{1});
    CHECK_EQ(entries[0].line, 2u);
    CHECK(entries[1].key == "sonar.video.vsync");
    CHECK(entries[1].boolean);
    CHECK(entries[2].key == "sonar.video.scale");
    CHECK_EQ(entries[2].real, 1.5);
    CHECK(entries[3].key == "sonar.video.window.width");
    CHECK_EQ(entries[3].integer, int64_t{1280});
    CHECK(entries[4].key == "port.game.name");
    CHECK(entries[4].string == "Link");
    CHECK(entries[5].string == "C:\\saves");
    CHECK_EQ(entries[5].line, 10u);
}

TEST_CASE("integers in every base, with underscores and limits") {
    CHECK_EQ(one("0").integer, int64_t{0});
    CHECK_EQ(one("+17").integer, int64_t{17});
    CHECK_EQ(one("-17").integer, int64_t{-17});
    CHECK_EQ(one("1_000_000").integer, int64_t{1000000});
    CHECK_EQ(one("0xDEAD_beef").integer, int64_t{0xdeadbeef});
    CHECK_EQ(one("0o755").integer, int64_t{0755});
    CHECK_EQ(one("0b1101").integer, int64_t{13});
    CHECK_EQ(one("9223372036854775807").integer, INT64_MAX);
    CHECK_EQ(one("-9223372036854775808").integer, INT64_MIN);
    CHECK_EQ(one("0x7fffffffffffffff").integer, INT64_MAX);
    CHECK(rejects("9223372036854775808"));
    CHECK(rejects("0x8000000000000000"));
    CHECK(rejects("012"));
    CHECK(rejects("1__0"));
    CHECK(rejects("_1"));
    CHECK(rejects("1_"));
    CHECK(rejects("-0x1"));
    CHECK(rejects("0x"));
    CHECK(rejects("0b102"));
    CHECK(rejects("12abc"));
}

TEST_CASE("floats, exponents and the special values") {
    CHECK_EQ(one("3.25").real, 3.25);
    CHECK_EQ(one("-0.5").real, -0.5);
    CHECK_EQ(one("1e3").real, 1000.0);
    CHECK_EQ(one("6.626e-34").real, 6.626e-34);
    CHECK_EQ(one("1E+2").real, 100.0);
    CHECK_EQ(one("1e06").real, 1e6);
    CHECK_EQ(one("9_224_617.445_991").real, 9224617.445991);
    CHECK(one("1.0").type == toml::Type::real);
    CHECK(std::isinf(one("inf").real) && one("inf").real > 0);
    CHECK(std::isinf(one("-inf").real) && one("-inf").real < 0);
    CHECK(std::isnan(one("nan").real));
    CHECK(std::isnan(one("+nan").real));
    CHECK(rejects(".5"));
    CHECK(rejects("5."));
    CHECK(rejects("1.e5"));
    CHECK(rejects("1e"));
    CHECK(rejects("01.5"));
    CHECK(rejects("1e400"));
    CHECK(rejects("Inf"));
}

TEST_CASE("strings decode escapes and reject what TOML forbids") {
    CHECK(one("\"a\\tb\\n\\\"q\\\" \\\\\"").string == "a\tb\n\"q\" \\");
    CHECK(one("\"\\u00e9\\U0001F600\"").string == "\xc3\xa9\xf0\x9f\x98\x80");
    CHECK(one("'no \\escapes'").string == "no \\escapes");
    CHECK(one("\"\"").string.empty());
    CHECK(one("\"caf\xc3\xa9\"").string == "caf\xc3\xa9");
    CHECK(rejects("\"open"));
    CHECK(rejects("\"\\q\""));
    CHECK(rejects("\"\\ud800\""));
    CHECK(rejects("\"\\U00110000\""));
    CHECK(rejects("\"tab\x01\""));
    CHECK(rejects("\"x\" trailing"));
}

TEST_CASE("unsupported features fail with their line, never misread") {
    uint32_t line = 0;
    CHECK(std::strcmp(failure("a.b = 1\nc.d = [1, 2]\n", &line), "arrays are not supported") == 0);
    CHECK_EQ(line, 2u);
    CHECK(std::strcmp(failure("a = {x = 1}"), "inline tables are not supported") == 0);
    CHECK(std::strcmp(failure("[[a]]"), "arrays of tables are not supported") == 0);
    CHECK(std::strcmp(failure("a = \"\"\"x\"\"\""), "multi-line strings are not supported") == 0);
    CHECK(std::strcmp(failure("a = '''x'''"), "multi-line strings are not supported") == 0);
    CHECK(std::strcmp(failure("a = 1979-05-27"), "dates and times are not supported") == 0);
    CHECK(std::strcmp(failure("a = 07:32:00"), "dates and times are not supported") == 0);
    CHECK(std::strcmp(failure("a = 1 b = 2"), "expected the end of the line") == 0);
    CHECK(std::strcmp(failure("a 1"), "expected '='") == 0);
    CHECK(std::strcmp(failure("= 1"), "expected a key") == 0);
    CHECK(std::strcmp(failure("[a"), "expected ']'") == 0);
    CHECK(std::strcmp(failure("\"a b\" = 1"), "a quoted key must hold a bare key") == 0);
    CHECK(std::strcmp(failure("a ="), "expected a value") == 0);
}

TEST_CASE("a failed parse keeps the entries before the error") {
    Vector<toml::Entry> entries;
    toml::Error error;
    CHECK(!toml::parse("a = 1\nb = 2\nc = oops\n", entries, error));
    CHECK_EQ(entries.size(), size_t{2});
    CHECK_EQ(error.line, 3u);
    CHECK_EQ(error.column, 5u);
}

TEST_CASE("format_real is the shortest spelling that reads back exactly") {
    char text[32];
    const auto spell = [&](double value) { return std::string_view(text, toml::format_real(value, text)); };
    CHECK(spell(0.1) == "0.1");
    CHECK(spell(1.0) == "1.0");
    CHECK(spell(-0.0) == "-0.0");
    CHECK(spell(HUGE_VAL) == "inf");
    CHECK(spell(-HUGE_VAL) == "-inf");
    CHECK(spell(std::nan("")) == "nan");
    const double values[] = {0.1, 1.0 / 3.0, 59.94005994005994, 1e300, 5e-324, 2.2250738585072014e-308, -123.456};
    for (double value : values) {
        Vector<toml::Entry> entries;
        toml::Error error;
        char line[64];
        toml::format_real(value, text);
        std::snprintf(line, sizeof line, "a = %s", text);
        REQUIRE(toml::parse(line, entries, error));
        CHECK_EQ(entries[0].real, value);
    }
}

TEST_CASE("the portable float conversions agree with the fast ones") {
    const double values[] = {0.1, 1.0 / 3.0, 59.94005994005994, 1e300, 5e-324, -123.456, 1.0, 100.0};
    for (double value : values) {
        char text[32];
        const size_t length = toml::detail::format_real_portable(value, text);
        double back = 0.0;
        REQUIRE(toml::detail::parse_real_portable(std::string_view(text, length), back));
        CHECK_EQ(back, value);
    }
    double value = 0.0;
    CHECK(!toml::detail::parse_real_portable("1e999", value));
    CHECK(!toml::detail::parse_real_portable("1.5x", value));
}

TEST_CASE("the writer escapes strings and round-trips through the parser") {
    String out;
    toml::Writer writer(out);
    writer.comment("header");
    writer.table("sonar.video");
    toml::Value value;
    value.type = toml::Type::boolean;
    value.boolean = true;
    writer.value("vsync", value);
    value.type = toml::Type::integer;
    value.integer = INT64_MIN;
    writer.value("min", value);
    value.type = toml::Type::real;
    value.real = 2.0;
    writer.value("scale", value);
    writer.table("port");
    value.type = toml::Type::string;
    value.string = "quote\" back\\ ctl\x01 del\x7f tab\t \xc3\xa9";
    writer.value("name", value);
    REQUIRE(writer.ok());
    CHECK(out == "# header\n\n[sonar.video]\nvsync = true\nmin = -9223372036854775808\nscale = 2.0\n\n[port]\n"
                 "name = \"quote\\\" back\\\\ ctl\\u0001 del\\u007F tab\\t \xc3\xa9\"\n");

    Vector<toml::Entry> entries;
    toml::Error error;
    REQUIRE(toml::parse(out, entries, error));
    REQUIRE_EQ(entries.size(), size_t{4});
    CHECK(entries[1].key == "sonar.video.min");
    CHECK_EQ(entries[1].integer, INT64_MIN);
    CHECK(entries[3].string == value.string);
}

TEST_CASE("is_bare_key") {
    CHECK(toml::is_bare_key("abc-DEF_123"));
    CHECK(!toml::is_bare_key(""));
    CHECK(!toml::is_bare_key("a.b"));
    CHECK(!toml::is_bare_key("a b"));
    CHECK(!toml::is_bare_key("\xc3\xa9"));
}
