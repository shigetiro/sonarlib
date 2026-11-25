// SPDX-License-Identifier: GPL-3.0-or-later
// sl-dump-compare: compares two state dumps variable by variable (dump.h). Exits 0 when they are equal, 1 when
// they differ, 2 on an error.
#include "dump/compare.hpp"
#include "tool_io.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace sonar;
using namespace sonar::dump;

namespace {

constexpr uint32_t max_patterns = 256;

void usage() {
    std::fputs("usage: sl-dump-compare --symbols SYMBOLS [--symbols SYMBOLS_B] [--ignore PATTERN]... [--no-arenas]\n"
               "                       [--max N] A.sldump B.sldump\n"
               "\n"
               "Compares two state dumps by variable and prints the first difference, the variables that differ\n"
               "and a summary. SYMBOLS is the build's manifest (sl-symbols) or the executable itself; give a\n"
               "second when dump B comes from another build. Pointers compare by what they point to.\n"
               "\n"
               "  --ignore PATTERN  skip variables matching this (* and ?, name or demangled name)\n"
               "  --no-arenas       compare the variables only\n"
               "  --max N           list at most N differences (default 20)\n"
               "\n"
               "Exit status: 0 equal, 1 different, 2 error.\n",
               stderr);
}

bool load_symbols(const char* path, SymbolTable& out) {
    ByteBuffer bytes;
    Error error;
    if (!tools::read_file(path, bytes)) {
        std::fprintf(stderr, "sl-dump-compare: cannot read %s\n", path);
        return false;
    }
    if (!read_symbols(bytes.data(), bytes.size(), out, error, tools::demangle)) {
        std::fprintf(stderr, "sl-dump-compare: %s: %s\n", path, error.text);
        return false;
    }
    return true;
}

bool load_dump(const char* path, ByteBuffer& bytes, DumpView& out, const SymbolTable& symbols) {
    Error error;
    if (!tools::read_file(path, bytes)) {
        std::fprintf(stderr, "sl-dump-compare: cannot read %s\n", path);
        return false;
    }
    if (!read_dump(bytes.data(), bytes.size(), out, error) || !check_symbols(out, symbols, error)) {
        std::fprintf(stderr, "sl-dump-compare: %s: %s\n", path, error.text);
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const char* ignore[max_patterns];
    CompareOptions options;
    options.ignore = ignore;
    const char* symbols_paths[2] = {};
    const char* dumps[2] = {};
    uint32_t symbols_count = 0, dump_count = 0, max_listed = 20;
    for (int i = 1; i < argc; ++i) {
        const char* arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (std::strcmp(arg, "--symbols") == 0 && has_value && symbols_count < 2)
            symbols_paths[symbols_count++] = argv[++i];
        else if (std::strcmp(arg, "--ignore") == 0 && has_value && options.ignore_count < max_patterns)
            ignore[options.ignore_count++] = argv[++i];
        else if (std::strcmp(arg, "--no-arenas") == 0)
            options.arenas = false;
        else if (std::strcmp(arg, "--max") == 0 && has_value)
            max_listed = static_cast<uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (arg[0] != '-' && dump_count < 2)
            dumps[dump_count++] = arg;
        else {
            usage();
            return 2;
        }
    }
    if (symbols_count == 0 || dump_count != 2) {
        usage();
        return 2;
    }

    SymbolTable symbols_a, symbols_b;
    if (!load_symbols(symbols_paths[0], symbols_a) ||
        (symbols_count == 2 && !load_symbols(symbols_paths[1], symbols_b)))
        return 2;
    const SymbolTable& for_b = symbols_count == 2 ? symbols_b : symbols_a;
    ByteBuffer bytes_a, bytes_b;
    DumpView a, b;
    if (!load_dump(dumps[0], bytes_a, a, symbols_a) || !load_dump(dumps[1], bytes_b, b, for_b))
        return 2;

    CompareReport report;
    Error error;
    if (!compare_dumps(a, symbols_a, b, for_b, options, report, error)) {
        std::fprintf(stderr, "sl-dump-compare: %s\n", error.text);
        return 2;
    }
    String text;
    if (!format_report(report, max_listed, text)) {
        std::fputs("sl-dump-compare: out of memory\n", stderr);
        return 2;
    }
    std::fwrite(text.c_str(), 1, text.size(), stdout);
    return report.differences.empty() ? 0 : 1;
}
