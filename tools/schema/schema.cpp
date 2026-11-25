// SPDX-License-Identifier: GPL-3.0-or-later
#include "schema.hpp"

#include <algorithm>
#include <cstdio>

namespace sonar::schema {
namespace {

struct Builtin {
    const char* name;
    Type type;
    uint64_t size;
};

constexpr Builtin builtins[] = {
    {"u8", Type::u8, 1},   {"s8", Type::s8, 1},   {"u16", Type::u16, 2}, {"s16", Type::s16, 2},
    {"u32", Type::u32, 4}, {"s32", Type::s32, 4}, {"u64", Type::u64, 8}, {"s64", Type::s64, 8},
    {"f32", Type::f32, 4}, {"f64", Type::f64, 8}, {"ptr", Type::ptr, 4},
};

const Builtin* find_builtin(std::string_view name) {
    for (const Builtin& builtin : builtins) {
        if (name == builtin.name)
            return &builtin;
    }
    return nullptr;
}

bool is_integer(Type type) { return type <= Type::s64; }
bool signed_type(Type type) { return type == Type::s8 || type == Type::s16 || type == Type::s32 || type == Type::s64; }

// The words that begin a line, which no structure may be named.
bool reserved(std::string_view name) {
    return find_builtin(name) || name == "bits" || name == "end" || name == "struct" || name == "union" ||
           name == "case" || name == "else";
}

// Identifiers joined by '.'.
bool valid_path(std::string_view text) {
    for (;;) {
        const size_t dot = text.find('.');
        if (!valid_identifier(text.substr(0, dot)))
            return false;
        if (dot == std::string_view::npos)
            return true;
        text.remove_prefix(dot + 1);
    }
}

bool parse_number(std::string_view text, uint64_t& out) {
    unsigned base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text.remove_prefix(2);
    }
    if (text.empty())
        return false;
    uint64_t value = 0;
    for (const char c : text) {
        unsigned digit = 0;
        if (c >= '0' && c <= '9')
            digit = static_cast<unsigned>(c - '0');
        else if (base == 16 && c >= 'a' && c <= 'f')
            digit = static_cast<unsigned>(c - 'a' + 10);
        else if (base == 16 && c >= 'A' && c <= 'F')
            digit = static_cast<unsigned>(c - 'A' + 10);
        else
            return false;
        if (value > (UINT64_MAX - digit) / base)
            return false;
        value = value * base + digit;
    }
    out = value;
    return true;
}

// a * b, or false when it overflows.
bool multiply(uint64_t a, uint64_t b, uint64_t& out) {
    if (a != 0 && b > UINT64_MAX / a)
        return false;
    out = a * b;
    return true;
}

// Splits a line into tokens separated by blanks, a "quoted" token kept with its quotes, up to a '#' outside quotes.
bool tokenize(std::string_view line, std::vector<std::string_view>& tokens) {
    tokens.clear();
    size_t i = 0;
    while (i < line.size()) {
        const char c = line[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '#')
            break;
        const size_t start = i;
        if (c == '"') {
            const size_t close = line.find('"', i + 1);
            if (close == std::string_view::npos)
                return false;
            i = close + 1;
            if (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r' && line[i] != '#')
                return false;
        } else {
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r' && line[i] != '#' &&
                   line[i] != '"')
                ++i;
            if (i < line.size() && line[i] == '"')
                return false;
        }
        tokens.push_back(line.substr(start, i - start));
    }
    return true;
}

// "<member>[<n>]...": the member, a path, and its counts, each at least 1.
bool parse_member(std::string_view text, std::string& member, std::vector<uint64_t>& counts) {
    const size_t bracket = text.find('[');
    member = std::string(text.substr(0, bracket));
    if (!valid_path(member))
        return false;
    counts.clear();
    for (size_t at = bracket; at != std::string_view::npos;) {
        if (text[at] != '[')
            return false;
        const size_t close = text.find(']', at);
        uint64_t count = 0;
        if (close == std::string_view::npos || !parse_number(text.substr(at + 1, close - at - 1), count) || count == 0)
            return false;
        counts.push_back(count);
        at = close + 1 == text.size() ? std::string_view::npos : close + 1;
    }
    return true;
}

class Parser {
  public:
    Parser(Schema& out, Error& error) : out_(out), error_(error) {}

    bool line(int number, std::string_view text) {
        line_ = number;
        if (!tokenize(text, tokens_))
            return malformed();
        if (tokens_.empty())
            return true;
        if (!open_)
            return structure();
        if (tokens_[0] == "end")
            return end();
        if (tokens_[0] == "union")
            return union_();
        if (tokens_[0] == "case")
            return case_();
        if (tokens_[0] == "else")
            return else_();
        if (union_open_ && !in_case_)
            return fail("a line in union " + current_.fields.back().member + " before its first case");
        if (tokens_[0] == "bits")
            return bits();
        return field();
    }

    bool finish() {
        if (union_open_) {
            line_ = current_.fields.back().line;
            return fail("union " + current_.fields.back().member + " has no end");
        }
        if (!open_)
            return true;
        line_ = current_.line;
        return fail("structure " + current_.name + " has no end");
    }

  private:
    bool fail(std::string message) {
        error_.line = line_;
        error_.message = std::move(message);
        return false;
    }
    bool malformed() { return fail("malformed line"); }

    // struct <Name> size <n> type "<ctype>" [same]
    bool structure() {
        if ((tokens_.size() != 6 && (tokens_.size() != 7 || tokens_[6] != "same")) || tokens_[0] != "struct" ||
            tokens_[2] != "size" || tokens_[4] != "type")
            return malformed();
        const std::string_view name = tokens_[1];
        const std::string_view type = tokens_[5];
        uint64_t size = 0;
        if (!valid_identifier(name) || reserved(name) || !parse_number(tokens_[3], size) || type.size() < 3 ||
            type.front() != '"' || type.back() != '"')
            return malformed();
        if (find_struct(name))
            return fail("structure " + std::string(name) + " is named twice");
        current_ = Struct{line_, std::string(name),  size, std::string(type.substr(1, type.size() - 2)),
                          {},    tokens_.size() == 7};
        members_.clear();
        ranges_.clear();
        open_ = true;
        return true;
    }

    // end: of the open union, or else of the structure.
    bool end() {
        if (tokens_.size() != 1)
            return malformed();
        if (union_open_) {
            union_open_ = false;
            in_case_ = false;
            return true;
        }
        out_.structs.push_back(std::move(current_));
        current_ = Struct{};
        open_ = false;
        return true;
    }

    const Struct* find_struct(std::string_view name, size_t* index = nullptr) const {
        for (size_t i = 0; i < out_.structs.size(); ++i) {
            if (out_.structs[i].name == name) {
                if (index)
                    *index = i;
                return &out_.structs[i];
            }
        }
        return nullptr;
    }

    // A builtin type or a structure declared before.
    bool find_type(std::string_view name, Type& type, size_t& structure, uint64_t& size) {
        if (const Builtin* builtin = find_builtin(name)) {
            type = builtin->type;
            size = builtin->size;
            structure = 0;
            return true;
        }
        if (const Struct* s = find_struct(name, &structure)) {
            type = Type::structure;
            size = s->size;
            return true;
        }
        return fail(std::string(name) + " is not a type or a structure declared before");
    }

    // A line's member as the structure's type reaches it: under the union's member inside a union.
    std::string path(std::string member) const {
        return union_open_ ? current_.fields.back().member + "." + member : member;
    }

    bool name_member(const std::string& member) {
        for (const std::string& named : members_) {
            if (named == member)
                return fail("member " + member + " is named twice");
        }
        members_.push_back(member);
        return true;
    }

    // Whether [offset, offset + bytes) overlaps one of `ranges`, and the offset of the first it overlaps.
    static bool overlaps(const std::vector<std::pair<uint64_t, uint64_t>>& ranges, uint64_t offset, uint64_t bytes,
                         uint64_t& other) {
        for (const auto& [start, count] : ranges) {
            if (bytes != 0 && count != 0 && offset < start + count && start < offset + bytes) {
                other = start;
                return true;
            }
        }
        return false;
    }

    // Checks the field's bytes against the structure's size and the fields before it, then adds it. Inside a union,
    // against the union's size and the lines before it in its case; the field then keeps its offset from the
    // structure's start.
    bool place(Field field, uint64_t bytes, const std::string& label) {
        uint64_t other = 0;
        if (union_open_) {
            Field& u = current_.fields.back();
            if (field.offset > u.size || bytes > u.size - field.offset)
                return fail(label + " ends past union " + u.member + "'s size of " + std::to_string(u.size));
            if (overlaps(case_ranges_, field.offset, bytes, other))
                return fail(label + " overlaps a line before it in its case at offset " + std::to_string(other));
            case_ranges_.emplace_back(field.offset, bytes);
            field.offset += u.offset;
            (u.has_else ? u.otherwise : u.cases.back().fields).push_back(std::move(field));
            return true;
        }
        if (field.offset > current_.size || bytes > current_.size - field.offset)
            return fail(label + " ends past the structure's size of " + std::to_string(current_.size));
        if (overlaps(ranges_, field.offset, bytes, other))
            return fail(label + " overlaps a field before it at offset " + std::to_string(other));
        ranges_.emplace_back(field.offset, bytes);
        current_.fields.push_back(std::move(field));
        return true;
    }

    // <type> <member>[<n>]... <offset> [<policy>]
    bool field() {
        if (tokens_.size() != 3 && tokens_.size() != 4)
            return malformed();
        Field f;
        f.line = line_;
        uint64_t element = 0;
        if (!parse_member(tokens_[1], f.member, f.counts) || !parse_number(tokens_[2], f.offset))
            return malformed();
        if (tokens_.size() == 4 && tokens_[3] != "bytes" && tokens_[3] != "offset" && tokens_[3] != "null")
            return malformed();
        if (!find_type(tokens_[0], f.type, f.structure, element))
            return false;
        if (tokens_.size() == 4) {
            const std::string_view policy = tokens_[3];
            if (policy == "bytes" && (f.type == Type::u8 || f.type == Type::s8) && !f.counts.empty())
                f.policy = Policy::bytes;
            else if (policy == "offset" && f.type == Type::ptr)
                f.policy = Policy::offset;
            else if (policy == "null" && f.type == Type::ptr)
                f.policy = Policy::null;
            else
                return fail("policy " + std::string(policy) + " does not apply to " + std::string(tokens_[0]) +
                            (f.counts.empty() ? "" : " arrays"));
        } else if (f.type == Type::ptr) {
            f.policy = Policy::offset;
        }
        f.member = path(std::move(f.member));
        if (!name_member(f.member))
            return false;
        uint64_t bytes = element;
        for (const uint64_t count : f.counts) {
            if (!multiply(bytes, count, bytes))
                return fail("member " + f.member + " ends past the structure's size of " +
                            std::to_string(current_.size));
        }
        const std::string label = "member " + f.member;
        return place(std::move(f), bytes, label);
    }

    // bits <type> <offset> { <member>:<width>[s] ... }
    bool bits() {
        if (tokens_.size() < 6 || tokens_[3] != "{" || tokens_.back() != "}")
            return malformed();
        Field f;
        f.line = line_;
        f.kind = Kind::bits;
        if (!parse_number(tokens_[2], f.offset))
            return malformed();
        for (size_t i = 4; i + 1 < tokens_.size(); ++i) {
            const std::string_view token = tokens_[i];
            const size_t colon = token.find(':');
            if (colon == std::string_view::npos)
                return malformed();
            std::string_view width_text = token.substr(colon + 1);
            Bits b{std::string(token.substr(0, colon)), 0, !width_text.empty() && width_text.back() == 's'};
            if (b.is_signed)
                width_text.remove_suffix(1);
            uint64_t width = 0;
            if (!valid_path(b.member) || !parse_number(width_text, width) || width == 0 || width > 64)
                return malformed();
            b.member = path(std::move(b.member));
            b.width = static_cast<uint32_t>(width);
            f.bits.push_back(std::move(b));
        }
        uint64_t size = 0;
        if (!find_type(tokens_[1], f.type, f.structure, size))
            return false;
        if (!is_integer(f.type))
            return fail("bits read an integer type, not " + std::string(tokens_[1]));
        uint64_t used = 0;
        for (const Bits& b : f.bits)
            used += b.width;
        if (used > size * 8)
            return fail("the bits' widths add up to " + std::to_string(used) + ", past the " +
                        std::to_string(size * 8) + " of " + std::string(tokens_[1]));
        for (const Bits& b : f.bits) {
            if (!name_member(b.member))
                return false;
        }
        return place(std::move(f), size, "bits at " + std::string(tokens_[2]));
    }

    // Finds `by` among the members that `fields` convert outside a union: an integer field or bits member, or a
    // member of a structure field through its structure's schema. Fills `is_signed`, or `why` when it is not one.
    bool find_by(const std::vector<Field>& fields, std::string_view by, bool& is_signed, std::string& why) const {
        for (const Field& f : fields) {
            if (f.kind == Kind::bits) {
                for (const Bits& b : f.bits) {
                    if (b.member == by) {
                        is_signed = b.is_signed;
                        return true;
                    }
                }
                continue;
            }
            if (f.kind != Kind::field)
                continue;
            if (f.member == by) {
                if (!f.counts.empty())
                    why = "is an array";
                else if (f.type == Type::ptr)
                    why = "is a ptr";
                else if (f.type == Type::structure)
                    why = "is a structure";
                else if (!is_integer(f.type))
                    why = "is not an integer";
                else {
                    is_signed = signed_type(f.type);
                    return true;
                }
                return false;
            }
            if (f.type == Type::structure && by.size() > f.member.size() && by.substr(0, f.member.size()) == f.member &&
                by[f.member.size()] == '.') {
                if (!f.counts.empty()) {
                    why = "is in an array of structures";
                    return false;
                }
                return find_by(out_.structs[f.structure].fields, by.substr(f.member.size() + 1), is_signed, why);
            }
        }
        why = "is not a member that a line above the union converts";
        return false;
    }

    // union <member> <offset> <size> by <member>
    bool union_() {
        if (union_open_)
            return fail("a union inside union " + current_.fields.back().member + ": unions do not nest");
        if (tokens_.size() != 6 || tokens_[4] != "by")
            return malformed();
        Field f;
        f.line = line_;
        f.kind = Kind::union_;
        if (!parse_member(tokens_[1], f.member, f.counts) || !parse_number(tokens_[2], f.offset) ||
            !parse_number(tokens_[3], f.size) || !valid_path(tokens_[5]))
            return malformed();
        if (!f.counts.empty())
            return fail("union " + f.member + " has a count: an array of unions is an array of a structure");
        f.by = std::string(tokens_[5]);
        std::string why;
        if (!find_by(current_.fields, f.by, f.by_signed, why))
            return fail("union " + f.member + "'s member " + f.by + " " + why);
        if (!name_member(f.member))
            return false;
        const uint64_t bytes = f.size;
        const std::string label = "union " + f.member;
        if (!place(std::move(f), bytes, label))
            return false;
        union_open_ = true;
        in_case_ = false;
        return true;
    }

    // case <value>[,<value>]...
    bool case_() {
        if (tokens_.size() != 2)
            return malformed();
        if (!union_open_)
            return fail("case outside a union");
        Field& u = current_.fields.back();
        if (u.has_else)
            return fail("case after union " + u.member + "'s else");
        Case c;
        c.line = line_;
        std::string_view list = tokens_[1];
        for (;;) {
            const size_t comma = list.find(',');
            const std::string_view token = list.substr(0, comma);
            std::string_view text = token;
            const bool negative = !text.empty() && text.front() == '-';
            if (negative)
                text.remove_prefix(1);
            uint64_t magnitude = 0;
            if (!parse_number(text, magnitude))
                return malformed();
            if (negative && !u.by_signed)
                return fail("value " + std::string(token) + " is negative, and " + u.by + " is unsigned");
            if (u.by_signed && magnitude > (negative ? uint64_t{1} << 63 : uint64_t{INT64_MAX}))
                return fail("value " + std::string(token) + " is past the range of signed " + u.by);
            const uint64_t value = negative ? 0 - magnitude : magnitude;
            bool twice = std::find(c.values.begin(), c.values.end(), value) != c.values.end();
            for (const Case& other : u.cases)
                twice = twice || std::find(other.values.begin(), other.values.end(), value) != other.values.end();
            if (twice)
                return fail("value " + std::string(token) + " is named twice in union " + u.member);
            c.values.push_back(value);
            if (comma == std::string_view::npos)
                break;
            list.remove_prefix(comma + 1);
        }
        u.cases.push_back(std::move(c));
        case_ranges_.clear();
        in_case_ = true;
        return true;
    }

    // else
    bool else_() {
        if (tokens_.size() != 1)
            return malformed();
        if (!union_open_)
            return fail("else outside a union");
        Field& u = current_.fields.back();
        if (u.has_else)
            return fail("union " + u.member + " has a second else");
        u.has_else = true;
        u.else_line = line_;
        case_ranges_.clear();
        in_case_ = true;
        return true;
    }

    Schema& out_;
    Error& error_;
    int line_ = 0;
    std::vector<std::string_view> tokens_;
    bool open_ = false;
    bool union_open_ = false; // the structure's last field is a union whose end is still to come
    bool in_case_ = false;    // after the open union's first case or else
    Struct current_{};
    std::vector<std::string> members_;
    std::vector<std::pair<uint64_t, uint64_t>> ranges_;      // each field's offset and bytes
    std::vector<std::pair<uint64_t, uint64_t>> case_ranges_; // in the open union's case: offsets from its start
};

// Code writing helpers.

const char* load(Type type) {
    switch (type) {
    case Type::u16:
    case Type::s16: return "sl_load_be16";
    case Type::u32:
    case Type::s32:
    case Type::ptr: return "sl_load_be32";
    case Type::u64:
    case Type::s64: return "sl_load_be64";
    case Type::f32: return "sl_load_be_f32";
    case Type::f64: return "sl_load_be_f64";
    default: return "";
    }
}

uint64_t builtin_size(Type type) {
    for (const Builtin& builtin : builtins) {
        if (builtin.type == type)
            return builtin.size;
    }
    return 0;
}

std::string upper(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

class Writer {
  public:
    Writer(const Schema& schema, const std::string& prefix)
        : schema_(schema), prefix_(prefix), macro_(upper(prefix) + "_SCHEMA_") {}

    std::string header(const std::string& guard, const std::vector<std::string>& includes) {
        out_.clear();
        put("/* Generated by sl-schema. Edit the schema, not this file. */");
        put("#ifndef " + guard);
        put("#define " + guard);
        put("");
        for (const std::string& include : includes)
            put("#include \"" + include + "\"");
        put("#include <sonar/base/endian.h>");
        put("");
        for (const Struct& s : schema_.structs)
            put("#define " + upper(prefix_) + "_" + upper(s.name) + "_CONSOLE_SIZE " + std::to_string(s.size));
        put("");
        put("SL_EXTERN_C_BEGIN");
        put("");
        for (const Struct& s : schema_.structs) {
            put("void " + function(s, "from") + "(" + s.type + "* dst, const void* src);");
            put("int " + function(s, "to") + "(void* dst, const " + s.type + "* src);");
            put("int " + function(s, "update") + "(void* dst, const " + s.type + "* src);");
        }
        put("");
        put("SL_EXTERN_C_END");
        put("");
        put("#endif");
        return out_;
    }

    std::string source(const std::string& header_name) {
        out_.clear();
        put("/* Generated by sl-schema. Edit the schema, not this file. */");
        put("#include \"" + header_name + "\"");
        put("");
        put("#include <string.h>");
        if (std::any_of(schema_.structs.begin(), schema_.structs.end(), [](const Struct& s) { return s.same; }))
            put("#include <stddef.h>");
        put("");
        put("/* Each assignment converts to its member's type explicitly, a bits member's through TO_BITS, which");
        put("   casts nothing in C: __typeof__ cannot name a bit-field. */");
        put("#ifdef __cplusplus");
        put("#include <type_traits>");
        put("#define " + macro_ + "TO(member) static_cast<std::remove_reference_t<decltype(member)>>");
        put("#define " + macro_ + "TO_POINTER(member) reinterpret_cast<std::remove_reference_t<decltype(member)>>");
        put("#define " + macro_ + "TO_BITS(member) " + macro_ + "TO(member)");
        put("#define " + macro_ + "ASSERT(condition, message) static_assert(condition, message)");
        put("#else");
        put("#if defined(__GNUC__) || defined(__clang__)");
        put("#define " + macro_ + "TO(member) (__typeof__(member))");
        put("#else");
        put("#define " + macro_ + "TO(member)");
        put("#endif");
        put("#define " + macro_ + "TO_POINTER(member) " + macro_ + "TO(member)");
        put("#define " + macro_ + "TO_BITS(member)");
        put("#define " + macro_ + "ASSERT(condition, message) _Static_assert(condition, message)");
        put("#endif");
        put("");
        put("/* Every bits value is masked, or sign-extended, into its member's range, so bits members may be C");
        put("   bit-fields: the conversions these warnings report keep the value. */");
        put("#if defined(__GNUC__) || defined(__clang__)");
        put("#pragma GCC diagnostic push");
        put("#pragma GCC diagnostic ignored \"-Wconversion\"");
        put("#pragma GCC diagnostic ignored \"-Wsign-conversion\"");
        put("#elif defined(_MSC_VER)");
        put("#pragma warning(push)");
        put("#pragma warning(disable : 4242 4244)");
        put("#endif");
        for (const Struct& s : schema_.structs) {
            put("");
            from_console(s);
            put("");
            to_console(s);
            put("");
            update_console(s);
        }
        put("");
        put("#if defined(__GNUC__) || defined(__clang__)");
        put("#pragma GCC diagnostic pop");
        put("#elif defined(_MSC_VER)");
        put("#pragma warning(pop)");
        put("#endif");
        return out_;
    }

  private:
    std::string function(const Struct& s, const char* direction) const {
        return prefix_ + "_" + s.name + "_" + direction + "_console";
    }

    void put(const std::string& line) {
        out_ += line;
        out_ += '\n';
    }

    // The loops over a field's elements: opens them and returns the element's member expression (after `base`) and
    // its console offset expression.
    struct Element {
        std::string member;
        std::string offset;
        std::string indent;
    };
    Element open_loops(const Field& f, uint64_t element_size, const std::string& base, const std::string& indent) {
        Element e{base + f.member, std::to_string(f.offset), indent};
        std::vector<uint64_t> strides(f.counts.size());
        uint64_t stride = element_size;
        for (size_t i = f.counts.size(); i-- > 0;) {
            strides[i] = stride;
            stride *= f.counts[i];
        }
        for (size_t i = 0; i < f.counts.size(); ++i) {
            const std::string index = "i" + std::to_string(i);
            put(e.indent + "for (size_t " + index + " = 0; " + index + " < " + std::to_string(f.counts[i]) + "; ++" +
                index + ") {");
            e.indent += "    ";
            e.member += "[" + index + "]";
            e.offset += " + " + index + " * " + std::to_string(strides[i]);
        }
        return e;
    }
    void close_loops(const Field& f, const std::string& indent) {
        for (size_t i = f.counts.size(); i-- > 0;)
            put(indent + std::string(4 * i, ' ') + "}");
    }

    uint64_t element_size(const Field& f) const {
        return f.type == Type::structure ? schema_.structs[f.structure].size : builtin_size(f.type);
    }

    // A field's first element, after `base`: "dst->values[0][0]".
    static std::string first_element(const Field& f, const std::string& base) {
        std::string member = base + f.member;
        for (size_t i = 0; i < f.counts.size(); ++i)
            member += "[0]";
        return member;
    }

    // The static assertions on a structure's members: array counts, bytes sizes, pointer-wide ptr members, and the
    // size of each union copied whole.
    void assertions(const Struct& s, const std::vector<Field>& fields) {
        for (const Field& f : fields) {
            if (f.kind == Kind::bits)
                continue;
            const std::string name = s.name + "." + f.member;
            if (f.kind == Kind::union_) {
                if (!f.has_else)
                    put("    " + macro_ + "ASSERT(sizeof dst->" + f.member + " == " + std::to_string(f.size) + "u, \"" +
                        name + " is " + std::to_string(f.size) + " bytes\");");
                for (const Case& c : f.cases)
                    assertions(s, c.fields);
                assertions(s, f.otherwise);
                continue;
            }
            std::string member = "dst->" + f.member;
            uint64_t total = 1;
            for (const uint64_t count : f.counts) {
                put("    " + macro_ + "ASSERT(sizeof " + member + " / sizeof " + member + "[0] == " +
                    std::to_string(count) + "u, \"" + name + " has " + std::to_string(count) + " elements\");");
                member += "[0]";
                total *= count;
            }
            if (f.policy == Policy::bytes)
                put("    " + macro_ + "ASSERT(sizeof dst->" + f.member + " == " + std::to_string(total) + "u, \"" +
                    name + " is " + std::to_string(total) + " bytes\");");
            if (f.type == Type::ptr)
                put("    " + macro_ + "ASSERT(sizeof " + member + " == sizeof(void*), \"" + name +
                    " is pointer-wide\");");
        }
    }

    // A `same` structure's assertions: its size, each member's offset, each field's element size, and each union's
    // size (asserted already for a union with no else).
    void same_assertions(const Struct& s, const std::vector<Field>& fields) {
        for (const Field& f : fields) {
            if (f.kind == Kind::bits)
                continue;
            const std::string name = s.name + "." + f.member;
            put("    " + macro_ + "ASSERT(offsetof(" + s.type + ", " + f.member + ") == " + std::to_string(f.offset) +
                "u, \"" + name + " is at " + hex(f.offset) + "\");");
            if (f.kind == Kind::union_) {
                if (f.has_else)
                    put("    " + macro_ + "ASSERT(sizeof dst->" + f.member + " == " + std::to_string(f.size) + "u, \"" +
                        name + " is " + std::to_string(f.size) + " bytes\");");
                for (const Case& c : f.cases)
                    same_assertions(s, c.fields);
                same_assertions(s, f.otherwise);
                continue;
            }
            const uint64_t size = element_size(f);
            put("    " + macro_ + "ASSERT(sizeof " + first_element(f, "dst->") + " == " + std::to_string(size) +
                "u, \"" + name + "'s element is " + std::to_string(size) + (size == 1 ? " byte" : " bytes") + "\");");
        }
    }

    // Whether any line moves bytes between the console and the port: a field that is not a null ptr, bits, or a union
    // with a case's line to convert or bytes to copy.
    static bool reads(const std::vector<Field>& fields) {
        for (const Field& f : fields) {
            if (f.kind == Kind::union_) {
                if (!f.has_else || reads(f.otherwise))
                    return true;
                for (const Case& c : f.cases) {
                    if (reads(c.fields))
                        return true;
                }
            } else if (f.policy != Policy::null) {
                return true;
            }
        }
        return false;
    }
    // Whether a union reads its member's value.
    static bool decides(const std::vector<Field>& fields) {
        return std::any_of(fields.begin(), fields.end(),
                           [](const Field& f) { return f.kind == Kind::union_ && !f.cases.empty(); });
    }

    void from_console(const Struct& s) {
        put("void " + function(s, "from") + "(" + s.type + "* dst, const void* src) {");
        assertions(s, s.fields);
        if (s.same) {
            put("    " + macro_ + "ASSERT(sizeof(" + s.type + ") == " + std::to_string(s.size) + "u, \"" + s.name +
                " is " + std::to_string(s.size) + " bytes\");");
            same_assertions(s, s.fields);
        }
        if (reads(s.fields))
            put("    const unsigned char* s = (const unsigned char*)src;");
        else
            put("    (void)src;");
        put("    memset(dst, 0, sizeof *dst);");
        from_fields(s.fields, "    ");
        put("}");
    }

    void from_fields(const std::vector<Field>& fields, const std::string& indent) {
        for (const Field& f : fields) {
            if (f.kind == Kind::bits)
                from_bits(f, indent);
            else if (f.kind == Kind::union_)
                union_cases(f, "dst->", indent, true);
            else
                from_field(f, indent);
        }
    }

    void from_field(const Field& f, const std::string& indent) {
        if (f.policy == Policy::null)
            return;
        if (f.policy == Policy::bytes) {
            uint64_t total = 1;
            for (const uint64_t count : f.counts)
                total *= count;
            put(indent + "memcpy(dst->" + f.member + ", s + " + std::to_string(f.offset) + ", " +
                std::to_string(total) + ");");
            return;
        }
        const Element e = open_loops(f, element_size(f), "dst->", indent);
        const std::string at = "s + " + e.offset;
        switch (f.type) {
        case Type::structure:
            put(e.indent + prefix_ + "_" + schema_.structs[f.structure].name + "_from_console(&" + e.member + ", " +
                at + ");");
            break;
        case Type::ptr:
            put(e.indent + e.member + " = " + macro_ + "TO_POINTER(" + e.member + ")((uintptr_t)" + load(f.type) + "(" +
                at + "));");
            break;
        case Type::u8: put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")(s[" + e.offset + "]);"); break;
        case Type::s8:
            put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")((int8_t)s[" + e.offset + "]);");
            break;
        case Type::s16:
        case Type::s32:
        case Type::s64: {
            const std::string bits = std::to_string(builtin_size(f.type) * 8);
            put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")((int" + bits + "_t)" + load(f.type) + "(" +
                at + "));");
            break;
        }
        default:
            put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")(" + load(f.type) + "(" + at + "));");
            break;
        }
        close_loops(f, indent);
    }

    // A union's cases, from the console (`base` "dst->") or to it ("src->"): the lines of the case its member's value
    // names, or else the else's lines, or else the union's bytes copied whole.
    void union_cases(const Field& u, const std::string& base, const std::string& indent, bool from) {
        const auto lines = [&](const std::vector<Field>& fields, const std::string& at) {
            if (from)
                from_fields(fields, at);
            else
                update_fields(fields, at);
        };
        const auto otherwise = [&](const std::string& at) {
            if (u.has_else) {
                lines(u.otherwise, at);
                return;
            }
            put(at + "/* a value no case names: the union's bytes as they are */");
            const std::string offset = std::to_string(u.offset);
            const std::string size = std::to_string(u.size);
            if (from)
                put(at + "memcpy(&dst->" + u.member + ", s + " + offset + ", " + size + ");");
            else
                put(at + "memcpy(d + " + offset + ", &src->" + u.member + ", " + size + ");");
        };
        if (u.cases.empty()) {
            otherwise(indent);
            return;
        }
        const std::string type = u.by_signed ? "int64_t" : "uint64_t";
        put(indent + "{");
        put(indent + "    const " + type + " by = (" + type + ")" + base + u.by + ";");
        for (size_t i = 0; i < u.cases.size(); ++i) {
            std::string condition;
            for (const uint64_t value : u.cases[i].values) {
                if (!condition.empty())
                    condition += " || ";
                condition += "by == " + literal(value, u.by_signed);
            }
            put(indent + (i == 0 ? "    if (" : "    } else if (") + condition + ") {");
            lines(u.cases[i].fields, indent + "        ");
        }
        if (!u.has_else || !u.otherwise.empty()) {
            put(indent + "    } else {");
            otherwise(indent + "        ");
        }
        put(indent + "    }");
        put(indent + "}");
    }

    // A case's value as a C constant of the union's `by` type.
    static std::string literal(uint64_t value, bool is_signed) {
        if (!is_signed)
            return "UINT64_C(" + hex(value) + ")";
        if (value == uint64_t{1} << 63)
            return "INT64_MIN";
        if (value >> 63)
            return "-INT64_C(" + std::to_string(0 - value) + ")";
        return "INT64_C(" + std::to_string(value) + ")";
    }

    // A bits field's unsigned type for its arithmetic: 32 bits wide at least, so shifts stay unsigned.
    static std::string bits_type(const Field& f) { return builtin_size(f.type) == 8 ? "uint64_t" : "uint32_t"; }
    static std::string constant(const Field& f, uint64_t value) {
        return builtin_size(f.type) == 8 ? "UINT64_C(" + hex(value) + ")" : hex(value) + "u";
    }
    static uint64_t ones(uint32_t width) { return width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1; }
    static std::string mask(const Field& f, uint32_t width) { return constant(f, ones(width)); }

    // Each member gets its bits, masked into its range when unsigned and sign-extended in 64-bit arithmetic when
    // signed: (v ^ top) - top, with `top` its top bit.
    void from_bits(const Field& f, const std::string& indent) {
        const std::string at = "s + " + std::to_string(f.offset);
        std::string read;
        if (builtin_size(f.type) == 1)
            read = "s[" + std::to_string(f.offset) + "]";
        else
            read = std::string(load(f.type)) + "(" + at + ")";
        put(indent + "{");
        put(indent + "    const " + bits_type(f) + " bits = " + read + ";");
        uint64_t shift = builtin_size(f.type) * 8;
        for (const Bits& b : f.bits) {
            shift -= b.width;
            const std::string member = "dst->" + b.member;
            const std::string value = shift ? "(bits >> " + std::to_string(shift) + ")" : "bits";
            std::string converted = value + " & " + mask(f, b.width);
            if (b.is_signed && b.width == 64) {
                converted = "(int64_t)bits";
            } else if (b.is_signed) {
                const std::string top = constant(f, uint64_t{1} << (b.width - 1));
                converted = "(int64_t)((" + converted + ") ^ " + top + ") - (int64_t)" + top;
            }
            put(indent + "    " + member + " = " + macro_ + "TO_BITS(" + member + ")(" + converted + ");");
        }
        put(indent + "}");
    }

    void to_console(const Struct& s) {
        put("int " + function(s, "to") + "(void* dst, const " + s.type + "* src) {");
        put("    memset(dst, 0, " + std::to_string(s.size) + ");");
        put("    return " + function(s, "update") + "(dst, src);");
        put("}");
    }

    void update_console(const Struct& s) {
        put("int " + function(s, "update") + "(void* dst, const " + s.type + "* src) {");
        const bool writes = reads(s.fields);
        if (writes)
            put("    unsigned char* d = (unsigned char*)dst;");
        else
            put("    (void)dst;");
        if (!writes && !decides(s.fields))
            put("    (void)src;");
        update_fields(s.fields, "    ");
        put("    return 1;");
        put("}");
    }

    void update_fields(const std::vector<Field>& fields, const std::string& indent) {
        for (const Field& f : fields) {
            if (f.kind == Kind::bits)
                update_bits(f, indent);
            else if (f.kind == Kind::union_)
                union_cases(f, "src->", indent, false);
            else
                update_field(f, indent);
        }
    }

    void update_field(const Field& f, const std::string& indent) {
        if (f.policy == Policy::null)
            return;
        if (f.policy == Policy::bytes) {
            uint64_t total = 1;
            for (const uint64_t count : f.counts)
                total *= count;
            put(indent + "memcpy(d + " + std::to_string(f.offset) + ", src->" + f.member + ", " +
                std::to_string(total) + ");");
            return;
        }
        const Element e = open_loops(f, element_size(f), "src->", indent);
        const std::string at = "d + " + e.offset;
        switch (f.type) {
        case Type::structure:
            put(e.indent + "if (!" + prefix_ + "_" + schema_.structs[f.structure].name + "_update_console(" + at +
                ", &" + e.member + "))");
            put(e.indent + "    return 0;");
            break;
        case Type::ptr:
            put(e.indent + "if ((uint64_t)(uintptr_t)" + e.member + " > 0xffffffffu)");
            put(e.indent + "    return 0;");
            put(e.indent + "sl_store_be32(" + at + ", (uint32_t)(uintptr_t)" + e.member + ");");
            break;
        case Type::u8:
        case Type::s8: put(e.indent + "d[" + e.offset + "] = (unsigned char)" + e.member + ";"); break;
        case Type::f32: put(e.indent + "sl_store_be_f32(" + at + ", (float)" + e.member + ");"); break;
        case Type::f64: put(e.indent + "sl_store_be_f64(" + at + ", (double)" + e.member + ");"); break;
        default: {
            const std::string bits = std::to_string(builtin_size(f.type) * 8);
            put(e.indent + "sl_store_be" + bits + "(" + at + ", (uint" + bits + "_t)" + e.member + ");");
            break;
        }
        }
        close_loops(f, indent);
    }

    // Each member's bits, masked, into the field's bytes already there: the bits no member names keep theirs.
    void update_bits(const Field& f, const std::string& indent) {
        const std::string type = bits_type(f);
        const uint32_t width = static_cast<uint32_t>(builtin_size(f.type) * 8);
        const std::string offset = std::to_string(f.offset);
        const std::string at = "d + " + offset;
        uint64_t named = 0;
        uint64_t shift = width;
        for (const Bits& b : f.bits) {
            shift -= b.width;
            named |= ones(b.width) << shift;
        }
        const uint64_t keep = ones(width) & ~named;
        put(indent + "{");
        if (keep == 0) {
            put(indent + "    " + type + " bits = 0;");
        } else {
            const std::string read =
                width == 8 ? "d[" + offset + "]" : "sl_load_be" + std::to_string(width) + "(" + at + ")";
            put(indent + "    " + type + " bits = " + read + " & " + constant(f, keep) + ";");
        }
        shift = width;
        for (const Bits& b : f.bits) {
            shift -= b.width;
            std::string value = "((" + type + ")src->" + b.member + " & " + mask(f, b.width) + ")";
            if (shift)
                value += " << " + std::to_string(shift);
            put(indent + "    bits |= " + value + ";");
        }
        switch (width) {
        case 8: put(indent + "    d[" + offset + "] = (unsigned char)bits;"); break;
        case 16: put(indent + "    sl_store_be16(" + at + ", (uint16_t)bits);"); break;
        case 32: put(indent + "    sl_store_be32(" + at + ", bits);"); break;
        default: put(indent + "    sl_store_be64(" + at + ", bits);"); break;
        }
        put(indent + "}");
    }

    const Schema& schema_;
    const std::string& prefix_;
    const std::string macro_;
    std::string out_;
};

// ---- The description ----

const char* builtin_name(Type type) {
    for (const Builtin& builtin : builtins) {
        if (builtin.type == type)
            return builtin.name;
    }
    return "";
}

const char* policy_name(Policy policy) {
    switch (policy) {
    case Policy::bytes: return "bytes";
    case Policy::offset: return "offset";
    case Policy::null: return "null";
    default: return "";
    }
}

// A union's case value, signed when its `by` is.
std::string case_value(uint64_t value, bool is_signed) {
    return is_signed ? std::to_string(static_cast<int64_t>(value)) : std::to_string(value);
}

void describe_fields(const Schema& schema, const std::vector<Field>& fields, const std::string& indent,
                     std::string& out) {
    for (const Field& f : fields) {
        out += indent + std::to_string(f.line);
        if (f.kind == Kind::union_) {
            out += " union " + f.member + " at " + std::to_string(f.offset) + " size " + std::to_string(f.size) +
                   " by " + f.by + "\n";
            for (const Case& c : f.cases) {
                out += indent + "    " + std::to_string(c.line) + " case ";
                for (size_t i = 0; i < c.values.size(); ++i)
                    out += (i ? "," : "") + case_value(c.values[i], f.by_signed);
                out += "\n";
                describe_fields(schema, c.fields, indent + "        ", out);
            }
            if (f.has_else) {
                out += indent + "    " + std::to_string(f.else_line) + " else\n";
                describe_fields(schema, f.otherwise, indent + "        ", out);
            }
            continue;
        }
        if (f.kind == Kind::bits) {
            out += " bits " + std::string(builtin_name(f.type)) + " at " + std::to_string(f.offset) + " size " +
                   std::to_string(builtin_size(f.type));
            for (const Bits& b : f.bits)
                out += " " + b.member + ":" + std::to_string(b.width) + (b.is_signed ? "s" : "");
            out += "\n";
            continue;
        }
        const bool structure = f.type == Type::structure;
        const Struct* s = structure ? &schema.structs[f.structure] : nullptr;
        out += " field " + f.member + " at " + std::to_string(f.offset) + " size " +
               std::to_string(s ? s->size : builtin_size(f.type)) + " " + (s ? s->name : builtin_name(f.type));
        for (size_t i = 0; i < f.counts.size(); ++i)
            out += (i ? "," : " counts ") + std::to_string(f.counts[i]);
        if (f.policy != Policy::none)
            out += " policy " + std::string(policy_name(f.policy));
        out += "\n";
    }
}

} // namespace

std::string describe(const Schema& schema) {
    std::string out;
    for (const Struct& s : schema.structs) {
        out += "struct " + s.name + " line " + std::to_string(s.line) + " size " + std::to_string(s.size) + " type \"" +
               s.type + "\"" + (s.same ? " same" : "") + "\n";
        describe_fields(schema, s.fields, "    ", out);
    }
    return out;
}

bool valid_identifier(std::string_view text) {
    if (text.empty() || (text[0] >= '0' && text[0] <= '9'))
        return false;
    for (const char c : text) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    }
    return true;
}

bool parse(std::string_view text, Schema& out, Error& error) {
    out = Schema{};
    Parser parser(out, error);
    int number = 0;
    for (size_t start = 0; start <= text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        ++number;
        if (!parser.line(number, text.substr(start, end - start)))
            return false;
        start = end + 1;
    }
    return parser.finish();
}

Output generate(const Schema& schema, const std::string& prefix, const std::string& header_name,
                const std::vector<std::string>& includes) {
    // The guard: the prefix and the header's name, each byte that is not a letter or a digit as '_'.
    std::string guard = upper(prefix) + "_" + upper(header_name);
    for (char& c : guard) {
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')))
            c = '_';
    }
    Writer writer(schema, prefix);
    Output output;
    output.header = writer.header(guard, includes);
    output.source = writer.source(header_name);
    return output;
}

} // namespace sonar::schema
