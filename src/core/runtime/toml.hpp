// SPDX-License-Identifier: GPL-3.0-or-later
// The TOML subset that settings files use: comments, [table] headers, and key = value lines whose values are booleans,
// integers (decimal, 0x, 0o, 0b), floats (with inf and nan) and single-line strings, basic or literal. Every other TOML
// feature (arrays, inline tables, arrays of tables, multi-line strings, dates) is reported as unsupported with its
// line, never misread. Key segments are bare keys ([A-Za-z0-9_-]+); a quoted segment is accepted when its contents are
// a bare key, so every key has one dotted spelling.
//
// The parser flattens the document into entries keyed by their full dotted name, in file order. It does not reject
// a key defined twice or used both as a value and a table; the settings store reports those, because it knows which
// keys exist. Allocates while parsing and writing, never otherwise. Not thread-safe; independent documents may be
// handled on different threads.
#pragma once

#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>

#include <cstdint>
#include <string_view>

namespace sonar::toml {

enum class Type : uint8_t { boolean, integer, real, string };

struct Value {
    Type type = Type::boolean;
    bool boolean = false;
    int64_t integer = 0;
    double real = 0.0;
    std::string_view string; // decoded; borrowed from wherever the value came from
};

struct Entry {
    String key; // full dotted name: "sonar.video.vsync"
    Type type = Type::boolean;
    bool boolean = false;
    int64_t integer = 0;
    double real = 0.0;
    String string;
    uint32_t line = 0; // 1-based

    Value value() const { return {type, boolean, integer, real, string.view()}; }
};

struct Error {
    uint32_t line = 0;   // 1-based; 0 only when out of memory
    uint32_t column = 0; // 1-based byte column
    const char* message = "";
};

// Appends the document's entries to `out`. On failure `out` keeps the entries of the lines before the error and
// `error` says where parsing stopped.
[[nodiscard]] bool parse(std::string_view text, Vector<Entry>& out, Error& error);

// Parses one value as it would appear after "key =", for command-line overrides: "true", "60", "1.5", "'text'".
[[nodiscard]] bool parse_value(std::string_view text, Entry& out, Error& error);

// True when `segment` is a non-empty bare key.
bool is_bare_key(std::string_view segment);

// Builds a document. Write failures are sticky: after one, every call does nothing and ok() is false.
class Writer {
  public:
    explicit Writer(String& out) : out_(out) {}

    // Starts a [table]. Values written before the first table belong to the root table.
    void table(std::string_view name);
    // key = value, with `key` relative to the current table.
    void value(std::string_view key, const Value& value);
    // The value alone, as it follows "key = ", with no line break: what parse_value reads back.
    void scalar(const Value& value);
    // A "# text" line.
    void comment(std::string_view text);

    bool ok() const { return ok_; }

  private:
    void append(std::string_view text);
    void append_string(std::string_view text);
    void append_real(double value);

    String& out_;
    bool ok_ = true;
};

// The shortest decimal spelling that reads back as exactly `value`, as TOML writes it: always with a '.', an
// exponent, or as inf/nan. `out` needs 32 bytes. Returns the length.
size_t format_real(double value, char* out);

// The conversions for standard libraries without floating-point <charconv>, through the C library with the
// locale's decimal point swapped for '.'. Exposed so tests check them on every host.
namespace detail {
bool parse_real_portable(std::string_view text, double& out);
size_t format_real_portable(double value, char* out);
} // namespace detail

} // namespace sonar::toml
