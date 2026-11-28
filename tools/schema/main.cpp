// SPDX-License-Identifier: GPL-3.0-or-later
// sl-schema: a schema, the console layout of a game's structures, into C converters to and from the port's own
// structures. cmake/SonarTools.cmake's sonar_add_schema runs it in a port's build.
#include "schema.hpp"
#include "tool_options.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr std::string_view usage_text =
    "usage: sl-schema SCHEMA -o SOURCE -H HEADER --prefix PREFIX [--include HEADER]...\n"
    "       sl-schema --describe SCHEMA [-o FILE]\n"
    "\n"
    "Writes C converters for each structure in SCHEMA: PREFIX_<Name>_from_console,\n"
    "PREFIX_<Name>_to_console and PREFIX_<Name>_update_console in SOURCE, declared in HEADER, which\n"
    "includes each --include header for the port's structures. SOURCE includes HEADER by its file name.\n"
    "Exits 1 with the line of the first error in SCHEMA, writing nothing.\n"
    "\n"
    "--describe writes SCHEMA as the parser read it, to FILE or the standard output, for\n"
    "tools/schema/dwarf_check.py. Each structure is a line, then one line for each of its lines,\n"
    "indented four spaces, a case's lines four more than the case. Numbers are decimal, LINE is the\n"
    "schema's line, offsets are from the structure's start, and a field's size is its element's:\n"
    "  struct NAME line LINE size SIZE type \"CTYPE\"[ same][ order le]\n"
    "  LINE field PATH at OFFSET size SIZE TYPE[ counts COUNT[,COUNT]...][ policy offset|null|bytes]\n"
    "      [ target \"TARGET\"]\n"
    "  LINE bits CONTAINER at OFFSET size SIZE MEMBER:WIDTH[s]...\n"
    "  LINE union PATH at OFFSET size SIZE by PATH\n"
    "  LINE case VALUE[,VALUE]...\n"
    "  LINE else\n"
    "TYPE is a builtin or a structure's NAME. Bits members run from the most significant bit, and s marks\n"
    "a signed one. Case values are signed when the union's by is. A field's TARGET is its ptr's targets\n"
    "as the line writes them after its first ->, a count of 1 left out and an until value in decimal.\n"
    "\n"
    "When a ptr names a target, HEADER also includes sonar/import_walk.h and declares PREFIX_<Name>_type\n"
    "for each structure, and PREFIX_<Name>_visit for each structure that holds a ptr, for sl_schema_walk.\n";

void usage() { std::fwrite(usage_text.data(), 1, usage_text.size(), stderr); }

bool read_text(const char* path, std::string& out) {
    std::FILE* file = std::fopen(path, "rb");
    if (!file)
        return false;
    char buffer[4096];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0)
        out.append(buffer, got);
    const bool ok = std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}

bool write_text(const char* path, const std::string& text) {
    std::FILE* file = std::fopen(path, "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    ok = std::fclose(file) == 0 && ok;
    return ok;
}

// A path's last component.
std::string file_name(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// sl-schema --describe: the description to `output`, or the standard output without one.
int describe(const char* input, const char* output) {
    std::string text;
    if (!read_text(input, text)) {
        std::fprintf(stderr, "sl-schema: cannot read %s\n", input);
        return 2;
    }
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    if (!sonar::schema::parse(text, schema, error)) {
        std::fprintf(stderr, "%s:%d: %s\n", input, error.line, error.message.c_str());
        return 1;
    }
    const std::string description = sonar::schema::describe(schema);
    if (output ? !write_text(output, description)
               : std::fwrite(description.data(), 1, description.size(), stdout) != description.size()) {
        std::fprintf(stderr, "sl-schema: cannot write %s\n", output ? output : "the standard output");
        return 2;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (const int status = sonar::tools::answer_standard_options(argc, argv, "sl-schema", usage_text); status >= 0)
        return status;
    bool describing = false;
    const char* input = nullptr;
    const char* source = nullptr;
    const char* header = nullptr;
    std::string prefix;
    std::vector<std::string> includes;
    for (int i = 1; i < argc; ++i) {
        const bool value = i + 1 < argc;
        if (std::strcmp(argv[i], "-o") == 0 && value)
            source = argv[++i];
        else if (std::strcmp(argv[i], "-H") == 0 && value)
            header = argv[++i];
        else if (std::strcmp(argv[i], "--prefix") == 0 && value)
            prefix = argv[++i];
        else if (std::strcmp(argv[i], "--include") == 0 && value)
            includes.emplace_back(argv[++i]);
        else if (std::strcmp(argv[i], "--describe") == 0)
            describing = true;
        else if (argv[i][0] != '-' && !input)
            input = argv[i];
        else {
            usage();
            return 2;
        }
    }
    if (describing) {
        if (!input || header || !prefix.empty() || !includes.empty()) {
            usage();
            return 2;
        }
        return describe(input, source);
    }
    if (!input || !source || !header || !sonar::schema::valid_identifier(prefix)) {
        usage();
        return 2;
    }

    std::string text;
    if (!read_text(input, text)) {
        std::fprintf(stderr, "sl-schema: cannot read %s\n", input);
        return 2;
    }
    sonar::schema::Schema schema;
    sonar::schema::Error error;
    if (!sonar::schema::parse(text, schema, error)) {
        std::fprintf(stderr, "%s:%d: %s\n", input, error.line, error.message.c_str());
        return 1;
    }
    const sonar::schema::Output output = sonar::schema::generate(schema, prefix, file_name(header), includes);
    if (!write_text(header, output.header) || !write_text(source, output.source)) {
        std::fprintf(stderr, "sl-schema: cannot write %s or %s\n", header, source);
        return 2;
    }
    return 0;
}
