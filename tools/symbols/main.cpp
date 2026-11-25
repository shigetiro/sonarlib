// SPDX-License-Identifier: GPL-3.0-or-later
// sl-symbols: writes a build's symbol manifest, which sl-dump-compare reads state dumps with (dump.h).
#include "dump/symbols.hpp"
#include "tool_io.hpp"

#include <cstdio>
#include <cstring>

using namespace sonar;
using namespace sonar::dump;

namespace {

constexpr uint32_t max_patterns = 256;

void usage() {
    std::fputs("usage: sl-symbols [--include PATTERN]... [--exclude PATTERN]... [--all] [--list] -o OUTPUT EXECUTABLE\n"
               "\n"
               "Writes the executable's symbols, and which variables state dumps compare, to OUTPUT.\n"
               "By default every object in the image's writable data is compared except those of the C and\n"
               "C++ runtimes, the sanitizers and sonarlib. Patterns use * and ? and match a symbol's name or\n"
               "its demangled name. A pattern with a ':' also matches a file-local variable as FILE:NAME,\n"
               "FILE being the source file the symbol table names: main.c:* matches every file-local variable\n"
               "of main.c. A global has no file. When more than one object's source has the file name a\n"
               "pattern matches by, a warning names it, as the pattern matches the variables of each, and the\n"
               "manifest is still written.\n"
               "\n"
               "  --include PATTERN  compare only variables matching one of these\n"
               "  --exclude PATTERN  never compare variables matching this\n"
               "  --all              also compare the runtimes' and sonarlib's own variables\n"
               "  --list             print the compared variables\n",
               stderr);
}

} // namespace

int main(int argc, char** argv) {
    const char* include[max_patterns];
    const char* exclude[max_patterns];
    SymbolFilter filter;
    filter.include = include;
    filter.exclude = exclude;
    const char* output = nullptr;
    const char* input = nullptr;
    bool list = false;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (std::strcmp(arg, "--include") == 0 && has_value && filter.include_count < max_patterns)
            include[filter.include_count++] = argv[++i];
        else if (std::strcmp(arg, "--exclude") == 0 && has_value && filter.exclude_count < max_patterns)
            exclude[filter.exclude_count++] = argv[++i];
        else if (std::strcmp(arg, "--all") == 0)
            filter.runtime_symbols = true;
        else if (std::strcmp(arg, "--list") == 0)
            list = true;
        else if (std::strcmp(arg, "-o") == 0 && has_value)
            output = argv[++i];
        else if (arg[0] != '-' && !input)
            input = arg;
        else {
            usage();
            return 2;
        }
    }
    if (!input || !output) {
        usage();
        return 2;
    }

    ByteBuffer bytes;
    if (!tools::read_file(input, bytes)) {
        std::fprintf(stderr, "sl-symbols: cannot read %s\n", input);
        return 2;
    }
    SymbolTable table;
    Error error;
    if (!read_elf_symbols(bytes.data(), bytes.size(), table, error, tools::demangle)) {
        std::fprintf(stderr, "sl-symbols: %s: %s\n", input, error.text);
        return 2;
    }
    apply_filter(table, filter);
    if (table.build_id_size == 0)
        std::fprintf(stderr, "sl-symbols: warning: %s has no build ID, so dumps are matched to it by layout only\n",
                     input);
    for (const SharedFile& shared : table.shared_files) {
        if (!shared.matched)
            continue;
        const std::string_view file = table.string(shared.name);
        std::fprintf(stderr,
                     "sl-symbols: warning: more than one object's source is named %.*s, so a pattern that names it "
                     "matches the variables of each\n",
                     static_cast<int>(file.size()), file.data());
    }

    size_t compared = 0;
    for (const Symbol& s : table.symbols) {
        if (!(s.flags & symbol_compare))
            continue;
        ++compared;
        if (list) {
            const std::string_view name = table.display(s);
            const std::string_view file = table.file(s);
            std::printf("%8llu  %.*s%s%.*s%s\n", static_cast<unsigned long long>(s.size), static_cast<int>(name.size()),
                        name.data(), file.empty() ? "" : " (", static_cast<int>(file.size()), file.data(),
                        file.empty() ? "" : ")");
        }
    }
    ByteBuffer manifest;
    if (!write_manifest(table, manifest) || !tools::write_file(output, manifest)) {
        std::fprintf(stderr, "sl-symbols: cannot write %s\n", output);
        return 2;
    }
    if (list)
        std::printf("%zu of %zu symbols compared\n", compared, table.symbols.size());
    return 0;
}
