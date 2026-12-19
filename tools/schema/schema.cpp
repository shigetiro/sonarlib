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

// SL_SCHEMA_MAX_LEVELS: a ptr's own target and up to three arrays of pointers before it.
constexpr size_t max_levels = 4;

uint64_t builtin_size(Type type) {
    for (const Builtin& builtin : builtins) {
        if (builtin.type == type)
            return builtin.size;
    }
    return 0;
}

bool is_integer(Type type) { return type <= Type::s64; }
bool signed_type(Type type) { return type == Type::s8 || type == Type::s16 || type == Type::s32 || type == Type::s64; }

// The words that begin a line, and `string`, a target, which no structure may be named.
bool reserved(std::string_view name) {
    return find_builtin(name) || name == "bits" || name == "end" || name == "struct" || name == "union" ||
           name == "case" || name == "else" || name == "string";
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

// A value of `size` bytes, or of a bits member `width` wide when not 0, as an until count reads it: whether `text`,
// decimal or 0x hex with a leading '-' when negative, fits, and its bits sign-extended to 64 when signed.
bool parse_value(std::string_view text, uint64_t size, uint32_t width, bool is_signed, uint64_t& out,
                 std::string& why) {
    const bool negative = !text.empty() && text.front() == '-';
    if (negative)
        text.remove_prefix(1);
    uint64_t magnitude = 0;
    if (!parse_number(text, magnitude)) {
        why = "is not a number";
        return false;
    }
    const uint32_t bits = width ? width : static_cast<uint32_t>(size * 8);
    if (negative && !is_signed) {
        why = "is negative, and its member is unsigned";
        return false;
    }
    const uint64_t top = uint64_t{1} << (bits - 1); // the sign bit of a signed member
    const uint64_t most = bits == 64 ? UINT64_MAX : (uint64_t{1} << bits) - 1;
    if ((is_signed && magnitude > (negative ? top : top - 1)) || (!is_signed && magnitude > most)) {
        why = "is past its member's range";
        return false;
    }
    out = negative ? 0 - magnitude : magnitude;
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
        if (open_) {
            line_ = current_.line;
            return fail("structure " + current_.name + " has no end");
        }
        for (Struct& s : out_.structs) {
            if (!resolve(s.fields))
                return false;
        }
        return true;
    }

  private:
    bool fail(std::string message) {
        error_.line = line_;
        error_.message = std::move(message);
        return false;
    }
    bool malformed() { return fail("malformed line"); }

    // struct <Name> size <n> type "<ctype>" [same] [order be|le] [align <n>], the last three in any order
    bool structure() {
        if (tokens_.size() < 6 || tokens_[0] != "struct" || tokens_[2] != "size" || tokens_[4] != "type")
            return malformed();
        bool same = false;
        bool ordered = false;
        Order order = Order::big;
        uint64_t align = 0;
        for (size_t i = 6; i < tokens_.size(); ++i) {
            if (tokens_[i] == "same" && !same) {
                same = true;
            } else if (tokens_[i] == "order" && !ordered && i + 1 < tokens_.size() &&
                       (tokens_[i + 1] == "be" || tokens_[i + 1] == "le")) {
                ordered = true;
                order = tokens_[++i] == "le" ? Order::little : Order::big;
            } else if (tokens_[i] == "align" && align == 0 && i + 1 < tokens_.size() &&
                       parse_number(tokens_[i + 1], align) && align != 0 && (align & (align - 1)) == 0 &&
                       align <= 0x10000) {
                ++i;
            } else {
                return malformed();
            }
        }
        const std::string_view name = tokens_[1];
        const std::string_view type = tokens_[5];
        uint64_t size = 0;
        if (!valid_identifier(name) || reserved(name) || !parse_number(tokens_[3], size) || type.size() < 3 ||
            type.front() != '"' || type.back() != '"')
            return malformed();
        if (find_struct(name))
            return fail("structure " + std::string(name) + " is named twice");
        current_ =
            Struct{line_, std::string(name),           size, std::string(type.substr(1, type.size() - 2)), {}, same,
                   order, static_cast<uint32_t>(align)};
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

    // <type> <member>[<n>]... <offset> [<policy>] [-> <target> [<count>]]...
    bool field() {
        const size_t words = static_cast<size_t>(std::find(tokens_.begin(), tokens_.end(), "->") - tokens_.begin());
        if (words != 3 && words != 4)
            return malformed();
        Field f;
        f.line = line_;
        uint64_t element = 0;
        if (!parse_member(tokens_[1], f.member, f.counts) || !parse_number(tokens_[2], f.offset))
            return malformed();
        if (words == 4 && tokens_[3] != "bytes" && tokens_[3] != "offset" && tokens_[3] != "null")
            return malformed();
        if (!find_type(tokens_[0], f.type, f.structure, element))
            return false;
        f.member = path(std::move(f.member)); // its path from the structure, which a count's errors name
        if (words < tokens_.size()) {
            if (f.type != Type::ptr)
                return fail("only a ptr has a target, not " + std::string(tokens_[0]));
            if (words == 4 && tokens_[3] == "null")
                return fail("a null ptr has no target: the game sets it");
            if (!targets(f, words))
                return false;
        }
        if (words == 4) {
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

    // The levels of a ptr's target from tokens_[at], each `-> <target> [<count>]`, the count's words in brackets.
    bool targets(Field& f, size_t at) {
        while (at < tokens_.size()) {
            if (tokens_[at] != "->" || at + 1 == tokens_.size())
                return malformed();
            if (!f.targets.empty() && f.targets.back().kind != TargetKind::ptr)
                return fail("a further -> follows only a ptr target, not " + f.targets.back().name);
            Target t;
            t.name = std::string(tokens_[at + 1]);
            at += 2;
            if (!valid_identifier(t.name))
                return malformed();
            if (t.name == "string") {
                t.kind = TargetKind::string;
            } else if (t.name == "ptr") {
                t.kind = TargetKind::ptr;
            } else if (const Builtin* builtin = find_builtin(t.name)) {
                t.kind = TargetKind::scalar;
                t.scalar = builtin->type;
            } else {
                t.kind = TargetKind::structure; // resolved after the last line, so it may come later or be this one
            }
            if (at < tokens_.size() && tokens_[at].front() == '[') {
                std::vector<std::string_view> words;
                for (bool first = true;; first = false) {
                    if (at == tokens_.size())
                        return malformed();
                    std::string_view word = tokens_[at++];
                    if (first)
                        word.remove_prefix(1);
                    const bool last = !word.empty() && word.back() == ']';
                    if (last)
                        word.remove_suffix(1);
                    if (!word.empty())
                        words.push_back(word);
                    if (last)
                        break;
                }
                if (!count(f, t, words))
                    return false;
            }
            f.targets.push_back(std::move(t));
            if (f.targets.size() > max_levels)
                return fail("a ptr's targets go " + std::to_string(max_levels) + " levels deep at most");
        }
        if (f.targets.back().kind == TargetKind::ptr)
            return fail("a ptr target needs a further -> for what its pointers point to");
        return true;
    }

    // A target's count from the words in its brackets: <n>, by <path>, until [<path>] == <value>, extent or
    // call <name>.
    bool count(const Field& f, Target& t, const std::vector<std::string_view>& words) {
        if (t.kind == TargetKind::string)
            return fail("a string's count is its NUL, so it takes none");
        if (words.size() == 1 && words[0] == "extent") {
            t.count = CountKind::extent;
            return true;
        }
        if (words.size() == 1) {
            if (!parse_number(words[0], t.value) || t.value == 0)
                return malformed();
            return true;
        }
        if (words.size() == 2 && words[0] == "call") {
            if (!valid_identifier(words[1]))
                return malformed();
            t.count = CountKind::call;
            t.call = std::string(words[1]);
            return true;
        }
        if (words.size() == 2 && words[0] == "by") {
            if (!valid_path(words[1]))
                return malformed();
            t.count = CountKind::by;
            t.by = std::string(words[1]);
            std::string why;
            if (!find_count_by(t.by, t.by_signed, why))
                return fail("member " + f.member + "'s count by " + t.by + " " + why);
            return true;
        }
        const bool named = words.size() == 4;
        if ((words.size() != 3 && !named) || words[0] != "until" || words[named ? 2 : 1] != "==")
            return malformed();
        t.count = CountKind::until;
        t.until.text = std::string(words[named ? 3 : 2]);
        if (named) {
            if (!valid_path(words[1]))
                return malformed();
            t.until.path = std::string(words[1]);
            if (t.kind != TargetKind::structure)
                return fail("until " + t.until.path + " names a member, which a " + t.name +
                            " target has not: it takes until == VALUE");
            return true; // resolved with the structure, after the last line
        }
        if (t.kind == TargetKind::structure)
            return fail("until on structure " + t.name + " names its member: until PATH == VALUE");
        t.until.order = current_.order; // a scalar target's elements and an array's pointers are in the holder's
        if (t.kind == TargetKind::ptr) {
            t.until.size = 4;
            t.until.is_pointer = true;
        } else if (is_integer(t.scalar)) {
            t.until.size = find_builtin(t.name)->size;
            t.until.is_signed = signed_type(t.scalar);
        } else {
            return fail("until compares an integer, and " + t.name + " is not one");
        }
        return until_value(t.until, t.name);
    }

    // An until count's value against its member `what`, once the member is resolved: a ptr's is 0.
    bool until_value(Until& u, const std::string& what) {
        std::string why;
        if (u.is_pointer && u.text != "0")
            return fail("until value " + u.text + " of " + what + " is not 0: a ptr ends a count as NULL");
        if (!parse_value(u.text, u.size, u.width, u.is_signed, u.value, why))
            return fail("until value " + u.text + " of " + what + " " + why);
        return true;
    }

    // A by count's member among the lines above: outside a union, and inside the open union, the lines above in
    // its case or else.
    bool find_count_by(std::string_view by, bool& is_signed, std::string& why) const {
        if (find_by(current_.fields, by, is_signed, why))
            return true;
        if (!why.empty())
            return false;
        if (union_open_) {
            const Field& u = current_.fields.back();
            if (find_by(u.has_else ? u.otherwise : u.cases.back().fields, by, is_signed, why))
                return true;
            if (!why.empty())
                return false;
        }
        why = "is not a member that a line above it converts";
        return false;
    }

    // After the last line: each structure target's structure, which may be declared after the line or be the
    // structure itself, and each until count's member in it.
    bool resolve(std::vector<Field>& fields) {
        for (Field& f : fields) {
            for (Case& c : f.cases) {
                if (!resolve(c.fields))
                    return false;
            }
            if (!resolve(f.otherwise))
                return false;
            line_ = f.line;
            for (Target& t : f.targets) {
                if (t.kind != TargetKind::structure)
                    continue;
                if (!find_struct(t.name, &t.structure))
                    return fail("target " + t.name + " is not a structure, a scalar type, string or ptr");
                if (t.count != CountKind::until)
                    continue;
                const Struct& target = out_.structs[t.structure];
                std::string why;
                if (!find_until(target, t.until.path, 0, t.until, why))
                    return fail("until " + t.until.path + " " +
                                (why.empty() ? "is not a member of structure " + target.name : why));
                if (!until_value(t.until, target.name + "." + t.until.path))
                    return false;
            }
        }
        return true;
    }

    // Finds an until count's member `path` in structure `s`, whose element starts `base` bytes into the target's:
    // an integer or ptr field or a bits member, outside a union and an array, through structure fields. Fills `u`'s
    // place, or `why` when it is found but is not one; leaves `why` empty when it is not found.
    bool find_until(const Struct& s, std::string_view path, uint64_t base, Until& u, std::string& why) const {
        const auto under = [&](const std::string& member) {
            return path.size() > member.size() && path.substr(0, member.size()) == member && path[member.size()] == '.';
        };
        for (const Field& f : s.fields) {
            if (f.kind == Kind::bits) {
                uint32_t shift = static_cast<uint32_t>(builtin_size(f.type) * 8);
                for (const Bits& b : f.bits) {
                    shift -= b.width;
                    if (b.member == path) {
                        u.offset = base + f.offset;
                        u.size = builtin_size(f.type);
                        u.order = s.order;
                        u.is_signed = b.is_signed;
                        u.shift = shift;
                        u.width = b.width;
                        return true;
                    }
                }
                continue;
            }
            if (f.kind == Kind::union_) {
                if (path == f.member || under(f.member)) {
                    why = "is in union " + f.member + ": an until member lies outside a union";
                    return false;
                }
                continue;
            }
            if (f.member == path) {
                if (!f.counts.empty())
                    why = "is an array";
                else if (f.type == Type::structure)
                    why = "is a structure";
                else if (f.type != Type::ptr && !is_integer(f.type))
                    why = "is not an integer";
                else {
                    u.offset = base + f.offset;
                    u.size = builtin_size(f.type);
                    u.order = s.order;
                    u.is_signed = signed_type(f.type);
                    u.is_pointer = f.type == Type::ptr;
                    return true;
                }
                return false;
            }
            if (f.type == Type::structure && under(f.member)) {
                if (!f.counts.empty()) {
                    why = "is in an array of structures";
                    return false;
                }
                return find_until(out_.structs[f.structure], path.substr(f.member.size() + 1), base + f.offset, u, why);
            }
        }
        return false;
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
    // member of a structure field through its structure's schema. Fills `is_signed`, or `why` when it is found but is
    // not one; leaves `why` empty when it is not found.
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
        return false; // not found, `why` left empty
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
            return fail("union " + f.member + "'s member " + f.by + " " +
                        (why.empty() ? "is not a member that a line above the union converts" : why));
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

// The load of a scalar wider than a byte in the structure's order.
const char* load(Type type, Order order) {
    const bool le = order == Order::little;
    switch (type) {
    case Type::u16:
    case Type::s16: return le ? "sl_load_le16" : "sl_load_be16";
    case Type::u32:
    case Type::s32:
    case Type::ptr: return le ? "sl_load_le32" : "sl_load_be32";
    case Type::u64:
    case Type::s64: return le ? "sl_load_le64" : "sl_load_be64";
    case Type::f32: return le ? "sl_load_le_f32" : "sl_load_be_f32";
    case Type::f64: return le ? "sl_load_le_f64" : "sl_load_be_f64";
    default: return "";
    }
}

// The start of a store's name in the structure's order: "sl_store_be", then "32" or "_f32".
const char* store(Order order) { return order == Order::little ? "sl_store_le" : "sl_store_be"; }

// Whether a ptr line of `fields` names a target, in a union's cases and else too.
bool targeted(const std::vector<Field>& fields) {
    for (const Field& f : fields) {
        if (!f.targets.empty() || targeted(f.otherwise))
            return true;
        for (const Case& c : f.cases) {
            if (targeted(c.fields))
                return true;
        }
    }
    return false;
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
        : schema_(schema), prefix_(prefix), macro_(upper(prefix) + "_SCHEMA_"),
          walks_(std::any_of(schema.structs.begin(), schema.structs.end(),
                             [](const Struct& s) { return targeted(s.fields); })) {}

    std::string header(const std::string& guard, const std::vector<std::string>& includes) {
        out_.clear();
        put("/* Generated by sl-schema. Edit the schema, not this file. */");
        put("#ifndef " + guard);
        put("#define " + guard);
        put("");
        for (const std::string& include : includes)
            put("#include \"" + include + "\"");
        put("#include <sonar/endian.h>");
        if (walks_)
            put("#include <sonar/import_walk.h>");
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
            if (!walks_)
                continue;
            put("extern const sl_schema_type " + name(s, "type") + ";");
            if (has_ptr(s.fields))
                put("int " + name(s, "visit") + "(const " + s.type + "* host, sl_schema_visit_fn fn, void* user);");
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
        put("#define " + macro_ +
            "STORE_POINTER(member, value) ((member) = reinterpret_cast<std::remove_reference_t<decltype(member)>>("
            "value))");
        put("#define " + macro_ + "TO_BITS(member) " + macro_ + "TO(member)");
        put("#define " + macro_ + "ASSERT(condition, message) static_assert(condition, message)");
        if (walks_)
            put("#define " + macro_ + "ALIGNOF(type) alignof(type)");
        put("#else");
        put("#if defined(__GNUC__) || defined(__clang__)");
        put("#define " + macro_ + "TO(member) (__typeof__(member))");
        put("#define " + macro_ + "STORE_POINTER(member, value) ((member) = (__typeof__(member))(value))");
        put("#else");
        put("#define " + macro_ + "TO(member)");
        put("#define " + macro_ +
            "STORE_POINTER(member, value) do { const uintptr_t sl_ptr_ = (value); memcpy(&(member), &sl_ptr_, "
            "sizeof sl_ptr_); } while (0)");
        put("#endif");
        put("#define " + macro_ + "TO_BITS(member)");
        put("#define " + macro_ + "ASSERT(condition, message) _Static_assert(condition, message)");
        if (walks_)
            put("#define " + macro_ + "ALIGNOF(type) _Alignof(type)");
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
            if (walks_) {
                put("");
                walk(s);
            }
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
    std::string name(const Struct& s, const std::string& what) const { return prefix_ + "_" + s.name + "_" + what; }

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
        order_ = s.order;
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
            put(e.indent + macro_ + "STORE_POINTER(" + e.member + ", (uintptr_t)" + load(f.type, order_) + "(" + at +
                "));");
            break;
        case Type::u8: put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")(s[" + e.offset + "]);"); break;
        case Type::s8:
            put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")((int8_t)s[" + e.offset + "]);");
            break;
        case Type::s16:
        case Type::s32:
        case Type::s64: {
            const std::string bits = std::to_string(builtin_size(f.type) * 8);
            put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")((int" + bits + "_t)" +
                load(f.type, order_) + "(" + at + "));");
            break;
        }
        default:
            put(e.indent + e.member + " = " + macro_ + "TO(" + e.member + ")(" + load(f.type, order_) + "(" + at +
                "));");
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
            read = std::string(load(f.type, order_)) + "(" + at + ")";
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
        order_ = s.order;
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
            put(e.indent + store(order_) + "32(" + at + ", (uint32_t)(uintptr_t)" + e.member + ");");
            break;
        case Type::u8:
        case Type::s8: put(e.indent + "d[" + e.offset + "] = (unsigned char)" + e.member + ";"); break;
        case Type::f32: put(e.indent + store(order_) + "_f32(" + at + ", (float)" + e.member + ");"); break;
        case Type::f64: put(e.indent + store(order_) + "_f64(" + at + ", (double)" + e.member + ");"); break;
        default: {
            const std::string bits = std::to_string(builtin_size(f.type) * 8);
            put(e.indent + store(order_) + bits + "(" + at + ", (uint" + bits + "_t)" + e.member + ");");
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
                width == 8 ? "d[" + offset + "]" : std::string(load(f.type, order_)) + "(" + at + ")";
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
        case 16: put(indent + "    " + store(order_) + "16(" + at + ", (uint16_t)bits);"); break;
        case 32: put(indent + "    " + store(order_) + "32(" + at + ", bits);"); break;
        default: put(indent + "    " + store(order_) + "64(" + at + ", bits);"); break;
        }
        put(indent + "}");
    }

    // ---- The walk's type descriptions and visitors, for a schema with a target ----

    // Whether a structure's lines hold a ptr, through its structure fields and its unions' cases and else too.
    bool has_ptr(const std::vector<Field>& fields) const {
        for (const Field& f : fields) {
            if (f.kind == Kind::field && f.type == Type::ptr)
                return true;
            if (f.kind == Kind::field && f.type == Type::structure && has_ptr(schema_.structs[f.structure].fields))
                return true;
            if (f.kind == Kind::union_ && has_ptr(f.otherwise))
                return true;
            for (const Case& c : f.cases) {
                if (has_ptr(c.fields))
                    return true;
            }
        }
        return false;
    }
    // Whether the lines themselves hold a ptr, in their unions' cases and else too, not through structure fields.
    static bool direct_ptr(const std::vector<Field>& fields) {
        for (const Field& f : fields) {
            if (f.kind == Kind::field && f.type == Type::ptr)
                return true;
            if (direct_ptr(f.otherwise))
                return true;
            for (const Case& c : f.cases) {
                if (direct_ptr(c.fields))
                    return true;
            }
        }
        return false;
    }

    // A structure's console alignment: its lines', raised to the one its `align` word declares.
    uint32_t console_align(const Struct& s) const { return std::max(console_align(s.fields), s.align); }

    // The largest natural console alignment of the lines' elements: a scalar's size, a ptr's 4, a structure's own,
    // a bits field's container's, a union's lines'.
    uint32_t console_align(const std::vector<Field>& fields) const {
        uint32_t align = 1;
        for (const Field& f : fields) {
            uint32_t a = 1;
            if (f.kind == Kind::union_) {
                a = console_align(f.otherwise);
                for (const Case& c : f.cases)
                    a = std::max(a, console_align(c.fields));
            } else if (f.type == Type::structure) {
                a = console_align(schema_.structs[f.structure]);
            } else {
                a = static_cast<uint32_t>(builtin_size(f.type));
            }
            align = std::max(align, a);
        }
        return align;
    }

    static const char* order_name(Order order) {
        return order == Order::little ? "SL_SCHEMA_ORDER_LITTLE" : "SL_SCHEMA_ORDER_BIG";
    }

    // A structure's walk support: its ptrs' targets, its visitor, and its type description.
    void walk(const Struct& s) {
        order_ = s.order;
        target_arrays(s, s.fields);
        const bool ptrs = has_ptr(s.fields);
        if (ptrs) {
            put("static int " + name(s, "visit_in") + "(const " + s.type +
                "* h, const unsigned char* root, uint64_t at, sl_schema_visit_fn fn, void* user) {");
            if (direct_ptr(s.fields))
                put("    sl_schema_ptr p;");
            if (targeted(s.fields))
                put("    uint64_t counts[SL_SCHEMA_MAX_LEVELS];");
            visit_fields(s, s.fields, "    ");
            put("    return 1;");
            put("}");
            put("");
            put("int " + name(s, "visit") + "(const " + s.type + "* host, sl_schema_visit_fn fn, void* user) {");
            put("    return " + name(s, "visit_in") + "(host, (const unsigned char*)host, 0, fn, user);");
            put("}");
            put("");
        }
        put("static void " + name(s, "from_host") + "(void* host, const void* console) {");
        put("    " + function(s, "from") + "((" + s.type + "*)host, console);");
        put("}");
        if (ptrs) {
            put("");
            put("static int " + name(s, "visit_host") + "(const void* host, sl_schema_visit_fn fn, void* user) {");
            put("    return " + name(s, "visit") + "((const " + s.type + "*)host, fn, user);");
            put("}");
        }
        put("");
        put("const sl_schema_type " + name(s, "type") + " = {\"" + s.name + "\", UINT64_C(" + std::to_string(s.size) +
            "), " + std::to_string(console_align(s)) + "u, sizeof(" + s.type + "), " + macro_ + "ALIGNOF(" + s.type +
            "), " + name(s, "from_host") + ", " + (ptrs ? name(s, "visit_host") : "NULL") + "};");
    }

    // Each ptr line's target levels, an array named for its line, each level's `next` the one after it.
    void target_arrays(const Struct& s, const std::vector<Field>& fields) {
        for (const Field& f : fields) {
            for (const Case& c : f.cases)
                target_arrays(s, c.fields);
            target_arrays(s, f.otherwise);
            if (f.targets.empty())
                continue;
            const std::string array = name(s, "targets_" + std::to_string(f.line));
            put("static const sl_schema_target " + array + "[" + std::to_string(f.targets.size()) + "] = {");
            for (size_t i = 0; i < f.targets.size(); ++i) {
                const Target& t = f.targets[i];
                static const char* const kinds[] = {"SL_SCHEMA_TARGET_STRUCT", "SL_SCHEMA_TARGET_SCALAR",
                                                    "SL_SCHEMA_TARGET_STRING", "SL_SCHEMA_TARGET_PTR"};
                static const char* const counts[] = {"SL_SCHEMA_COUNT_CONSTANT", "SL_SCHEMA_COUNT_BY",
                                                     "SL_SCHEMA_COUNT_UNTIL", "SL_SCHEMA_COUNT_EXTENT",
                                                     "SL_SCHEMA_COUNT_CALL"};
                const Until& u = t.until;
                const std::string type =
                    t.kind == TargetKind::structure ? "&" + name(schema_.structs[t.structure], "type") : "NULL";
                const std::string scalar = "SL_SCHEMA_SCALAR_" + upper(t.kind == TargetKind::scalar ? t.name : "u8");
                put("    {" + std::string(kinds[static_cast<size_t>(t.kind)]) + ", " + type + ", " + scalar + ", " +
                    order_name(order_) + ",");
                put("     {" + std::string(counts[static_cast<size_t>(t.count)]) + ", UINT64_C(" +
                    std::to_string(t.count == CountKind::constant ? t.value : 0) + "),");
                put("      {UINT64_C(" + std::to_string(u.offset) + "), " + std::to_string(u.size) + ", " +
                    std::to_string(static_cast<unsigned>(u.order)) + ", " + std::to_string(u.is_signed ? 1 : 0) + ", " +
                    std::to_string(u.is_pointer ? 1 : 0) + ", " + std::to_string(u.shift) + ", " +
                    std::to_string(u.width) + ", UINT64_C(" + hex(u.value) + ")},");
                put("      " + (t.call.empty() ? std::string("NULL") : "\"" + t.call + "\"") + "},");
                put("     " + (i + 1 < f.targets.size() ? "&" + array + "[" + std::to_string(i + 1) + "]" : "NULL") +
                    "},");
            }
            put("};");
            put("");
        }
    }

    // The visitor's lines: each ptr reported, each structure field with a ptr visited at its offset, each union
    // by the case its member chose.
    void visit_fields(const Struct& s, const std::vector<Field>& fields, const std::string& indent) {
        for (const Field& f : fields) {
            if (f.kind == Kind::union_) {
                union_visit(s, f, indent);
            } else if (f.kind == Kind::field && f.type == Type::ptr) {
                visit_ptr(s, f, indent);
            } else if (f.kind == Kind::field && f.type == Type::structure &&
                       has_ptr(schema_.structs[f.structure].fields)) {
                const Struct& sub = schema_.structs[f.structure];
                const Element e = open_loops(f, sub.size, "h->", indent);
                put(e.indent + "if (!" + name(sub, "visit_in") + "(&" + e.member + ", root, at + " + e.offset +
                    ", fn, user))");
                put(e.indent + "    return 0;");
                close_loops(f, indent);
            }
        }
    }

    void visit_ptr(const Struct& s, const Field& f, const std::string& indent) {
        const bool target = !f.targets.empty();
        put(indent + "p.name = \"" + s.name + "." + f.member + "\";");
        put(indent + "p.policy = " + (f.policy == Policy::null ? "SL_SCHEMA_POLICY_NULL" : "SL_SCHEMA_POLICY_OFFSET") +
            ";");
        put(indent + "p.order = " + order_name(order_) + ";");
        put(indent + "p.target = " +
            (target ? "&" + name(s, "targets_" + std::to_string(f.line)) + "[0]" : std::string("NULL")) + ";");
        put(indent + "p.counts = " + (target ? "counts" : "NULL") + ";");
        for (size_t i = 0; i < f.targets.size(); ++i) {
            const Target& t = f.targets[i];
            std::string count = "0";
            if (t.count == CountKind::constant)
                count = "UINT64_C(" + std::to_string(t.value) + ")";
            else if (t.count == CountKind::by)
                count = "(uint64_t)h->" + t.by;
            put(indent + "counts[" + std::to_string(i) + "] = " + count + ";");
        }
        const Element e = open_loops(f, 4, "h->", indent);
        put(e.indent + "p.console_offset = at + " + e.offset + ";");
        put(e.indent + "p.host_offset = (size_t)((const unsigned char*)&" + e.member + " - root);");
        put(e.indent + "if (!fn(user, &p))");
        put(e.indent + "    return 0;");
        close_loops(f, indent);
    }

    // A union's ptrs: those of the case its member chose, or of its else. A value no case names, in a union with
    // no else, copies the union's bytes, and its ptrs are no line's.
    void union_visit(const Struct& s, const Field& u, const std::string& indent) {
        bool any = has_ptr(u.otherwise);
        for (const Case& c : u.cases)
            any = any || has_ptr(c.fields);
        if (!any)
            return;
        if (u.cases.empty()) {
            visit_fields(s, u.otherwise, indent);
            return;
        }
        const std::string type = u.by_signed ? "int64_t" : "uint64_t";
        put(indent + "{");
        put(indent + "    const " + type + " by = (" + type + ")h->" + u.by + ";");
        for (size_t i = 0; i < u.cases.size(); ++i) {
            std::string condition;
            for (const uint64_t value : u.cases[i].values) {
                if (!condition.empty())
                    condition += " || ";
                condition += "by == " + literal(value, u.by_signed);
            }
            put(indent + (i == 0 ? "    if (" : "    } else if (") + condition + ") {");
            visit_fields(s, u.cases[i].fields, indent + "        ");
        }
        if (has_ptr(u.otherwise)) {
            put(indent + "    } else {");
            visit_fields(s, u.otherwise, indent + "        ");
        }
        put(indent + "    }");
        put(indent + "}");
    }

    const Schema& schema_;
    const std::string& prefix_;
    const std::string macro_;
    const bool walks_;         // a ptr names a target: the type descriptions and visitors are written too
    Order order_ = Order::big; // the order of the structure being written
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

// A ptr's targets as a line writes them, after its first `->`: "Item [by count] -> ...", a count of 1 left out.
std::string target_text(const Field& f) {
    std::string out;
    for (const Target& t : f.targets) {
        if (!out.empty())
            out += " -> ";
        out += t.name;
        switch (t.count) {
        case CountKind::constant:
            if (t.value != 1)
                out += " [" + std::to_string(t.value) + "]";
            break;
        case CountKind::by: out += " [by " + t.by + "]"; break;
        case CountKind::until:
            out += " [until " + (t.until.path.empty() ? "" : t.until.path + " ") +
                   "== " + case_value(t.until.value, t.until.is_signed) + "]";
            break;
        case CountKind::extent: out += " [extent]"; break;
        case CountKind::call: out += " [call " + t.call + "]"; break;
        }
    }
    return out;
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
        if (!f.targets.empty())
            out += " target \"" + target_text(f) + "\"";
        out += "\n";
    }
}

} // namespace

std::string describe(const Schema& schema) {
    std::string out;
    for (const Struct& s : schema.structs) {
        out += "struct " + s.name + " line " + std::to_string(s.line) + " size " + std::to_string(s.size) + " type \"" +
               s.type + "\"" + (s.same ? " same" : "") + (s.order == Order::little ? " order le" : "") +
               (s.align ? " align " + std::to_string(s.align) : "") + "\n";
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
