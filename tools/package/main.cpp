// SPDX-License-Identifier: GPL-3.0-or-later
// sl-package: lists, verifies and extracts a package, the native data a port's importer writes (sonar/import.h)
// and fs mounts (src/core/fs/package_format.hpp).
#include "fs/host_io.hpp"
#include "fs/package_format.hpp"
#include "tool_options.hpp"

#include <sonar/sonar.h>

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = sonar::fs;
namespace package = sonar::fs::package;

constexpr std::string_view usage_text =
    "usage: sl-package list PACKAGE [--provenance]\n"
    "       sl-package verify PACKAGE\n"
    "       sl-package extract PACKAGE DIRECTORY\n"
    "\n"
    "list     prints the importer, its version and the ABI the package was written for, then each\n"
    "         entry's data hash, size and path. --provenance adds the disc it was imported from, the\n"
    "         paths its importer left out with their reasons, and\n"
    "         each entry's recipe and inputs: offset, size, SHA-1 and disc path.\n"
    "verify   checks the package as a mount does, but for the importer it has no id or version to\n"
    "         compare with, and every entry's data hash. Exits 1 at the first failure, naming it.\n"
    "extract  writes each entry as a file under DIRECTORY.\n";

void usage() { std::fwrite(usage_text.data(), 1, usage_text.size(), stderr); }

// An opened and checked package.
struct Package {
    fs::HostFile file;
    package::Index index;

    // Exits with 2 when the file cannot be opened and with 1 when it is not a good package, else 0.
    int open(const char* path) {
        if (fs::host_stat(path).kind != fs::HostKind::file || file.open_read(path) != SL_OK) {
            std::fprintf(stderr, "sl-package: cannot read %s\n", path);
            return 2;
        }
        const char* failure = "";
        const sl_result result = package::read_index(file, nullptr, 0, index, &failure);
        if (result != SL_OK) {
            std::fprintf(stderr, "sl-package: %s: %s (%s)\n", path, failure, sl_result_string(result));
            return 1;
        }
        return 0;
    }
};

// The provenance's lines, without their newlines.
std::vector<std::string_view> provenance_lines(const package::Index& index) {
    std::vector<std::string_view> lines;
    const std::string_view text(index.provenance, static_cast<size_t>(index.header.provenance_size));
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return lines;
}

// A provenance line's fields after its first.
std::vector<std::string_view> fields(std::string_view line) {
    std::vector<std::string_view> out;
    for (size_t start = 0;;) {
        const size_t tab = line.find('\t', start);
        out.push_back(line.substr(start, tab == std::string_view::npos ? std::string_view::npos : tab - start));
        if (tab == std::string_view::npos)
            break;
        start = tab + 1;
    }
    out.erase(out.begin());
    return out;
}

void print_fields(const char* label, const std::vector<std::string_view>& values) {
    std::printf("    %s", label);
    for (const std::string_view value : values)
        std::printf(" %.*s", static_cast<int>(value.size()), value.data());
    std::printf("\n");
}

int list(const char* path, bool provenance) {
    Package pkg;
    if (const int status = pkg.open(path))
        return status;
    const package::Header& h = pkg.index.header;
    std::printf("importer %s version %" PRIu32 "\n", h.importer, h.importer_version);
    std::printf("abi pointer %u long %u %s-endian\n", h.pointer_size, h.long_size,
                h.byte_order == 1 ? "little" : "big");
    const std::vector<std::string_view> lines =
        provenance ? provenance_lines(pkg.index) : std::vector<std::string_view>{};
    size_t line = 0;
    if (provenance && !lines.empty() && lines[0].substr(0, 7) == "source\t") {
        const std::vector<std::string_view> source = fields(lines[0]);
        std::printf("source");
        for (const std::string_view value : source)
            std::printf(" %.*s", static_cast<int>(value.size()), value.data());
        std::printf("\n");
        line = 1;
    }
    // The paths the importer left out follow the source.
    for (; line < lines.size() && lines[line].substr(0, 5) == "left\t"; ++line) {
        const std::vector<std::string_view> left = fields(lines[line]);
        if (left.size() == 3)
            std::printf("left %.*s %.*s: %.*s\n", static_cast<int>(left[1].size()), left[1].data(),
                        static_cast<int>(left[0].size()), left[0].data(), static_cast<int>(left[2].size()),
                        left[2].data());
    }
    for (const package::Index::File& f : pkg.index.files) {
        std::printf("%016" PRIx64 " %12" PRIu64 " %.*s\n", f.data_hash, f.data_size, static_cast<int>(f.path_size),
                    f.path);
        if (!provenance || line >= lines.size() || lines[line].substr(0, 6) != "entry\t")
            continue;
        // The entry's line gives its path, recipe and recipe version; its inputs follow it.
        const std::vector<std::string_view> entry = fields(lines[line++]);
        if (entry.size() == 3)
            print_fields("recipe", {entry[1], entry[2]});
        for (; line < lines.size() && lines[line].substr(0, 6) == "input\t"; ++line) {
            const std::vector<std::string_view> input = fields(lines[line]);
            if (input.size() == 4)
                print_fields("input", {input[1], input[2], input[3], input[0]});
        }
    }
    return 0;
}

int verify(const char* path) {
    Package pkg;
    if (const int status = pkg.open(path))
        return status;
    for (const package::Index::File& f : pkg.index.files) {
        if (package::check_data(pkg.file, f) != SL_OK) {
            std::fprintf(stderr, "sl-package: %s: data hash differs: %.*s\n", path, static_cast<int>(f.path_size),
                         f.path);
            return 1;
        }
    }
    std::printf("%s: good, %zu entries\n", path, pkg.index.files.size());
    return 0;
}

int extract(const char* path, const char* directory) {
    Package pkg;
    if (const int status = pkg.open(path))
        return status;
    std::vector<uint8_t> buffer(1 << 16);
    for (const package::Index::File& f : pkg.index.files) {
        const std::string out = std::string(directory) + "/" + std::string(f.path, f.path_size);
        const std::string parent = out.substr(0, out.find_last_of('/'));
        fs::HostFile file;
        sl_result result = fs::host_create_directories(parent.c_str());
        if (result == SL_OK)
            result = file.open_write(out.c_str());
        for (uint64_t at = 0; at < f.data_size && result == SL_OK;) {
            const uint64_t left = f.data_size - at;
            const size_t take = left < buffer.size() ? static_cast<size_t>(left) : buffer.size();
            size_t read = 0;
            result = pkg.file.read_at(f.data_offset + at, buffer.data(), take, &read);
            if (result == SL_OK && read != take)
                result = SL_ERROR_IO;
            if (result == SL_OK)
                result = file.write_at(at, buffer.data(), take);
            at += take;
        }
        if (result != SL_OK) {
            std::fprintf(stderr, "sl-package: cannot write %s: %s\n", out.c_str(), sl_result_string(result));
            return 2;
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (const int status = sonar::tools::answer_standard_options(argc, argv, "sl-package", usage_text); status >= 0)
        return status;
    if (argc == 3 && std::strcmp(argv[1], "list") == 0)
        return list(argv[2], false);
    if (argc == 4 && std::strcmp(argv[1], "list") == 0 && std::strcmp(argv[3], "--provenance") == 0)
        return list(argv[2], true);
    if (argc == 3 && std::strcmp(argv[1], "verify") == 0)
        return verify(argv[2]);
    if (argc == 4 && std::strcmp(argv[1], "extract") == 0)
        return extract(argv[2], argv[3]);
    usage();
    return 2;
}
