#include "schema.hpp"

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

bool reserved(std::string_view name) {
    return find_builtin(name) || name == "bits" || name == "end" || name == "struct";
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

// "<member>[<n>]...": the member and its counts, each at least 1.
bool parse_member(std::string_view text, std::string& member, std::vector<uint64_t>& counts) {
    const size_t bracket = text.find('[');
    member = std::string(text.substr(0, bracket));
    if (!valid_identifier(member))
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
        if (tokens_[0] == "end") {
            if (tokens_.size() != 1)
                return malformed();
            out_.structs.push_back(std::move(current_));
            current_ = Struct{};
            open_ = false;
            return true;
        }
        if (tokens_[0] == "bits")
            return bits();
        return field();
    }

    bool finish() {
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

    // struct <Name> size <n> type "<ctype>"
    bool structure() {
        if (tokens_.size() != 6 || tokens_[0] != "struct" || tokens_[2] != "size" || tokens_[4] != "type")
            return malformed();
        const std::string_view name = tokens_[1];
        const std::string_view type = tokens_[5];
        uint64_t size = 0;
        if (!valid_identifier(name) || reserved(name) || !parse_number(tokens_[3], size) || type.size() < 3 ||
            type.front() != '"' || type.back() != '"')
            return malformed();
        if (find_struct(name))
            return fail("structure " + std::string(name) + " is named twice");
        current_ = Struct{line_, std::string(name), size, std::string(type.substr(1, type.size() - 2)), {}};
        members_.clear();
        ranges_.clear();
        open_ = true;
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

    bool name_member(const std::string& member) {
        for (const std::string& named : members_) {
            if (named == member)
                return fail("member " + member + " is named twice");
        }
        members_.push_back(member);
        return true;
    }

    // Checks the field's bytes against the structure's size and the fields before it, then adds it.
    bool place(Field field, uint64_t bytes, const std::string& label) {
        if (field.offset > current_.size || bytes > current_.size - field.offset)
            return fail(label + " ends past the structure's size of " + std::to_string(current_.size));
        for (size_t i = 0; i < current_.fields.size(); ++i) {
            if (bytes != 0 && ranges_[i].second != 0 && field.offset < ranges_[i].first + ranges_[i].second &&
                ranges_[i].first < field.offset + bytes)
                return fail(label + " overlaps a field before it at offset " + std::to_string(ranges_[i].first));
        }
        ranges_.emplace_back(field.offset, bytes);
        current_.fields.push_back(std::move(field));
        return true;
    }

    // <type> <member>[<n>]... <offset> [<policy>]
    bool field() {
        if (tokens_.size() != 3 && tokens_.size() != 4)
            return malformed();
        Field f{line_, Type::u8, 0, {}, {}, 0, Policy::none, {}};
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

    // bits <type> <offset> { <member>:<width> ... }
    bool bits() {
        if (tokens_.size() < 6 || tokens_[3] != "{" || tokens_.back() != "}")
            return malformed();
        Field f{line_, Type::u8, 0, {}, {}, 0, Policy::none, {}};
        if (!parse_number(tokens_[2], f.offset))
            return malformed();
        for (size_t i = 4; i + 1 < tokens_.size(); ++i) {
            const std::string_view token = tokens_[i];
            const size_t colon = token.find(':');
            Bits b{std::string(token.substr(0, colon)), 0};
            uint64_t width = 0;
            if (colon == std::string_view::npos || !valid_identifier(b.member) ||
                !parse_number(token.substr(colon + 1), width) || width == 0 || width > 64)
                return malformed();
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

    Schema& out_;
    Error& error_;
    int line_ = 0;
    std::vector<std::string_view> tokens_;
    bool open_ = false;
    Struct current_{};
    std::vector<std::string> members_;
    std::vector<std::pair<uint64_t, uint64_t>> ranges_; // each field's offset and bytes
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
        put("");
        put("/* Each assignment converts to its member's type explicitly. */");
        put("#ifdef __cplusplus");
        put("#include <type_traits>");
        put("#define " + macro_ + "TO(member) static_cast<std::remove_reference_t<decltype(member)>>");
        put("#define " + macro_ + "TO_POINTER(member) reinterpret_cast<std::remove_reference_t<decltype(member)>>");
        put("#define " + macro_ + "ASSERT(condition, message) static_assert(condition, message)");
        put("#else");
        put("#if defined(__GNUC__) || defined(__clang__)");
        put("#define " + macro_ + "TO(member) (__typeof__(member))");
        put("#else");
        put("#define " + macro_ + "TO(member)");
        put("#endif");
        put("#define " + macro_ + "TO_POINTER(member) " + macro_ + "TO(member)");
        put("#define " + macro_ + "ASSERT(condition, message) _Static_assert(condition, message)");
        put("#endif");
        for (const Struct& s : schema_.structs) {
            put("");
            from_console(s);
            put("");
            to_console(s);
        }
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
    Element open_loops(const Field& f, uint64_t element_size, const std::string& base) {
        Element e{base + f.member, std::to_string(f.offset), "    "};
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
    void close_loops(const Field& f) {
        for (size_t i = f.counts.size(); i-- > 0;)
            put(std::string(4 * (i + 1), ' ') + "}");
    }

    uint64_t element_size(const Field& f) const {
        return f.type == Type::structure ? schema_.structs[f.structure].size : builtin_size(f.type);
    }

    // The static assertions on a structure's members: array counts, bytes sizes, pointer-wide ptr members.
    void assertions(const Struct& s) {
        for (const Field& f : s.fields) {
            if (f.bits.size())
                continue;
            const std::string name = s.name + "." + f.member;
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

    static bool reads(const Struct& s) {
        for (const Field& f : s.fields) {
            if (f.policy != Policy::null)
                return true;
        }
        return false;
    }

    void from_console(const Struct& s) {
        put("void " + function(s, "from") + "(" + s.type + "* dst, const void* src) {");
        assertions(s);
        if (reads(s))
            put("    const unsigned char* s = (const unsigned char*)src;");
        else
            put("    (void)src;");
        put("    memset(dst, 0, sizeof *dst);");
        for (const Field& f : s.fields) {
            if (!f.bits.empty()) {
                from_bits(f);
                continue;
            }
            if (f.policy == Policy::null)
                continue;
            if (f.policy == Policy::bytes) {
                uint64_t total = 1;
                for (const uint64_t count : f.counts)
                    total *= count;
                put("    memcpy(dst->" + f.member + ", s + " + std::to_string(f.offset) + ", " + std::to_string(total) +
                    ");");
                continue;
            }
            const Element e = open_loops(f, element_size(f), "dst->");
            const std::string at = "s + " + e.offset;
            switch (f.type) {
            case Type::structure:
                put(e.indent + prefix_ + "_" + schema_.structs[f.structure].name + "_from_console(&" + e.member + ", " +
                    at + ");");
                break;
            case Type::ptr:
                put(e.indent + e.member + " = " + macro_ + "TO_POINTER(" + e.member + ")((uintptr_t)" + load(f.type) +
                    "(" + at + "));");
                break;
            case Type::u8:
                put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")(s[" + e.offset + "]);");
                break;
            case Type::s8:
                put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")((int8_t)s[" + e.offset + "]);");
                break;
            case Type::s16:
            case Type::s32:
            case Type::s64: {
                const std::string bits = std::to_string(builtin_size(f.type) * 8);
                put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")((int" + bits + "_t)" + load(f.type) +
                    "(" + at + "));");
                break;
            }
            default:
                put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")(" + load(f.type) + "(" + at + "));");
                break;
            }
            close_loops(f);
        }
        put("}");
    }

    // A bits field's unsigned type for its arithmetic: 32 bits wide at least, so shifts stay unsigned.
    static std::string bits_type(const Field& f) { return builtin_size(f.type) == 8 ? "uint64_t" : "uint32_t"; }
    static std::string mask(const Field& f, uint32_t width) {
        const uint64_t value = width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
        return builtin_size(f.type) == 8 ? "UINT64_C(" + hex(value) + ")" : hex(value) + "u";
    }

    void from_bits(const Field& f) {
        const std::string at = "s + " + std::to_string(f.offset);
        std::string read;
        if (builtin_size(f.type) == 1)
            read = "s[" + std::to_string(f.offset) + "]";
        else
            read = std::string(load(f.type)) + "(" + at + ")";
        put("    {");
        put("        const " + bits_type(f) + " bits = " + read + ";");
        uint64_t shift = builtin_size(f.type) * 8;
        for (const Bits& b : f.bits) {
            shift -= b.width;
            const std::string member = "dst->" + b.member;
            const std::string value = shift ? "(bits >> " + std::to_string(shift) + ")" : "bits";
            put("        " + member + " = " + macro_ + "TO(" + member + ")(" + value + " & " + mask(f, b.width) + ");");
        }
        put("    }");
    }

    void to_console(const Struct& s) {
        put("int " + function(s, "to") + "(void* dst, const " + s.type + "* src) {");
        put("    unsigned char* d = (unsigned char*)dst;");
        put("    memset(d, 0, " + std::to_string(s.size) + ");");
        for (const Field& f : s.fields) {
            if (!f.bits.empty()) {
                to_bits(f);
                continue;
            }
            if (f.policy == Policy::null)
                continue;
            if (f.policy == Policy::bytes) {
                uint64_t total = 1;
                for (const uint64_t count : f.counts)
                    total *= count;
                put("    memcpy(d + " + std::to_string(f.offset) + ", src->" + f.member + ", " + std::to_string(total) +
                    ");");
                continue;
            }
            const Element e = open_loops(f, element_size(f), "src->");
            const std::string at = "d + " + e.offset;
            switch (f.type) {
            case Type::structure:
                put(e.indent + "if (!" + prefix_ + "_" + schema_.structs[f.structure].name + "_to_console(" + at +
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
            close_loops(f);
        }
        put("    return 1;");
        put("}");
    }

    void to_bits(const Field& f) {
        const std::string type = bits_type(f);
        put("    {");
        put("        " + type + " bits = 0;");
        uint64_t shift = builtin_size(f.type) * 8;
        for (const Bits& b : f.bits) {
            shift -= b.width;
            std::string value = "((" + type + ")src->" + b.member + " & " + mask(f, b.width) + ")";
            if (shift)
                value += " << " + std::to_string(shift);
            put("        bits |= " + value + ";");
        }
        const std::string at = "d + " + std::to_string(f.offset);
        switch (builtin_size(f.type)) {
        case 1: put("        d[" + std::to_string(f.offset) + "] = (unsigned char)bits;"); break;
        case 2: put("        sl_store_be16(" + at + ", (uint16_t)bits);"); break;
        case 4: put("        sl_store_be32(" + at + ", bits);"); break;
        default: put("        sl_store_be64(" + at + ", bits);"); break;
        }
        put("    }");
    }

    const Schema& schema_;
    const std::string& prefix_;
    const std::string macro_;
    std::string out_;
};

} // namespace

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
