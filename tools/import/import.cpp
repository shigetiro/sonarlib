// SPDX-License-Identifier: GPL-3.0-or-later
// sonar::import (sonar/import.h): reads the player's disc, lists and checks its files, runs a port's conversions,
// keeps their outputs in a cache keyed by what made them, and writes the package fs mounts
// (src/core/fs/package_format.hpp), copying the bytes it takes as they are straight from the disc.
#include <sonar/import.h>

#include "fs/host_io.hpp"
#include "fs/package_format.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/base/sha1.h>
#include <sonar/fmt/disc/disc.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = sonar::fs;
namespace package = sonar::fs::package;

constexpr size_t max_recipe = 63;
constexpr size_t cache_hash_size = 8;
constexpr size_t sha1_hex_size = 2 * SL_SHA1_SIZE;
constexpr int system_area_count = SL_DISC_FST + 1;
constexpr uint32_t no_file = UINT32_MAX;
// What a copy's provenance names it, as if a convert had written its input.
constexpr const char* copy_recipe = "copy";
constexpr uint32_t copy_recipe_version = 1;
// The bytes a copy or a check reads at a time.
constexpr size_t read_chunk = size_t{1} << 20;

bool valid_recipe(const char* recipe) {
    if (!recipe)
        return false;
    size_t size = 0;
    for (; recipe[size] != '\0'; ++size) {
        const char c = recipe[size];
        if (size == max_recipe ||
            !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;
    }
    return size > 0;
}

bool has_control(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
}

std::string folded(const std::string& text) {
    std::string out = text;
    for (char& c : out)
        c = fs::fold_ascii(c);
    return out;
}

bool is_system_path(const std::string& path) {
    sl_disc_system area;
    return sl_disc_system_from_path(path.c_str(), &area) == SL_DISC_OK;
}

// The directory a host path is in: "." when it has none.
std::string parent_of(const std::string& path) {
    const size_t at = path.find_last_of("/\\");
    if (at == std::string::npos)
        return ".";
    return path.substr(0, at == 0 ? 1 : at);
}

void append_le(std::string& out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i)
        out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}

std::string entry_line(const std::string& path, const char* recipe, uint32_t version) {
    return "entry\t" + path + "\t" + recipe + "\t" + std::to_string(version) + "\n";
}

std::string input_line(const std::string& found, uint64_t offset, uint64_t size, const std::string& sha1_hex) {
    return "input\t" + found + "\t" + std::to_string(offset) + "\t" + std::to_string(size) + "\t" + sha1_hex + "\n";
}

int read_host(void* user, uint64_t offset, void* buffer, size_t size) {
    size_t read = 0;
    return static_cast<const fs::HostFile*>(user)->read_at(offset, buffer, size, &read) == SL_OK && read == size;
}

struct MemorySource {
    const uint8_t* data;
    size_t size;
};

int read_memory(void* user, uint64_t offset, void* buffer, size_t size) {
    const auto* memory = static_cast<const MemorySource*>(user);
    if (offset > memory->size || size > memory->size - offset)
        return 0;
    std::memcpy(buffer, memory->data + offset, size);
    return 1;
}

// The names in a host directory. Running out of memory throws, once the listing has ended.
struct NameList {
    std::vector<std::string> names;
    bool out_of_memory = false;

    sl_result read(const std::string& directory) {
        const sl_result result = fs::host_list(directory.c_str(), &visit, this);
        if (out_of_memory)
            throw std::bad_alloc();
        return result;
    }

    // The name equal to `name` under ASCII folding, the byte-wise smallest when several are, as fs's
    // case-insensitive mounts choose; NULL when none is.
    const std::string* fold_match(const std::string& name) const {
        const std::string want = folded(name);
        const std::string* best = nullptr;
        for (const std::string& candidate : names) {
            if (folded(candidate) == want && (!best || candidate < *best))
                best = &candidate;
        }
        return best;
    }

  private:
    static bool visit(void* user, const char* name, bool) {
        auto& self = *static_cast<NameList*>(user);
        try {
            self.names.emplace_back(name);
        } catch (const std::bad_alloc&) {
            self.out_of_memory = true;
            return false;
        }
        return true;
    }
};

// A file of the source, as the listing holds it.
struct SourceFile {
    std::string path; // as the source spells it
    uint64_t size;
    uint64_t image_offset; // an image's file: where its bytes start in the image
    std::string host;      // a directory's file: its host path
    int system;            // the system area it is, or -1 for a file of the disc's
    uint32_t entry;        // an image's file of the disc's: its index in the table
};

// Adds the files under a host directory to `files` as `prefix` and their names, but for those a system area's path
// hides: a source directory's files/.
sl_result list_directory(const std::string& host, const std::string& prefix, std::vector<SourceFile>& files) {
    NameList list;
    sl_result result = list.read(host);
    for (size_t i = 0; i < list.names.size() && result == SL_OK; ++i) {
        const std::string host_path = host + "/" + list.names[i];
        const std::string path = prefix + list.names[i];
        const fs::HostEntry found = fs::host_stat(host_path.c_str());
        if (found.kind == fs::HostKind::directory)
            result = list_directory(host_path, path + "/", files);
        else if (found.kind == fs::HostKind::file && !is_system_path(path))
            files.push_back(SourceFile{path, found.size, 0, host_path, -1, 0});
    }
    return result;
}

// One input of a converted entry, as its add found and read it.
struct Input {
    uint32_t file; // in the listing
    uint64_t offset;
    std::vector<uint8_t> bytes;
};

// What finish needs of an added entry.
struct Added {
    std::string path;
    uint64_t size;
    uint64_t hash;          // a copy's, once finish has read its bytes
    std::string provenance; // its "entry" and "input" lines; finish writes a copy's input SHA-1 into its last
    std::string cache_file; // a converted entry's
    uint32_t copy_file;     // a copy's file in the listing; no_file for a converted entry
    uint64_t copy_offset;   // where a copy starts in that file
};

} // namespace

struct sl_import_output {
    std::vector<uint8_t> bytes;
    sl_result failure = SL_OK;
};

struct sl_import {
    std::string output;
    std::string cache;
    std::string importer;
    uint32_t importer_version = 0;

    // An image, or a directory in sl-disc's layout.
    fs::HostFile image;
    sl_disc* disc = nullptr;
    std::string root;
    std::string id;
    uint8_t disc_number = 0;
    uint8_t revision = 0;

    // Every file of the source, in the byte order of their paths.
    std::vector<SourceFile> listing;
    std::array<uint32_t, system_area_count> system_files; // each area's file in the listing, or no_file
    std::vector<uint32_t> table_files;                    // an image's: each table entry's file, or no_file

    std::vector<Added> entries;
    std::set<std::string> folded_paths;       // the entries' paths, folded
    std::set<std::string> folded_directories; // the directories of the entries' paths, folded
    sl_result failure = SL_OK;
    uint32_t converted = 0;
    uint32_t reused = 0;

    ~sl_import() { sl_disc_close(disc); }

    sl_result open_source(const char* source);
    sl_result locate(const char* path, uint32_t& file) const;
    sl_result read_file(const SourceFile& file, fs::HostFile& host, uint64_t offset, void* buffer, size_t size) const;
    sl_result verify(const sl_import_check* checks, uint32_t count, sl_import_check_result* results) const;
    sl_result add(const sl_import_entry& entry);
    sl_result add_copy(const char* path, const sl_import_input& input);
    sl_result finish(sl_import_stats* stats);

  private:
    sl_result open_image(const char* source);
    sl_result open_directory(const char* source);
    sl_result locate_in_directory(const char* path, uint32_t& file) const;
    sl_result find_input(const sl_import_input& input, uint32_t& file, uint64_t& size) const;
    sl_result entry_path(const char* text, std::string& path, std::string& folded_path) const;
    void claim(const std::string& folded_path);
    sl_result write_cached(const fs::HostFile& out, uint64_t at, const Added& added) const;
    sl_result write_copy(const fs::HostFile& out, uint64_t at, Added& added, char* sha1_hex,
                         std::vector<uint8_t>& chunk) const;
    sl_result write_package(const std::string& temporary, uint64_t& size);
};

sl_result sl_import::open_source(const char* source) {
    const fs::HostKind kind = fs::host_stat(source).kind;
    if (kind == fs::HostKind::missing)
        return SL_ERROR_NOT_FOUND;
    system_files.fill(no_file);
    sl_result result = kind == fs::HostKind::file ? open_image(source) : open_directory(source);
    if (result != SL_OK)
        return result;
    // The listing's order, and where locate finds each file in it.
    std::sort(listing.begin(), listing.end(), [](const SourceFile& a, const SourceFile& b) {
        return a.path != b.path ? a.path < b.path : a.entry < b.entry;
    });
    for (uint32_t i = 0; i < listing.size(); ++i) {
        if (listing[i].system >= 0)
            system_files[static_cast<size_t>(listing[i].system)] = i;
        else if (disc)
            table_files[listing[i].entry] = i;
    }
    return SL_OK;
}

sl_result sl_import::open_image(const char* source) {
    uint64_t size = 0;
    if (image.open_read(source) != SL_OK || image.size(&size) != SL_OK)
        return SL_ERROR_IO;
    const sl_disc_source disc_source{.read = read_host, .user = &image, .size = size};
    if (sl_disc_open(&disc_source, &disc) != SL_DISC_OK)
        return SL_ERROR_IO;
    const sl_disc_info* info = sl_disc_get_info(disc);
    id = info->id;
    disc_number = info->disc_number;
    revision = info->revision;

    // The five system areas, and the table's files but for those a system area's path hides.
    for (int area = 0; area < system_area_count; ++area) {
        sl_disc_range range;
        if (sl_disc_get_system(disc, static_cast<sl_disc_system>(area), &range) != SL_DISC_OK)
            return SL_ERROR_IO;
        listing.push_back(SourceFile{std::string("sys/") + sl_disc_system_name(static_cast<sl_disc_system>(area)),
                                     range.size,
                                     range.offset,
                                     {},
                                     area,
                                     0});
    }
    table_files.assign(info->entry_count, no_file);
    for (uint32_t index = 1; index < info->entry_count; ++index) {
        sl_disc_entry entry;
        if (sl_disc_entry_get(disc, index, &entry) != SL_DISC_OK)
            return SL_ERROR_IO;
        if (entry.is_directory)
            continue;
        size_t length = 0;
        (void)sl_disc_entry_path(disc, index, nullptr, 0, &length);
        std::string path(length + 1, '\0');
        if (sl_disc_entry_path(disc, index, path.data(), path.size(), nullptr) != SL_DISC_OK)
            return SL_ERROR_IO;
        path.resize(length);
        if (!is_system_path(path))
            listing.push_back(SourceFile{std::move(path), entry.size, entry.offset, {}, -1, index});
    }
    return SL_OK;
}

sl_result sl_import::open_directory(const char* source) {
    root = source;
    sonar::ByteBuffer boot;
    if (fs::host_read_file((root + "/sys/boot.bin").c_str(), boot) != SL_OK)
        return SL_ERROR_IO;
    MemorySource memory{boot.data(), boot.size()};
    const sl_disc_source boot_source{.read = read_memory, .user = &memory, .size = boot.size()};
    sl_disc_format format = SL_DISC_FORMAT_UNKNOWN;
    if (sl_disc_identify(&boot_source, &format) != SL_DISC_OK || format != SL_DISC_FORMAT_GCM)
        return SL_ERROR_IO;
    const char* boot_id = reinterpret_cast<const char*>(boot.data());
    id.assign(boot_id, strnlen(boot_id, 6));
    disc_number = boot.data()[6];
    revision = boot.data()[7];

    // The system areas sys/ holds, and the files under files/ but for those a system area's path hides.
    for (int area = 0; area < system_area_count; ++area) {
        const std::string name = sl_disc_system_name(static_cast<sl_disc_system>(area));
        const std::string host = root + "/sys/" + name;
        const fs::HostEntry found = fs::host_stat(host.c_str());
        if (found.kind == fs::HostKind::file)
            listing.push_back(SourceFile{"sys/" + name, found.size, 0, host, area, 0});
    }
    const std::string files = root + "/files";
    if (fs::host_stat(files.c_str()).kind != fs::HostKind::directory)
        return SL_OK;
    return list_directory(files, "", listing);
}

// The file in the listing that a path names: a system area, as sl_disc_locate finds one, or a file of the disc's.
sl_result sl_import::locate(const char* path, uint32_t& file) const {
    sl_disc_system area;
    if (sl_disc_system_from_path(path, &area) == SL_DISC_OK) {
        file = system_files[static_cast<size_t>(area)];
    } else if (disc) {
        uint32_t index = 0;
        if (sl_disc_find(disc, path, &index) != SL_DISC_OK)
            return SL_ERROR_NOT_FOUND;
        file = table_files[index]; // no_file for a directory
    } else {
        return locate_in_directory(path, file);
    }
    return file == no_file ? SL_ERROR_NOT_FOUND : SL_OK;
}

// A directory's file: each name found under files/ as fs's case-insensitive mounts find one.
sl_result sl_import::locate_in_directory(const char* path, uint32_t& file) const {
    // The path's names, "." and ".." resolved as the disc's own lookup resolves them.
    std::vector<std::string> parts;
    for (const char* p = path; *p != '\0';) {
        const char* end = p;
        while (*end != '\0' && *end != '/')
            ++end;
        const std::string part(p, end);
        if (part == "..") {
            if (!parts.empty())
                parts.pop_back();
        } else if (!part.empty() && part != ".") {
            parts.push_back(part);
        }
        p = *end == '/' ? end + 1 : end;
    }
    if (parts.empty())
        return SL_ERROR_NOT_FOUND; // the root is not a file

    std::string host = root + "/files";
    std::string found;
    for (size_t i = 0; i < parts.size(); ++i) {
        const fs::HostKind want = i + 1 == parts.size() ? fs::HostKind::file : fs::HostKind::directory;
        std::string name = parts[i];
        if (fs::host_stat((host + "/" + name).c_str()).kind != want) {
            NameList list;
            const std::string* match = list.read(host) == SL_OK ? list.fold_match(name) : nullptr;
            if (!match || fs::host_stat((host + "/" + *match).c_str()).kind != want)
                return SL_ERROR_NOT_FOUND;
            name = *match;
        }
        host += "/" + name;
        found += (found.empty() ? "" : "/") + name;
    }
    const auto at = std::lower_bound(listing.begin(), listing.end(), found,
                                     [](const SourceFile& a, const std::string& b) { return a.path < b; });
    if (at == listing.end() || at->path != found || at->system >= 0)
        return SL_ERROR_NOT_FOUND;
    file = static_cast<uint32_t>(at - listing.begin());
    return SL_OK;
}

// Reads exactly `size` bytes at `offset` in a listed file; `host` keeps a directory's file open between calls.
sl_result sl_import::read_file(const SourceFile& file, fs::HostFile& host, uint64_t offset, void* buffer,
                               size_t size) const {
    if (size == 0)
        return SL_OK;
    if (disc)
        return sl_disc_read(disc, file.image_offset + offset, buffer, size) == SL_DISC_OK ? SL_OK : SL_ERROR_IO;
    size_t read = 0;
    if ((!host.is_open() && host.open_read(file.host.c_str()) != SL_OK) ||
        host.read_at(offset, buffer, size, &read) != SL_OK || read != size)
        return SL_ERROR_IO;
    return SL_OK;
}

sl_result sl_import::verify(const sl_import_check* checks, uint32_t count, sl_import_check_result* results) const {
    std::vector<std::array<unsigned char, SL_SHA1_SIZE>> wanted(count);
    for (uint32_t i = 0; i < count; ++i) {
        if (!checks[i].path || !checks[i].sha1 || !sl_sha1_parse(checks[i].sha1, wanted[i].data()))
            return SL_ERROR_INVALID_ARGUMENT;
    }
    // A failure's rank in what the call returns.
    const auto rank = [](sl_result result) {
        return result == SL_ERROR_IO ? 3 : result == SL_ERROR_NOT_FOUND ? 2 : result != SL_OK ? 1 : 0;
    };
    std::vector<uint8_t> chunk;
    sl_result worst = SL_OK;
    for (uint32_t i = 0; i < count; ++i) {
        sl_import_check_result found{};
        uint32_t file = 0;
        found.result = locate(checks[i].path, file);
        if (found.result == SL_OK) {
            const SourceFile& source = listing[file];
            if (chunk.empty())
                chunk.resize(read_chunk);
            sl_sha1_state state;
            sl_sha1_reset(&state);
            fs::HostFile host;
            for (uint64_t done = 0; done < source.size && found.result == SL_OK;) {
                const size_t size = static_cast<size_t>(std::min<uint64_t>(chunk.size(), source.size - done));
                found.result = read_file(source, host, done, chunk.data(), size);
                if (found.result == SL_OK)
                    sl_sha1_update(&state, chunk.data(), size);
                done += size;
            }
            if (found.result == SL_OK) {
                unsigned char digest[SL_SHA1_SIZE];
                sl_sha1_digest(&state, digest);
                sl_sha1_hex(digest, found.sha1);
                if (std::memcmp(digest, wanted[i].data(), SL_SHA1_SIZE) != 0)
                    found.result = SL_ERROR_VERSION_MISMATCH;
            }
        }
        if (results)
            results[i] = found;
        if (rank(found.result) > rank(worst))
            worst = found.result;
    }
    return worst;
}

// Finds an input's file and checks its range, whose size goes to `size`.
sl_result sl_import::find_input(const sl_import_input& input, uint32_t& file, uint64_t& size) const {
    if (!input.path)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = locate(input.path, file);
    if (result != SL_OK)
        return result;
    const SourceFile& found = listing[file];
    if (has_control(found.path)) // the provenance's lines could not hold it
        return SL_ERROR_INVALID_ARGUMENT;
    if (input.offset > found.size || input.size > found.size - input.offset)
        return SL_ERROR_INVALID_ARGUMENT;
    size = input.size ? input.size : found.size - input.offset;
    return SL_OK;
}

// An entry's path as the package holds it, and that folded: refused when fs would refuse it, when it has a byte below
// 0x20, or when it would be both a file and a directory.
sl_result sl_import::entry_path(const char* text, std::string& path, std::string& folded_path) const {
    if (!text)
        return SL_ERROR_INVALID_ARGUMENT;
    const std::string virtual_path = std::string("package:") + text;
    fs::VirtualPath parsed;
    if (fs::parse_virtual_path(virtual_path.c_str(), parsed) != SL_OK || parsed.rel_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    path.assign(parsed.rel, parsed.rel_size);
    folded_path = folded(path);
    if (folded_paths.count(folded_path) || folded_directories.count(folded_path))
        return SL_ERROR_INVALID_ARGUMENT;
    for (size_t at = folded_path.find('/'); at != std::string::npos; at = folded_path.find('/', at + 1)) {
        if (folded_paths.count(folded_path.substr(0, at)))
            return SL_ERROR_INVALID_ARGUMENT;
    }
    return has_control(path) ? SL_ERROR_INVALID_ARGUMENT : SL_OK;
}

// Keeps an added entry's folded path and directories, which later entries may not repeat.
void sl_import::claim(const std::string& folded_path) {
    folded_paths.insert(folded_path);
    for (size_t at = folded_path.find('/'); at != std::string::npos; at = folded_path.find('/', at + 1))
        folded_directories.insert(folded_path.substr(0, at));
}

sl_result sl_import::add(const sl_import_entry& entry) {
    // 1. The path and the conversion.
    std::string path;
    std::string folded_path;
    sl_result result = entry_path(entry.path, path, folded_path);
    if (result != SL_OK)
        return result;
    if (!entry.convert || !valid_recipe(entry.recipe) || (entry.input_count && !entry.inputs))
        return SL_ERROR_INVALID_ARGUMENT;

    // 2. The inputs.
    std::vector<Input> inputs(entry.input_count);
    for (uint32_t i = 0; i < entry.input_count; ++i) {
        uint64_t size = 0;
        result = find_input(entry.inputs[i], inputs[i].file, size);
        if (result != SL_OK)
            return result;
        if (size > SIZE_MAX)
            return SL_ERROR_OUT_OF_MEMORY;
        inputs[i].offset = entry.inputs[i].offset;
        inputs[i].bytes.resize(static_cast<size_t>(size));
        fs::HostFile host;
        result =
            read_file(listing[inputs[i].file], host, inputs[i].offset, inputs[i].bytes.data(), inputs[i].bytes.size());
        if (result != SL_OK)
            return result;
    }

    // 3. The key: what the conversion's output depends on.
    std::string head = importer;
    head.push_back('\0');
    append_le(head, importer_version, 4);
    head.push_back(static_cast<char>(package::abi_pointer_size));
    head.push_back(static_cast<char>(package::abi_long_size));
    head.push_back(static_cast<char>(package::abi_byte_order));
    head += entry.recipe;
    head.push_back('\0');
    append_le(head, entry.recipe_version, 4);
    append_le(head, entry.input_count, 4);
    sl_sha1_state key_state;
    sl_sha1_reset(&key_state);
    sl_sha1_update(&key_state, head.data(), head.size());
    for (const Input& input : inputs) {
        std::string size;
        append_le(size, input.bytes.size(), 8);
        sl_sha1_update(&key_state, size.data(), size.size());
        if (!input.bytes.empty()) // an empty input's data() may be NULL, which base's update copies from
            sl_sha1_update(&key_state, input.bytes.data(), input.bytes.size());
    }
    unsigned char key[SL_SHA1_SIZE];
    char key_hex[sha1_hex_size + 1];
    sl_sha1_digest(&key_state, key);
    sl_sha1_hex(key, key_hex);

    Added added{path, 0, 0, entry_line(path, entry.recipe, entry.recipe_version), cache + "/" + key_hex, no_file, 0};
    for (const Input& input : inputs) {
        unsigned char digest[SL_SHA1_SIZE];
        char hex[sha1_hex_size + 1];
        sl_sha1(input.bytes.data(), input.bytes.size(), digest);
        sl_sha1_hex(digest, hex);
        added.provenance += input_line(listing[input.file].path, input.offset, input.bytes.size(), hex);
    }

    // 4. A good cache file is reused; otherwise the convert runs and its output is stored.
    sonar::ByteBuffer cached;
    if (fs::host_read_file(added.cache_file.c_str(), cached) == SL_OK && cached.size() >= cache_hash_size &&
        sl_load_le64(cached.data()) ==
            sl_hash_xxh3(cached.data() + cache_hash_size, cached.size() - cache_hash_size, 0)) {
        added.size = cached.size() - cache_hash_size;
        added.hash = sl_load_le64(cached.data());
        ++reused;
    } else {
        cached.reset();
        std::vector<const void*> pointers(inputs.size());
        std::vector<size_t> sizes(inputs.size());
        for (size_t i = 0; i < inputs.size(); ++i) {
            pointers[i] = inputs[i].bytes.data();
            sizes[i] = inputs[i].bytes.size();
        }
        // 5. A failed convert, or one that went on after a write failed, fails the add.
        sl_import_output converted_output;
        result = entry.convert(entry.user, pointers.data(), sizes.data(), &converted_output);
        if (result == SL_OK)
            result = converted_output.failure;
        if (result != SL_OK)
            return result;
        inputs.clear();
        added.size = converted_output.bytes.size();
        added.hash = sl_hash_xxh3(converted_output.bytes.data(), converted_output.bytes.size(), 0);
        std::vector<uint8_t> file(cache_hash_size);
        sl_store_le64(file.data(), added.hash);
        file.insert(file.end(), converted_output.bytes.begin(), converted_output.bytes.end());
        converted_output.bytes.clear();
        converted_output.bytes.shrink_to_fit();
        result = fs::host_write_atomic(added.cache_file.c_str(), file.data(), file.size());
        if (result != SL_OK)
            return result;
        ++converted;
    }

    claim(folded_path);
    entries.push_back(std::move(added));
    return SL_OK;
}

sl_result sl_import::add_copy(const char* text, const sl_import_input& input) {
    std::string path;
    std::string folded_path;
    sl_result result = entry_path(text, path, folded_path);
    uint32_t file = 0;
    uint64_t size = 0;
    if (result == SL_OK)
        result = find_input(input, file, size);
    if (result != SL_OK)
        return result;
    // The input's SHA-1 is written once finish has read the bytes; its 40 digits hold its place until then.
    std::string provenance = entry_line(path, copy_recipe, copy_recipe_version) +
                             input_line(listing[file].path, input.offset, size, std::string(sha1_hex_size, '0'));
    claim(folded_path);
    entries.push_back(Added{path, size, 0, std::move(provenance), {}, file, input.offset});
    return SL_OK;
}

// Writes a converted entry's bytes at `at`, from its cache file, checked again.
sl_result sl_import::write_cached(const fs::HostFile& out, uint64_t at, const Added& added) const {
    sonar::ByteBuffer cached;
    const sl_result result = fs::host_read_file(added.cache_file.c_str(), cached);
    if (result != SL_OK)
        return result;
    if (cached.size() != cache_hash_size + added.size || sl_load_le64(cached.data()) != added.hash ||
        sl_hash_xxh3(cached.data() + cache_hash_size, cached.size() - cache_hash_size, 0) != added.hash)
        return SL_ERROR_IO;
    return out.write_at(at, cached.data() + cache_hash_size, cached.size() - cache_hash_size);
}

// Streams a copy's bytes from the source to `at`, a chunk at a time, keeping their hash in the entry and their
// SHA-1's 40 digits at sha1_hex.
sl_result sl_import::write_copy(const fs::HostFile& out, uint64_t at, Added& added, char* sha1_hex,
                                std::vector<uint8_t>& chunk) const {
    const SourceFile& source = listing[added.copy_file];
    if (chunk.empty())
        chunk.resize(read_chunk);
    sl_hash_state hash;
    sl_hash_reset(&hash, 0);
    sl_sha1_state sha1;
    sl_sha1_reset(&sha1);
    fs::HostFile host;
    for (uint64_t done = 0; done < added.size;) {
        const size_t size = static_cast<size_t>(std::min<uint64_t>(chunk.size(), added.size - done));
        sl_result result = read_file(source, host, added.copy_offset + done, chunk.data(), size);
        if (result == SL_OK)
            result = out.write_at(at + done, chunk.data(), size);
        if (result != SL_OK)
            return result;
        sl_hash_update(&hash, chunk.data(), size);
        sl_sha1_update(&sha1, chunk.data(), size);
        done += size;
    }
    added.hash = sl_hash_digest(&hash);
    unsigned char digest[SL_SHA1_SIZE];
    char hex[sha1_hex_size + 1];
    sl_sha1_digest(&sha1, digest);
    sl_sha1_hex(digest, hex);
    std::memcpy(sha1_hex, hex, sha1_hex_size);
    return SL_OK;
}

// Writes the package to `temporary`, flushed to the disk. The entries' bytes go first and the tables after them, as
// a copy's hash and SHA-1 are known only once its bytes are read; the tables' size is known before.
sl_result sl_import::write_package(const std::string& temporary, uint64_t& size) {
    std::sort(entries.begin(), entries.end(), [](const Added& a, const Added& b) { return a.path < b.path; });

    // The layout: the header, the entry table, the names and the provenance, then each entry's bytes, aligned.
    const uint64_t names_offset = package::header_size + uint64_t{package::entry_size} * entries.size();
    std::string names;
    std::string provenance =
        "source\t" + id + "\t" + std::to_string(disc_number) + "\t" + std::to_string(revision) + "\n";
    std::vector<size_t> sha1_at(entries.size()); // where a copy's input SHA-1 goes in the provenance
    for (size_t i = 0; i < entries.size(); ++i) {
        names += entries[i].path;
        names.push_back('\0');
        provenance += entries[i].provenance;
        sha1_at[i] = provenance.size() - 1 - sha1_hex_size;
    }
    const uint64_t provenance_offset = names_offset + names.size();
    const uint64_t tables_end = provenance_offset + provenance.size();
    std::vector<uint64_t> offsets(entries.size());
    uint64_t end = tables_end;
    for (size_t i = 0; i < entries.size(); ++i) {
        offsets[i] = package::align_data(end);
        end = offsets[i] + entries[i].size;
    }

    // The entries' bytes, each after the zeros of its gap.
    fs::HostFile file;
    sl_result result = file.open_write(temporary.c_str());
    const uint8_t zeros[package::data_alignment] = {};
    std::vector<uint8_t> chunk;
    uint64_t written = tables_end;
    for (size_t i = 0; i < entries.size() && result == SL_OK; ++i) {
        if (offsets[i] > written)
            result = file.write_at(written, zeros, static_cast<size_t>(offsets[i] - written));
        if (result == SL_OK)
            result = entries[i].copy_file == no_file
                         ? write_cached(file, offsets[i], entries[i])
                         : write_copy(file, offsets[i], entries[i], provenance.data() + sha1_at[i], chunk);
        written = offsets[i] + entries[i].size;
    }
    if (result != SL_OK)
        return result;

    // Then the tables, and the header that hashes them.
    std::vector<uint8_t> tables(static_cast<size_t>(names_offset) - package::header_size);
    uint64_t name_at = names_offset;
    for (size_t i = 0; i < entries.size(); ++i) {
        const Added& added = entries[i];
        package::store_entry(
            package::Entry{name_at, static_cast<uint32_t>(added.path.size()), offsets[i], added.size, added.hash},
            tables.data() + i * package::entry_size);
        name_at += added.path.size() + 1;
    }
    tables.insert(tables.end(), names.begin(), names.end());
    tables.insert(tables.end(), provenance.begin(), provenance.end());

    package::Header header{};
    header.pointer_size = package::abi_pointer_size;
    header.long_size = package::abi_long_size;
    header.byte_order = package::abi_byte_order;
    header.importer_version = importer_version;
    header.entry_count = static_cast<uint32_t>(entries.size());
    header.file_size = end;
    header.names_offset = names_offset;
    header.names_size = names.size();
    header.provenance_offset = provenance_offset;
    header.provenance_size = provenance.size();
    header.tables_hash = sl_hash_xxh3(tables.data(), tables.size(), 0);
    std::memcpy(header.importer, importer.c_str(), importer.size() + 1);
    uint8_t header_bytes[package::header_size];
    package::store_header(header, header_bytes);

    result = file.write_at(package::header_size, tables.data(), tables.size());
    if (result == SL_OK)
        result = file.write_at(0, header_bytes, sizeof header_bytes);
    if (result == SL_OK)
        result = file.sync();
    file.close();
    size = end;
    return result;
}

sl_result sl_import::finish(sl_import_stats* stats) {
    if (failure != SL_OK)
        return failure;
    const std::string temporary = output + ".tmp";
    const std::string directory = parent_of(output);
    sl_result result = fs::host_create_directories(directory.c_str());
    uint64_t size = 0;
    if (result == SL_OK)
        result = write_package(temporary, size);
    if (result == SL_OK)
        result = fs::host_rename(temporary.c_str(), output.c_str());
    if (result != SL_OK) {
        (void)fs::host_remove(temporary.c_str());
        return result;
    }
    result = fs::host_sync_directory(directory.c_str());
    if (result == SL_OK && stats)
        *stats = sl_import_stats{static_cast<uint32_t>(entries.size()), converted, reused, size};
    return result;
}

sl_result sl_import_begin(const sl_import_desc* desc, sl_import** out) {
    if (!desc || !out || !desc->source || !desc->source[0] || !desc->output || !desc->output[0] || !desc->cache ||
        !desc->cache[0] || !package::valid_importer_id(desc->importer))
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    sl_import* imp = nullptr;
    try {
        imp = new sl_import;
        imp->output = desc->output;
        imp->cache = desc->cache;
        imp->importer = desc->importer;
        imp->importer_version = desc->importer_version;
        sl_result result = imp->open_source(desc->source);
        if (result == SL_OK)
            result = fs::host_create_directories(desc->cache);
        if (result != SL_OK) {
            delete imp;
            return result;
        }
    } catch (const std::bad_alloc&) {
        delete imp;
        return SL_ERROR_OUT_OF_MEMORY;
    }
    *out = imp;
    return SL_OK;
}

sl_result sl_import_add(sl_import* imp, const sl_import_entry* entry) {
    if (!imp)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_result result = SL_ERROR_INVALID_ARGUMENT;
    try {
        if (entry)
            result = imp->add(*entry);
    } catch (const std::bad_alloc&) { result = SL_ERROR_OUT_OF_MEMORY; }
    if (result != SL_OK && imp->failure == SL_OK)
        imp->failure = result;
    return result;
}

sl_result sl_import_write(sl_import_output* out, const void* data, size_t size) {
    if (!out || (!data && size))
        return SL_ERROR_INVALID_ARGUMENT;
    if (out->failure != SL_OK)
        return out->failure;
    try {
        const auto* bytes = static_cast<const uint8_t*>(data);
        out->bytes.insert(out->bytes.end(), bytes, bytes + size);
    } catch (const std::bad_alloc&) { out->failure = SL_ERROR_OUT_OF_MEMORY; } catch (const std::length_error&) {
        out->failure = SL_ERROR_OUT_OF_MEMORY;
    }
    return out->failure;
}

sl_result sl_import_finish(sl_import* imp, sl_import_stats* stats) {
    if (!imp)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_result result = SL_ERROR_OUT_OF_MEMORY;
    try {
        result = imp->finish(stats);
    } catch (const std::bad_alloc&) { (void)fs::host_remove((imp->output + ".tmp").c_str()); }
    delete imp;
    return result;
}

void sl_import_abort(sl_import* imp) { delete imp; }

sl_result sl_import_get_source_info(const sl_import* imp, sl_import_source_info* info) {
    if (!imp || !info)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_import_source_info out{};
    std::memcpy(out.id, imp->id.data(), std::min(imp->id.size(), sizeof out.id - 1));
    out.disc_number = imp->disc_number;
    out.revision = imp->revision;
    out.kind = imp->disc ? SL_IMPORT_SOURCE_IMAGE : SL_IMPORT_SOURCE_DIRECTORY;
    *info = out;
    return SL_OK;
}

uint32_t sl_import_source_count(const sl_import* imp) { return imp ? static_cast<uint32_t>(imp->listing.size()) : 0; }

sl_result sl_import_source_file(const sl_import* imp, uint32_t index, sl_import_file* file) {
    if (!imp || !file || index >= imp->listing.size())
        return SL_ERROR_INVALID_ARGUMENT;
    *file = sl_import_file{imp->listing[index].path.c_str(), imp->listing[index].size};
    return SL_OK;
}

sl_result sl_import_source_find(const sl_import* imp, const char* path, uint32_t* index) {
    if (!imp || !path || !index)
        return SL_ERROR_INVALID_ARGUMENT;
    try {
        uint32_t file = 0;
        const sl_result result = imp->locate(path, file);
        if (result == SL_OK)
            *index = file;
        return result;
    } catch (const std::bad_alloc&) { return SL_ERROR_OUT_OF_MEMORY; }
}

sl_result sl_import_source_read(sl_import* imp, const char* path, uint64_t offset, void* buffer, size_t size) {
    if (!imp || !path || (!buffer && size))
        return SL_ERROR_INVALID_ARGUMENT;
    try {
        uint32_t file = 0;
        const sl_result result = imp->locate(path, file);
        if (result != SL_OK)
            return result;
        const SourceFile& found = imp->listing[file];
        if (offset > found.size || size > found.size - offset)
            return SL_ERROR_INVALID_ARGUMENT;
        fs::HostFile host;
        return imp->read_file(found, host, offset, buffer, size);
    } catch (const std::bad_alloc&) { return SL_ERROR_OUT_OF_MEMORY; }
}

sl_result sl_import_verify(sl_import* imp, const sl_import_check* checks, uint32_t count,
                           sl_import_check_result* results) {
    if (!imp || (!checks && count))
        return SL_ERROR_INVALID_ARGUMENT;
    try {
        return imp->verify(checks, count, results);
    } catch (const std::bad_alloc&) { return SL_ERROR_OUT_OF_MEMORY; }
}

sl_result sl_import_add_copy(sl_import* imp, const char* path, const sl_import_input* input) {
    if (!imp)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_result result = SL_ERROR_INVALID_ARGUMENT;
    try {
        if (input)
            result = imp->add_copy(path, *input);
    } catch (const std::bad_alloc&) { result = SL_ERROR_OUT_OF_MEMORY; }
    if (result != SL_OK && imp->failure == SL_OK)
        imp->failure = result;
    return result;
}
