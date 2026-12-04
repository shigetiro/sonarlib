// SPDX-License-Identifier: GPL-3.0-or-later
// sl-seam-audit's reader, scanner and report (audit.hpp).
#include "audit.hpp"

#include "runtime/toml.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

namespace sonar::seam_audit {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view usage_text =
    "usage: sl-seam-audit --policy POLICY --commands COMPILE_COMMANDS --root DIR\n"
    "\n"
    "Scans each translation unit COMPILE_COMMANDS names under DIR, and each source\n"
    "file a unit includes, for the names and includes of POLICY's categories, and\n"
    "reports the files POLICY does not list, the calls in files it lists as types,\n"
    "its entries other than sdk and glue that no file uses any more, and each\n"
    "category's counts. Exits 0 when nothing is unlisted, called or stale, 1\n"
    "otherwise, 2 on wrong arguments or an input it cannot read or parse.\n";

// Where an input failed: its file, its line (0 for the whole file) and why.
struct Failure {
    std::string file;
    uint32_t line = 0;
    std::string message;
};

bool read_text(const std::string& path, std::string& out) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    char buffer[65536];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0)
        out.append(buffer, got);
    const bool ok = std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}

// A blank-separated list's words.
std::vector<std::string> words(std::string_view text) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t'))
            ++i;
        const size_t start = i;
        while (i < text.size() && text[i] != ' ' && text[i] != '\t')
            ++i;
        if (i > start)
            out.emplace_back(text.substr(start, i - start));
    }
    return out;
}

// The same path, or one under a prefix that ends in '/'.
bool holds(std::string_view prefix, std::string_view path) {
    if (!prefix.empty() && prefix.back() == '/')
        return path.size() > prefix.size() && path.substr(0, prefix.size()) == prefix;
    return path == prefix;
}

// ---- compile_commands.json ----

struct Command {
    std::string directory, file, command;
    std::vector<std::string> arguments;
    bool has_directory = false, has_file = false, has_command = false, has_arguments = false;
    uint32_t line = 0;
};

// A JSON reader for what compile_commands.json holds: objects, arrays and strings with their escapes. Numbers, true,
// false and null are skipped. Captures each top-level entry's "directory", "file", "command" and the strings of
// "arguments".
class Json {
  public:
    Json(std::string_view text, std::vector<Command>& out) : text_(text), out_(out) {}

    // False with line and message set at the first error.
    bool parse(uint32_t& line, std::string& message) {
        skip_blanks();
        if (peek() != '[')
            return fail(line, message, "expected an array of entries");
        const bool ok = value(0, nullptr, nullptr);
        if (ok) {
            skip_blanks();
            if (pos_ < text_.size())
                error_ = "text after the array";
        }
        if (!error_.empty())
            return fail(line, message, error_);
        return true;
    }

  private:
    static constexpr int max_depth = 256;

    bool fail(uint32_t& line, std::string& message, std::string_view what) {
        line = line_;
        message = what;
        return false;
    }
    bool error(const char* what) {
        if (error_.empty())
            error_ = what;
        return false;
    }
    char peek() const { return pos_ < text_.size() ? text_[pos_] : '\0'; }
    void skip_blanks() {
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (c == '\n')
                ++line_;
            else if (c != ' ' && c != '\t' && c != '\r')
                return;
            ++pos_;
        }
    }

    static int hex(char c) {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    }
    bool hex4(uint32_t& out) {
        if (text_.size() - pos_ < 4)
            return error("a \\u escape needs four hex digits");
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const int digit = hex(text_[pos_++]);
            if (digit < 0)
                return error("a \\u escape needs four hex digits");
            out = out << 4 | static_cast<uint32_t>(digit);
        }
        return true;
    }
    static void append_utf8(std::string& out, uint32_t c) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | c >> 6);
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | c >> 12);
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | c >> 18);
            out += static_cast<char>(0x80 | (c >> 12 & 0x3F));
            out += static_cast<char>(0x80 | (c >> 6 & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }

    // At the opening quote.
    bool string(std::string& out) {
        ++pos_;
        while (true) {
            if (pos_ >= text_.size())
                return error("unterminated string");
            const char c = text_[pos_++];
            if (c == '"')
                return true;
            if (static_cast<unsigned char>(c) < 0x20)
                return error("a control character in a string");
            if (c != '\\') {
                out += c;
                continue;
            }
            if (pos_ >= text_.size())
                return error("unterminated string");
            const char e = text_[pos_++];
            switch (e) {
            case '"':
            case '\\':
            case '/': out += e; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                uint32_t c1 = 0;
                if (!hex4(c1))
                    return false;
                if (c1 >= 0xD800 && c1 < 0xDC00) {
                    uint32_t c2 = 0;
                    if (text_.substr(pos_, 2) != "\\u")
                        return error("a high surrogate without its low one");
                    pos_ += 2;
                    if (!hex4(c2))
                        return false;
                    if (c2 < 0xDC00 || c2 >= 0xE000)
                        return error("a high surrogate without its low one");
                    c1 = 0x10000 + ((c1 - 0xD800) << 10) + (c2 - 0xDC00);
                } else if (c1 >= 0xDC00 && c1 < 0xE000) {
                    return error("a low surrogate without its high one");
                }
                append_utf8(out, c1);
                break;
            }
            default: return error("an unknown escape in a string");
            }
        }
    }

    // true, false, null or a number: skipped.
    bool scalar() {
        const size_t start = pos_;
        while (pos_ < text_.size()) {
            const char c = text_[pos_];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '+' || c == '-' ||
                  c == '.'))
                break;
            ++pos_;
        }
        const std::string_view token = text_.substr(start, pos_ - start);
        if (token == "true" || token == "false" || token == "null")
            return true;
        if (!token.empty() && (token[0] == '-' || (token[0] >= '0' && token[0] <= '9')))
            return true;
        return error("expected a value");
    }

    // A value. depth 1 is an entry; key names the member of an entry being read, into entry.
    bool value(int depth, Command* entry, const std::string* key) {
        if (depth > max_depth)
            return error("nested too deeply");
        skip_blanks();
        const char c = peek();
        if (c == '"') {
            std::string text;
            if (!string(text))
                return false;
            if (entry && key && *key == "directory") {
                entry->directory = std::move(text);
                entry->has_directory = true;
            } else if (entry && key && *key == "file") {
                entry->file = std::move(text);
                entry->has_file = true;
            } else if (entry && key && *key == "command") {
                entry->command = std::move(text);
                entry->has_command = true;
            }
            return true;
        }
        if (c == '[') {
            const bool arguments = entry && key && *key == "arguments";
            if (arguments)
                entry->has_arguments = true;
            ++pos_;
            skip_blanks();
            if (peek() == ']') {
                ++pos_;
                return true;
            }
            while (true) {
                if (depth == 0) {
                    skip_blanks();
                    if (peek() != '{')
                        return error("an entry is not an object");
                    Command command;
                    command.line = line_;
                    if (!value(1, &command, nullptr))
                        return false;
                    out_.push_back(std::move(command));
                } else if (arguments && (skip_blanks(), peek() == '"')) {
                    std::string argument;
                    if (!string(argument))
                        return false;
                    entry->arguments.push_back(std::move(argument));
                } else if (!value(depth + 1, nullptr, nullptr)) {
                    return false;
                }
                skip_blanks();
                if (peek() == ',') {
                    ++pos_;
                    continue;
                }
                if (peek() == ']') {
                    ++pos_;
                    return true;
                }
                return error("expected ',' or ']'");
            }
        }
        if (c == '{') {
            ++pos_;
            skip_blanks();
            if (peek() == '}') {
                ++pos_;
                return true;
            }
            while (true) {
                skip_blanks();
                if (peek() != '"')
                    return error("expected a member's name");
                std::string name;
                if (!string(name))
                    return false;
                skip_blanks();
                if (peek() != ':')
                    return error("expected ':'");
                ++pos_;
                if (!value(depth + 1, depth == 1 ? entry : nullptr, depth == 1 ? &name : nullptr))
                    return false;
                skip_blanks();
                if (peek() == ',') {
                    ++pos_;
                    continue;
                }
                if (peek() == '}') {
                    ++pos_;
                    return true;
                }
                return error("expected ',' or '}'");
            }
        }
        if (c == '\0')
            return error("unexpected end of the file");
        return scalar();
    }

    std::string_view text_;
    std::vector<Command>& out_;
    size_t pos_ = 0;
    uint32_t line_ = 1;
    std::string error_;
};

// ---- the policy ----

// transitional: a seam file still on the SDK; list: a file whose calls build display lists that a kit decodes, its
// calls counted apart; reference: a file built only into a reference program, which a test draws the original
// through; types: a file that names the category's types or data, or includes its headers, and
// calls nothing; unsupported: a file the port builds but never runs; sdk: the SDK's own units; glue: the port's.
enum class Kind : uint8_t { transitional, list, reference, types, unsupported, sdk, glue };

struct Category {
    std::string name;
    std::vector<std::string> prefixes, headers;
    uint32_t line = 0;
};

struct FileEntry {
    std::string name, path, category, note;
    Kind kind = Kind::transitional;
    bool has_path = false, has_category = false, has_kind = false;
    uint32_t line = 0;
};

struct Policy {
    std::vector<Category> categories;
    std::vector<FileEntry> files;
};

template <typename T>
T& named(std::vector<T>& list, std::string_view name, uint32_t line) {
    for (T& item : list)
        if (item.name == name)
            return item;
    list.emplace_back();
    list.back().name = std::string(name);
    list.back().line = line;
    return list.back();
}

bool read_policy(const std::string& path, Policy& policy, Failure& failure) {
    failure.file = path;
    std::string text;
    if (!read_text(path, text)) {
        failure.message = "cannot read the file";
        return false;
    }
    Vector<toml::Entry> entries;
    toml::Error error;
    if (!toml::parse(text, entries, error)) {
        failure.line = error.line;
        failure.message = error.message;
        return false;
    }
    for (const toml::Entry& entry : entries) {
        failure.line = entry.line;
        const std::string_view key = entry.key.view();
        // table.name.field
        const size_t dot1 = key.find('.'), dot2 = dot1 == std::string_view::npos ? dot1 : key.find('.', dot1 + 1);
        const bool shaped = dot2 != std::string_view::npos && key.find('.', dot2 + 1) == std::string_view::npos;
        const std::string_view table = shaped ? key.substr(0, dot1) : std::string_view{};
        const std::string_view name = shaped ? key.substr(dot1 + 1, dot2 - dot1 - 1) : std::string_view{};
        const std::string_view field = shaped ? key.substr(dot2 + 1) : std::string_view{};
        const bool category_key = table == "category" && (field == "names" || field == "headers");
        const bool file_key =
            table == "file" && (field == "path" || field == "category" || field == "kind" || field == "note");
        if (!category_key && !file_key) {
            failure.message = "unknown key " + std::string(key);
            return false;
        }
        if (entry.type != toml::Type::string) {
            failure.message = std::string(key) + " is not a string";
            return false;
        }
        const std::string_view value = entry.string.view();
        if (category_key) {
            Category& category = named(policy.categories, name, entry.line);
            (field == "names" ? category.prefixes : category.headers) = words(value);
            continue;
        }
        FileEntry& file = named(policy.files, name, entry.line);
        if (field == "path") {
            file.path = std::string(value);
            file.has_path = !value.empty();
        } else if (field == "category") {
            file.category = std::string(value);
            file.has_category = true;
        } else if (field == "note") {
            file.note = std::string(value);
        } else {
            if (value == "transitional")
                file.kind = Kind::transitional;
            else if (value == "list")
                file.kind = Kind::list;
            else if (value == "reference")
                file.kind = Kind::reference;
            else if (value == "types")
                file.kind = Kind::types;
            else if (value == "unsupported")
                file.kind = Kind::unsupported;
            else if (value == "sdk")
                file.kind = Kind::sdk;
            else if (value == "glue")
                file.kind = Kind::glue;
            else {
                failure.message = "unknown kind " + std::string(value);
                return false;
            }
            file.has_kind = true;
        }
    }
    for (size_t i = 0; i < policy.files.size(); ++i) {
        const FileEntry& file = policy.files[i];
        failure.line = file.line;
        if (!file.has_path || !file.has_category || !file.has_kind) {
            failure.message = "file." + file.name + " needs a path, a category and a kind";
            return false;
        }
        const bool known = std::any_of(policy.categories.begin(), policy.categories.end(),
                                       [&](const Category& c) { return c.name == file.category; });
        if (!known) {
            failure.message =
                "file." + file.name + "'s category " + file.category + " has no [category." + file.category + "] table";
            return false;
        }
        for (size_t j = 0; j < i; ++j)
            if (policy.files[j].path == file.path && policy.files[j].category == file.category) {
                failure.message = "file." + file.name + "'s path is file." + policy.files[j].name + "'s";
                return false;
            }
    }
    return true;
}

// ---- the scan ----

bool identifier_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool identifier_char(char c) { return identifier_start(c) || (c >= '0' && c <= '9'); }

// The keywords after which a name and '(' is a call, as an expression starts there. After any other name, such as a
// type's (`void GXInit(`), it is a declaration or a definition.
bool starts_expression(std::string_view word) {
    static constexpr std::string_view keywords[] = {
        "return", "else",   "do",     "case",  "throw",  "sizeof",   "alignof",  "_Alignof", "decltype",
        "typeid", "new",    "delete", "and",   "or",     "not",      "xor",      "bitand",   "bitor",
        "compl",  "not_eq", "and_eq", "or_eq", "xor_eq", "co_await", "co_yield", "co_return"};
    return std::find(std::begin(keywords), std::end(keywords), word) != std::end(keywords);
}

bool blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

// What a translation unit's own text holds of a category.
struct Use {
    bool used = false;
    uint32_t first_line = 0;
    std::string first; // the first name or header
    uint32_t calls = 0;
    uint32_t first_call_line = 0;
    std::string first_call; // the first call's name
};

// Walks text's identifiers outside comments and literals, and its #include paths. name(identifier, line, call)
// and include(path, line, quoted), in the text's order. A call is a name, then '(', after anything but a name that
// does not start an expression (starts_expression): `GXEnd()` and `return GXEnd()` call, `void GXEnd(void);` does not,
// nor does a macro's name in its #define.
template <typename Name, typename Include>
void scan(std::string_view text, Name&& name, Include&& include) {
    size_t i = 0;
    uint32_t line = 1;
    bool line_start = true;
    // The name just before, or empty when the token before was not a name.
    std::string_view previous;
    const size_t n = text.size();
    // The end of a comment starting at j, or j when none starts there; counts lines when count is set.
    const auto comment_end = [&](size_t j, uint32_t* count) {
        if (j + 1 >= n || text[j] != '/')
            return j;
        if (text[j + 1] == '/') {
            while (j < n && text[j] != '\n')
                ++j;
            return j;
        }
        if (text[j + 1] != '*')
            return j;
        j += 2;
        while (j < n && !(text[j] == '*' && j + 1 < n && text[j + 1] == '/')) {
            if (count && text[j] == '\n')
                ++*count;
            ++j;
        }
        return j < n ? j + 2 : n;
    };
    // Skips a quoted literal starting at i, to its closing quote or the end of its line.
    const auto skip_quoted = [&](char quote) {
        ++i;
        while (i < n && text[i] != quote && text[i] != '\n') {
            if (text[i] == '\\' && i + 1 < n) {
                if (text[i + 1] == '\n')
                    ++line;
                ++i;
            }
            ++i;
        }
        if (i < n && text[i] == quote)
            ++i;
    };
    while (i < n) {
        const char c = text[i];
        if (c == '\n') {
            ++line;
            line_start = true;
            ++i;
            continue;
        }
        if (blank(c)) {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < n && (text[i + 1] == '/' || text[i + 1] == '*')) {
            i = comment_end(i, &line);
            continue;
        }
        const bool at_line_start = line_start;
        line_start = false;
        if (c == '#' && at_line_start) {
            ++i;
            while (i < n && (text[i] == ' ' || text[i] == '\t'))
                ++i;
            size_t end = i;
            while (end < n && identifier_char(text[end]))
                ++end;
            const std::string_view directive = text.substr(i, end - i);
            i = end;
            previous = {};
            if (directive == "define") {
                // The macro's name is defined, not called, and its body starts as a statement would.
                while (i < n && (text[i] == ' ' || text[i] == '\t'))
                    ++i;
                end = i;
                while (end < n && identifier_char(text[end]))
                    ++end;
                if (end > i)
                    name(text.substr(i, end - i), line, false);
                i = end;
                continue;
            }
            if (directive != "include")
                continue;
            while (i < n && (text[i] == ' ' || text[i] == '\t'))
                ++i;
            if (i < n && (text[i] == '<' || text[i] == '"')) {
                const char close = text[i] == '<' ? '>' : '"';
                end = i + 1;
                while (end < n && text[end] != close && text[end] != '\n')
                    ++end;
                if (end < n && text[end] == close) {
                    include(text.substr(i + 1, end - i - 1), line, close == '"');
                    i = end + 1;
                }
            }
            continue;
        }
        if (c == '"' || c == '\'') {
            skip_quoted(c);
            previous = {};
            continue;
        }
        if (identifier_start(c)) {
            size_t end = i;
            while (end < n && identifier_char(text[end]))
                ++end;
            const std::string_view word = text.substr(i, end - i);
            // A raw string: R, LR, uR, UR or u8R before its quote.
            if (end < n && text[end] == '"' &&
                (word == "R" || word == "LR" || word == "uR" || word == "UR" || word == "u8R")) {
                size_t open = end + 1;
                while (open < n && text[open] != '(' && text[open] != '\n')
                    ++open;
                if (open < n && text[open] == '(') {
                    std::string close = ")";
                    close.append(text.substr(end + 1, open - end - 1));
                    close += '"';
                    const size_t found = text.find(close, open + 1);
                    const size_t stop = found == std::string_view::npos ? n : found + close.size();
                    for (size_t k = open; k < stop; ++k)
                        line += text[k] == '\n' ? 1u : 0u;
                    i = stop;
                    previous = {};
                    continue;
                }
            }
            // A call: the name, then blanks (and comments), then '(', after no name or one that starts an expression.
            size_t next = end;
            while (next < n) {
                if (blank(text[next])) {
                    ++next;
                    continue;
                }
                const size_t after = comment_end(next, nullptr);
                if (after == next)
                    break;
                next = after;
            }
            name(word, line, next < n && text[next] == '(' && (previous.empty() || starts_expression(previous)));
            previous = word;
            i = end;
            continue;
        }
        if ((c >= '0' && c <= '9') || (c == '.' && i + 1 < n && text[i + 1] >= '0' && text[i + 1] <= '9')) {
            // A preprocessing number, its digit separators included.
            ++i;
            while (i < n) {
                const char d = text[i];
                if ((d == '+' || d == '-') &&
                    (text[i - 1] == 'e' || text[i - 1] == 'E' || text[i - 1] == 'p' || text[i - 1] == 'P'))
                    ++i;
                else if (identifier_char(d) || d == '.')
                    ++i;
                else if (d == '\'' && i + 1 < n && identifier_char(text[i + 1]))
                    i += 2;
                else
                    break;
            }
            previous = {};
            continue;
        }
        previous = {};
        ++i;
    }
}

bool is_name(const Category& category, std::string_view word) {
    for (const std::string& prefix : category.prefixes) {
        if (word.size() <= prefix.size() || word.substr(0, prefix.size()) != prefix)
            continue;
        const char next = word[prefix.size()];
        if ((next >= 'A' && next <= 'Z') || (next >= '0' && next <= '9'))
            return true;
    }
    return false;
}

bool is_header(const Category& category, std::string_view path) {
    return std::any_of(category.headers.begin(), category.headers.end(),
                       [&](const std::string& header) { return holds(header, path); });
}

// ---- included sources ----

// A command line's words: split at blanks, with a double-quoted run kept in one word and its quotes dropped.
std::vector<std::string> command_words(std::string_view command) {
    std::vector<std::string> out;
    std::string word;
    bool in_word = false, quoted = false;
    for (const char c : command) {
        if (c == '"') {
            quoted = !quoted;
            in_word = true;
        } else if (!quoted && blank(c)) {
            if (in_word)
                out.push_back(std::move(word));
            word.clear();
            in_word = false;
        } else {
            word += c;
            in_word = true;
        }
    }
    if (in_word)
        out.push_back(std::move(word));
    return out;
}

// The directories a quoted include searches after the including file's own, as the compiler does: the command's
// -iquote directories, then its -I directories, each in their order and relative to the command's directory.
std::vector<fs::path> include_dirs(const Command& command) {
    const std::vector<std::string> args = command.has_arguments ? command.arguments : command_words(command.command);
    std::vector<fs::path> quote, angle;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        std::vector<fs::path>* list = nullptr;
        std::string_view dir;
        if (arg.starts_with("-iquote")) {
            list = &quote;
            dir = arg.substr(7);
        } else if (arg.starts_with("-I")) {
            list = &angle;
            dir = arg.substr(2);
        } else {
            continue;
        }
        if (dir.empty()) {
            if (i + 1 >= args.size())
                continue;
            dir = args[++i];
        }
        fs::path path(dir);
        if (path.is_relative())
            path = fs::path(command.directory) / path;
        list->push_back(std::move(path));
    }
    quote.insert(quote.end(), angle.begin(), angle.end());
    return quote;
}

// A source the audit follows into: not a header by its extension.
bool followed(std::string_view path) {
    const size_t slash = path.find_last_of('/');
    const size_t dot = path.find_last_of('.');
    if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        return true;
    const std::string_view extension = path.substr(dot);
    return extension != ".h" && extension != ".hh" && extension != ".hpp" && extension != ".hxx" && extension != ".inl";
}

// ---- the audit ----

// A file the audit scans: a translation unit, or a source one includes.
struct Unit {
    std::string path;      // from the root, '/'-separated
    std::string host_path; // to read
    size_t dirs = 0;       // the include directories of the command that reached it
};

int fail(std::string& err, const Failure& failure) {
    err += "sl-seam-audit: " + failure.file;
    if (failure.line)
        err += ":" + std::to_string(failure.line);
    err += ": " + failure.message + "\n";
    return 2;
}

} // namespace

std::string_view usage() { return usage_text; }

int run(int argc, const char* const* argv, std::string& out, std::string& err) {
    std::string policy_path, commands_path, root_arg;
    bool have_policy = false, have_commands = false, have_root = false;
    for (int i = 0; i < argc; ++i) {
        const std::string_view arg = argv[i] ? argv[i] : "";
        std::string* target = nullptr;
        bool* have = nullptr;
        if (arg == "--policy") {
            target = &policy_path;
            have = &have_policy;
        } else if (arg == "--commands") {
            target = &commands_path;
            have = &have_commands;
        } else if (arg == "--root") {
            target = &root_arg;
            have = &have_root;
        }
        if (!target || *have || i + 1 >= argc || !argv[i + 1]) {
            err += usage_text;
            return 2;
        }
        *target = argv[++i];
        *have = true;
    }
    if (!have_policy || !have_commands || !have_root) {
        err += usage_text;
        return 2;
    }

    Policy policy;
    Failure failure;
    if (!read_policy(policy_path, policy, failure))
        return fail(err, failure);

    std::string json;
    if (!read_text(commands_path, json))
        return fail(err, {commands_path, 0, "cannot read the file"});
    std::vector<Command> commands;
    Json reader(json, commands);
    if (!reader.parse(failure.line, failure.message)) {
        failure.file = commands_path;
        return fail(err, failure);
    }

    std::error_code ec;
    const fs::path root = fs::absolute(fs::path(root_arg), ec).lexically_normal();
    if (ec)
        return fail(err, {root_arg, 0, "cannot resolve the directory"});

    // The translation units, each once, then the sources they include as they are found; sorted by path below.
    std::vector<Unit> units;
    std::vector<std::vector<fs::path>> dirs;
    std::unordered_set<std::string> seen, skipped_includes;
    uint32_t skipped = 0;
    // The path from the root, or empty for a file outside it.
    const auto under_root = [&](const fs::path& file) {
        const fs::path relative = file.lexically_relative(root);
        std::string rel = relative.generic_string();
        if (relative.empty() || rel == "." || rel.starts_with("..") || relative.is_absolute())
            rel.clear();
        return rel;
    };
    for (const Command& command : commands) {
        if (!command.has_file || command.file.empty())
            return fail(err, {commands_path, command.line, "an entry has no file"});
        fs::path file(command.file);
        if (file.is_relative()) {
            if (!command.has_directory)
                return fail(err, {commands_path, command.line, "a relative file with no directory"});
            file = fs::path(command.directory) / file;
        }
        file = fs::absolute(file, ec).lexically_normal();
        if (ec)
            return fail(err, {commands_path, command.line, "cannot resolve " + command.file});
        if (!seen.insert(file.string()).second)
            continue;
        const std::string rel = under_root(file);
        if (rel.empty()) {
            ++skipped;
            continue;
        }
        dirs.push_back(include_dirs(command));
        units.push_back({rel, file.string(), dirs.size() - 1});
    }

    // Each file's uses, by category. A quoted include of a source is resolved as the compiler would and scanned as
    // a file of its own, once; one that resolves nowhere, or outside the root, counts in skipped.
    const size_t category_count = policy.categories.size();
    std::vector<std::vector<Use>> uses;
    for (size_t u = 0; u < units.size(); ++u) {
        std::string text;
        if (!read_text(units[u].host_path, text))
            return fail(err, {units[u].host_path, 0, "cannot read the file"});
        uses.emplace_back(category_count);
        std::vector<Use>& use = uses.back();
        const fs::path here = fs::path(units[u].host_path).parent_path();
        const size_t unit_dirs = units[u].dirs;
        std::vector<std::string> includes;
        const auto note = [&](Use& to, std::string_view what, uint32_t line) {
            if (!to.used) {
                to.used = true;
                to.first_line = line;
                to.first = std::string(what);
            }
        };
        scan(
            text,
            [&](std::string_view word, uint32_t line, bool call) {
                for (size_t k = 0; k < category_count; ++k)
                    if (is_name(policy.categories[k], word)) {
                        note(use[k], word, line);
                        if (call && use[k].calls++ == 0) {
                            use[k].first_call_line = line;
                            use[k].first_call = std::string(word);
                        }
                    }
            },
            [&](std::string_view path, uint32_t line, bool quoted) {
                for (size_t k = 0; k < category_count; ++k)
                    if (is_header(policy.categories[k], path))
                        note(use[k], path, line);
                if (quoted && followed(path))
                    includes.emplace_back(path);
            });
        for (const std::string& include : includes) {
            fs::path found;
            if (fs::path(include).is_absolute()) {
                if (fs::is_regular_file(include, ec))
                    found = include;
            } else {
                std::vector<fs::path> search{here};
                search.insert(search.end(), dirs[unit_dirs].begin(), dirs[unit_dirs].end());
                for (const fs::path& dir : search) {
                    const fs::path candidate = fs::absolute(dir / include, ec).lexically_normal();
                    if (!ec && fs::is_regular_file(candidate, ec)) {
                        found = candidate;
                        break;
                    }
                }
            }
            if (found.empty()) {
                // Unresolved: counted once by the directory it was looked for from and its spelling.
                if (skipped_includes.insert(here.string() + '\n' + include).second)
                    ++skipped;
                continue;
            }
            found = found.lexically_normal();
            if (!seen.insert(found.string()).second)
                continue;
            const std::string rel = under_root(found);
            if (rel.empty()) {
                ++skipped;
                continue;
            }
            units.push_back({rel, found.string(), unit_dirs});
        }
    }
    // In path order, with each file's uses.
    std::vector<size_t> order(units.size());
    for (size_t u = 0; u < order.size(); ++u)
        order[u] = u;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return units[a].path < units[b].path; });
    {
        std::vector<Unit> sorted_units;
        std::vector<std::vector<Use>> sorted_uses;
        for (const size_t u : order) {
            sorted_units.push_back(std::move(units[u]));
            sorted_uses.push_back(std::move(uses[u]));
        }
        units = std::move(sorted_units);
        uses = std::move(sorted_uses);
    }

    // Each unit's entry for each category: the longest path that holds it.
    const auto entry_of = [&](const std::string& path, const std::string& category) -> const FileEntry* {
        const FileEntry* best = nullptr;
        for (const FileEntry& file : policy.files)
            if (file.category == category && holds(file.path, path) && (!best || file.path.size() > best->path.size()))
                best = &file;
        return best;
    };

    struct Counts {
        uint32_t transitional = 0, calls = 0, list = 0, reference = 0, types = 0, unsupported = 0, sdk = 0, glue = 0,
                 unlisted = 0, called = 0, stale = 0;
    };
    std::vector<Counts> counts(category_count);
    std::vector<bool> entry_used(policy.files.size(), false);
    for (size_t u = 0; u < units.size(); ++u) {
        for (size_t k = 0; k < category_count; ++k) {
            const Use& use = uses[u][k];
            if (!use.used)
                continue;
            const FileEntry* entry = entry_of(units[u].path, policy.categories[k].name);
            Counts& c = counts[k];
            if (!entry) {
                ++c.unlisted;
                out += "unlisted " + units[u].path + ":" + std::to_string(use.first_line) + " " + use.first + "\n";
                continue;
            }
            entry_used[static_cast<size_t>(entry - policy.files.data())] = true;
            switch (entry->kind) {
            case Kind::transitional:
                ++c.transitional;
                c.calls += use.calls;
                break;
            case Kind::list: ++c.list; break;
            case Kind::reference: ++c.reference; break;
            case Kind::types:
                ++c.types;
                if (use.calls != 0) {
                    ++c.called;
                    out += "called " + units[u].path + ":" + std::to_string(use.first_call_line) + " " +
                           use.first_call + "\n";
                }
                break;
            case Kind::unsupported: ++c.unsupported; break;
            case Kind::sdk: ++c.sdk; break;
            case Kind::glue: ++c.glue; break;
            }
        }
    }
    bool clean = true;
    for (size_t f = 0; f < policy.files.size(); ++f) {
        const FileEntry& file = policy.files[f];
        if (file.kind == Kind::sdk || file.kind == Kind::glue || entry_used[f])
            continue;
        for (size_t k = 0; k < category_count; ++k)
            if (policy.categories[k].name == file.category)
                ++counts[k].stale;
        out += "stale " + file.name + " " + file.path + "\n";
    }
    for (size_t k = 0; k < category_count; ++k) {
        const Counts& c = counts[k];
        clean = clean && c.unlisted == 0 && c.called == 0 && c.stale == 0;
        out += "seam " + policy.categories[k].name + " transitional " + std::to_string(c.transitional) + " calls " +
               std::to_string(c.calls) + " list " + std::to_string(c.list) + " reference " +
               std::to_string(c.reference) + " types " + std::to_string(c.types) + " unsupported " +
               std::to_string(c.unsupported) + " sdk " + std::to_string(c.sdk) + " glue " + std::to_string(c.glue) +
               " unlisted " + std::to_string(c.unlisted) + " called " + std::to_string(c.called) + " stale " +
               std::to_string(c.stale) + " skipped " + std::to_string(skipped) + "\n";
    }
    return clean ? 0 : 1;
}

} // namespace sonar::seam_audit
