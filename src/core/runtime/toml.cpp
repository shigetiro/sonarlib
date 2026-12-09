// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/toml.hpp"

#include <sonar/base/config.h>

#include <cerrno>
#include <cinttypes>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <version>

#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L && !defined(SL_PLATFORM_CONSOLE)
#include <charconv>
#define SL_HAVE_FLOAT_CHARCONV 1
#endif

namespace sonar::toml {
namespace {

bool is_bare_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

int digit_value(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return 99;
}

// Up to 4 bytes of UTF-8 for a Unicode scalar value. Returns 0 for a surrogate or a value above U+10FFFF.
size_t encode_utf8(uint32_t cp, char* out) {
    if (cp < 0x80) {
        out[0] = static_cast<char>(cp);
        return 1;
    }
    if (cp < 0x800) {
        out[0] = static_cast<char>(0xc0 | (cp >> 6));
        out[1] = static_cast<char>(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp >= 0xd800 && cp <= 0xdfff)
        return 0;
    if (cp < 0x10000) {
        out[0] = static_cast<char>(0xe0 | (cp >> 12));
        out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
        out[2] = static_cast<char>(0x80 | (cp & 0x3f));
        return 3;
    }
    if (cp > 0x10ffff)
        return 0;
    out[0] = static_cast<char>(0xf0 | (cp >> 18));
    out[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3f));
    out[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
    out[3] = static_cast<char>(0x80 | (cp & 0x3f));
    return 4;
}

enum class NumberResult : uint8_t { ok, invalid, out_of_range, date };

// Digits of `base` with single underscores between them, appended to `clean` without the underscores. Returns
// how many characters of `text` it consumed, 0 when it does not start with a digit.
size_t scan_digits(std::string_view text, int base, String& clean, bool& ok) {
    size_t i = 0;
    bool last_digit = false;
    for (; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '_') {
            if (!last_digit || i + 1 >= text.size() || digit_value(text[i + 1]) >= base) {
                ok = false;
                return i;
            }
            last_digit = false;
            continue;
        }
        if (digit_value(c) >= base)
            break;
        if (!clean.push_back(c)) {
            ok = false;
            return i;
        }
        last_digit = true;
    }
    return i;
}

} // namespace

namespace detail {

bool parse_real_portable(std::string_view text, double& out) {
    // strtod reads the locale's decimal point, so swap TOML's '.' for it.
    char buffer[400];
    if (text.empty() || text.size() >= sizeof buffer)
        return false;
    const char point = *std::localeconv()->decimal_point;
    for (size_t i = 0; i < text.size(); ++i)
        buffer[i] = text[i] == '.' ? point : text[i];
    buffer[text.size()] = '\0';
    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(buffer, &end);
    if (end != buffer + text.size())
        return false;
    if (errno == ERANGE && std::isinf(value))
        return false;
    out = value;
    return true;
}

size_t format_real_portable(double value, char* out) {
    const char point = *std::localeconv()->decimal_point;
    int length = 0;
    for (int precision = 1; precision <= 17; ++precision) {
        length = std::snprintf(out, 32, "%.*g", precision, value);
        for (int i = 0; i < length; ++i)
            if (out[i] == point)
                out[i] = '.';
        double back = 0.0;
        if (parse_real_portable(std::string_view(out, static_cast<size_t>(length)), back) && back == value)
            break;
    }
    return static_cast<size_t>(length);
}

} // namespace detail

namespace {

bool parse_real(std::string_view text, double& out) {
#if defined(SL_HAVE_FLOAT_CHARCONV)
    const auto result = std::from_chars(text.data(), text.data() + text.size(), out);
    return result.ec == std::errc() && result.ptr == text.data() + text.size();
#else
    return detail::parse_real_portable(text, out);
#endif
}

NumberResult parse_number(std::string_view token, Entry& out) {
    for (size_t i = 1; i < token.size(); ++i)
        if (token[i] == ':' || (token[i] == '-' && token[i - 1] != 'e' && token[i - 1] != 'E'))
            return NumberResult::date;

    const bool negative = token[0] == '-';
    const bool has_sign = negative || token[0] == '+';
    const std::string_view rest = has_sign ? token.substr(1) : token;
    if (rest == "inf" || rest == "nan") {
        out.type = Type::real;
        out.real = rest == "inf" ? HUGE_VAL : std::nan("");
        if (negative)
            out.real = -out.real;
        return NumberResult::ok;
    }

    String clean;
    bool ok = true;
    if (rest.size() > 2 && rest[0] == '0' && (rest[1] == 'x' || rest[1] == 'o' || rest[1] == 'b')) {
        if (has_sign)
            return NumberResult::invalid;
        const int base = rest[1] == 'x' ? 16 : rest[1] == 'o' ? 8 : 2;
        const std::string_view digits = rest.substr(2);
        if (scan_digits(digits, base, clean, ok) != digits.size() || !ok || clean.empty())
            return NumberResult::invalid;
        uint64_t value = 0;
        for (char c : clean.view()) {
            const auto d = static_cast<uint64_t>(digit_value(c));
            if (value > (uint64_t{INT64_MAX} - d) / static_cast<uint64_t>(base))
                return NumberResult::out_of_range;
            value = value * static_cast<uint64_t>(base) + d;
        }
        out.type = Type::integer;
        out.integer = static_cast<int64_t>(value);
        return NumberResult::ok;
    }

    // dec-int, then an optional fraction and exponent.
    if (has_sign && !clean.push_back(token[0]))
        return NumberResult::invalid;
    const size_t sign_size = clean.size();
    size_t i = scan_digits(rest, 10, clean, ok);
    if (!ok || i == 0)
        return NumberResult::invalid;
    if (rest[0] == '0' && clean.size() - sign_size > 1)
        return NumberResult::invalid; // leading zeros
    bool is_real = false;
    if (i < rest.size() && rest[i] == '.') {
        if (!clean.push_back('.'))
            return NumberResult::invalid;
        const size_t n = scan_digits(rest.substr(i + 1), 10, clean, ok);
        if (!ok || n == 0)
            return NumberResult::invalid;
        i += 1 + n;
        is_real = true;
    }
    if (i < rest.size() && (rest[i] == 'e' || rest[i] == 'E')) {
        if (!clean.push_back('e'))
            return NumberResult::invalid;
        ++i;
        if (i < rest.size() && (rest[i] == '+' || rest[i] == '-')) {
            if (!clean.push_back(rest[i]))
                return NumberResult::invalid;
            ++i;
        }
        // The exponent may have leading zeros.
        const size_t n = scan_digits(rest.substr(i), 10, clean, ok);
        if (!ok || n == 0)
            return NumberResult::invalid;
        i += n;
        is_real = true;
    }
    if (i != rest.size())
        return NumberResult::invalid;

    if (is_real) {
        // from_chars rejects a leading '+'.
        std::string_view text = clean.view();
        if (text[0] == '+')
            text.remove_prefix(1);
        if (!parse_real(text, out.real))
            return NumberResult::out_of_range;
        out.type = Type::real;
        return NumberResult::ok;
    }
    // The magnitude of INT64_MIN is one more than INT64_MAX.
    const uint64_t limit = negative ? uint64_t{INT64_MAX} + 1 : uint64_t{INT64_MAX};
    uint64_t value = 0;
    for (char c : clean.view().substr(sign_size)) {
        const auto d = static_cast<uint64_t>(c - '0');
        if (value > (limit - d) / 10)
            return NumberResult::out_of_range;
        value = value * 10 + d;
    }
    out.type = Type::integer;
    out.integer = negative ? static_cast<int64_t>(0 - value) : static_cast<int64_t>(value);
    return NumberResult::ok;
}

class Parser {
  public:
    Parser(std::string_view text, Error& error) : text_(text), error_(error) {}

    bool document(Vector<Entry>& out) {
        while (!at_end()) {
            skip_space();
            if (at_line_end() || peek() == '#') {
                if (!end_of_line())
                    return false;
                continue;
            }
            if (peek() == '[') {
                if (!table_header())
                    return false;
                continue;
            }
            Entry* entry = out.emplace_back();
            if (!entry)
                return out_of_memory();
            if (!key_value(*entry)) {
                out.pop_back();
                return false;
            }
        }
        return true;
    }

    bool single_value(Entry& out) {
        skip_space();
        if (!value(out))
            return false;
        skip_space();
        return at_end() || fail("unexpected text after the value");
    }

  private:
    char peek(size_t ahead = 0) const { return pos_ + ahead < text_.size() ? text_[pos_ + ahead] : '\0'; }
    bool at_end() const { return pos_ >= text_.size(); }
    bool at_line_end() const { return at_end() || peek() == '\n' || (peek() == '\r' && peek(1) == '\n'); }
    void skip_space() {
        while (peek() == ' ' || peek() == '\t')
            ++pos_;
    }

    bool fail(const char* message) {
        error_.line = line_;
        error_.column = static_cast<uint32_t>(pos_ - line_start_ + 1);
        error_.message = message;
        return false;
    }
    bool out_of_memory() {
        error_ = {0, 0, "out of memory"};
        return false;
    }

    // Trailing space and an optional comment, then a newline or the end of the text.
    bool end_of_line() {
        skip_space();
        if (peek() == '#') {
            while (!at_end() && peek() != '\n')
                ++pos_;
        } else if (!at_line_end()) {
            return fail("expected the end of the line");
        }
        if (peek() == '\r')
            ++pos_;
        if (peek() == '\n') {
            ++pos_;
            ++line_;
            line_start_ = pos_;
        }
        return true;
    }

    bool table_header() {
        if (peek(1) == '[')
            return fail("arrays of tables are not supported");
        ++pos_;
        skip_space();
        table_.clear();
        if (!key(table_))
            return false;
        skip_space();
        if (peek() != ']')
            return fail("expected ']'");
        ++pos_;
        return end_of_line();
    }

    bool key_value(Entry& entry) {
        entry.line = line_;
        if (!entry.key.assign(table_) || (!table_.empty() && !entry.key.push_back('.')))
            return out_of_memory();
        if (!key(entry.key))
            return false;
        skip_space();
        if (peek() != '=')
            return fail("expected '='");
        ++pos_;
        skip_space();
        return value(entry) && end_of_line();
    }

    // A dotted key, appended to `out`.
    bool key(String& out) {
        for (;;) {
            if (!segment(out))
                return false;
            skip_space();
            if (peek() != '.')
                return true;
            ++pos_;
            skip_space();
            if (!out.push_back('.'))
                return out_of_memory();
        }
    }

    bool segment(String& out) {
        const size_t start = pos_;
        if (peek() == '"' || peek() == '\'') {
            if (!(peek() == '"' ? basic_string(scratch_) : literal_string(scratch_)))
                return false;
            if (!is_bare_key(scratch_.view())) {
                pos_ = start;
                return fail("a quoted key must hold a bare key");
            }
            return out.append(scratch_.view()) || out_of_memory();
        }
        while (is_bare_char(peek()))
            ++pos_;
        if (pos_ == start)
            return fail("expected a key");
        return out.append(text_.substr(start, pos_ - start)) || out_of_memory();
    }

    bool value(Entry& out) {
        switch (peek()) {
        case '"':
            if (peek(1) == '"' && peek(2) == '"')
                return fail("multi-line strings are not supported");
            out.type = Type::string;
            return basic_string(out.string);
        case '\'':
            if (peek(1) == '\'' && peek(2) == '\'')
                return fail("multi-line strings are not supported");
            out.type = Type::string;
            return literal_string(out.string);
        case '[': return fail("arrays are not supported");
        case '{': return fail("inline tables are not supported");
        default: return scalar(out);
        }
    }

    bool scalar(Entry& out) {
        const size_t start = pos_;
        while (!at_end() && peek() != ' ' && peek() != '\t' && peek() != '#' && peek() != '\r' && peek() != '\n')
            ++pos_;
        const std::string_view token = text_.substr(start, pos_ - start);
        if (token.empty())
            return fail("expected a value");
        if (token == "true" || token == "false") {
            out.type = Type::boolean;
            out.boolean = token == "true";
            return true;
        }
        const NumberResult result = parse_number(token, out);
        if (result == NumberResult::ok)
            return true;
        pos_ = start;
        switch (result) {
        case NumberResult::out_of_range: return fail("number out of range");
        case NumberResult::date: return fail("dates and times are not supported");
        default: return fail("invalid value");
        }
    }

    bool basic_string(String& out) {
        out.clear();
        ++pos_;
        for (;;) {
            if (at_end() || peek() == '\n' || peek() == '\r')
                return fail("unterminated string");
            const char c = text_[pos_];
            if (c == '"') {
                ++pos_;
                return true;
            }
            if (c == '\\') {
                if (!escape(out))
                    return false;
                continue;
            }
            if ((static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7f)
                return fail("control character in a string");
            if (!out.push_back(c))
                return out_of_memory();
            ++pos_;
        }
    }

    bool escape(String& out) {
        const char c = peek(1);
        char simple = 0;
        switch (c) {
        case 'b': simple = '\b'; break;
        case 't': simple = '\t'; break;
        case 'n': simple = '\n'; break;
        case 'f': simple = '\f'; break;
        case 'r': simple = '\r'; break;
        case '"': simple = '"'; break;
        case '\\': simple = '\\'; break;
        case 'u':
        case 'U': {
            const size_t count = c == 'u' ? 4 : 8;
            uint32_t cp = 0;
            for (size_t i = 0; i < count; ++i) {
                const int d = digit_value(peek(2 + i));
                if (d >= 16)
                    return fail("invalid unicode escape");
                cp = cp * 16 + static_cast<uint32_t>(d);
            }
            char bytes[4];
            const size_t n = cp <= 0x10ffff ? encode_utf8(cp, bytes) : 0;
            if (n == 0)
                return fail("escape is not a unicode scalar value");
            pos_ += 2 + count;
            return out.append(std::string_view(bytes, n)) || out_of_memory();
        }
        default: return fail("invalid escape");
        }
        pos_ += 2;
        return out.push_back(simple) || out_of_memory();
    }

    bool literal_string(String& out) {
        out.clear();
        ++pos_;
        for (;;) {
            if (at_end() || peek() == '\n' || peek() == '\r')
                return fail("unterminated string");
            const char c = text_[pos_];
            if (c == '\'') {
                ++pos_;
                return true;
            }
            if ((static_cast<unsigned char>(c) < 0x20 && c != '\t') || c == 0x7f)
                return fail("control character in a string");
            if (!out.push_back(c))
                return out_of_memory();
            ++pos_;
        }
    }

    std::string_view text_;
    Error& error_;
    size_t pos_ = 0;
    size_t line_start_ = 0;
    uint32_t line_ = 1;
    String table_;   // the current [table], dotted
    String scratch_; // a quoted key segment
};

} // namespace

bool parse(std::string_view text, Vector<Entry>& out, Error& error) { return Parser(text, error).document(out); }

bool parse_value(std::string_view text, Entry& out, Error& error) { return Parser(text, error).single_value(out); }

bool is_bare_key(std::string_view segment) {
    if (segment.empty())
        return false;
    for (char c : segment)
        if (!is_bare_char(c))
            return false;
    return true;
}

size_t format_real(double value, char* out) {
    size_t length;
    if (std::isnan(value)) {
        std::memcpy(out, "nan", 4);
        return 3;
    }
    if (std::isinf(value)) {
        const char* text = value < 0 ? "-inf" : "inf";
        length = std::strlen(text);
        std::memcpy(out, text, length + 1);
        return length;
    }
#if defined(SL_HAVE_FLOAT_CHARCONV)
    length = static_cast<size_t>(std::to_chars(out, out + 31, value).ptr - out);
#else
    length = detail::format_real_portable(value, out);
#endif
    // TOML reads "1" as an integer.
    if (!std::memchr(out, '.', length) && !std::memchr(out, 'e', length)) {
        out[length++] = '.';
        out[length++] = '0';
    }
    out[length] = '\0';
    return length;
}

void Writer::append(std::string_view text) {
    if (ok_ && !out_.append(text))
        ok_ = false;
}

void Writer::append_string(std::string_view text) {
    append("\"");
    for (size_t i = 0; i < text.size(); ++i) {
        const auto c = static_cast<unsigned char>(text[i]);
        switch (c) {
        case '"': append("\\\""); break;
        case '\\': append("\\\\"); break;
        case '\b': append("\\b"); break;
        case '\t': append("\\t"); break;
        case '\n': append("\\n"); break;
        case '\f': append("\\f"); break;
        case '\r': append("\\r"); break;
        default:
            if (c < 0x20 || c == 0x7f) {
                char escaped[8];
                std::snprintf(escaped, sizeof escaped, "\\u%04X", c);
                append(escaped);
            } else {
                append(text.substr(i, 1));
            }
        }
    }
    append("\"");
}

void Writer::table(std::string_view name) {
    SL_ASSERT(!name.empty());
    if (!out_.empty())
        append("\n");
    append("[");
    append(name);
    append("]\n");
}

void Writer::value(std::string_view key, const Value& value) {
    append(key);
    append(" = ");
    scalar(value);
    append("\n");
}

void Writer::scalar(const Value& value) {
    switch (value.type) {
    case Type::boolean: append(value.boolean ? "true" : "false"); break;
    case Type::integer: {
        char text[24];
        const int n = std::snprintf(text, sizeof text, "%" PRId64, value.integer);
        append(std::string_view(text, static_cast<size_t>(n)));
        break;
    }
    case Type::real: {
        char text[32];
        append(std::string_view(text, format_real(value.real, text)));
        break;
    }
    case Type::string: append_string(value.string); break;
    }
}

void Writer::comment(std::string_view text) {
    SL_ASSERT(text.find('\n') == std::string_view::npos);
    append("# ");
    append(text);
    append("\n");
}

} // namespace sonar::toml
