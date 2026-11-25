// SPDX-License-Identifier: GPL-3.0-or-later
// sonar::import (sonar/import.h): reads the player's disc, runs a port's conversions, keeps their outputs in a cache
// keyed by what made them, and writes the package fs mounts (src/core/fs/package_format.hpp).
#include <sonar/import.h>

#include "fs/host_io.hpp"
#include "fs/package_format.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/base/sha1.h>
#include <sonar/fmt/disc/disc.h>

#include <algorithm>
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

// One input as an add found and read it.
struct Input {
    std::string found; // the disc path, as the disc spells it
    uint64_t offset;
    std::vector<uint8_t> bytes;
};

// What finish needs of an added entry.
struct Added {
    std::string path;
    std::string recipe;
    uint32_t recipe_version;
    std::string cache_file;
    uint64_t size;
    uint64_t hash;
    std::string provenance; // its "entry" line and "input" lines
};

// Finds the directory entry equal to a component under ASCII folding: the byte-wise smallest when several are, as
// fs's case-insensitive mounts choose.
struct FoldMatch {
    std::string want;
    std::string best;
    bool found = false;

    static bool visit(void* user, const char* name, bool) {
        auto& self = *static_cast<FoldMatch*>(user);
        if (folded(name) != self.want)
            return true;
        if (!self.found || std::strcmp(name, self.best.c_str()) < 0) {
            self.best = name;
            self.found = true;
        }
        return true;
    }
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
    std::string files; // the directory's files/
    std::string id;
    unsigned disc_number = 0;
    unsigned revision = 0;

    std::vector<Added> entries;
    std::set<std::string> folded_paths;       // the entries' paths, folded
    std::set<std::string> folded_directories; // the directories of the entries' paths, folded
    sl_result failure = SL_OK;
    uint32_t converted = 0;
    uint32_t reused = 0;

    ~sl_import() { sl_disc_close(disc); }

    sl_result open_source(const char* source);
    sl_result add(const sl_import_entry& entry);
    sl_result finish(sl_import_stats* stats);

  private:
    sl_result find_input(const sl_import_input& input, Input& out);
    sl_result write_package(const std::string& temporary, uint64_t& size);
};

sl_result sl_import::open_source(const char* source) {
    const fs::HostKind kind = fs::host_stat(source).kind;
    if (kind == fs::HostKind::missing)
        return SL_ERROR_NOT_FOUND;
    if (kind == fs::HostKind::file) {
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
        return SL_OK;
    }
    const std::string root = source;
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
    files = root + "/files";
    return SL_OK;
}

// Finds an input on the disc and reads its range.
sl_result sl_import::find_input(const sl_import_input& input, Input& out) {
    if (!input.path)
        return SL_ERROR_INVALID_ARGUMENT;
    // The path's components, "." and ".." resolved as the disc's own lookup resolves them.
    std::vector<std::string> parts;
    for (const char* p = input.path; *p != '\0';) {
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

    uint64_t file_size = 0;
    uint32_t index = 0;
    std::string host;
    if (disc) {
        std::string path;
        for (const std::string& part : parts)
            path += (path.empty() ? "" : "/") + part;
        sl_disc_entry entry;
        if (sl_disc_find(disc, path.c_str(), &index) != SL_DISC_OK ||
            sl_disc_entry_get(disc, index, &entry) != SL_DISC_OK || entry.is_directory)
            return SL_ERROR_NOT_FOUND;
        size_t length = 0;
        (void)sl_disc_entry_path(disc, index, nullptr, 0, &length);
        out.found.resize(length + 1);
        if (sl_disc_entry_path(disc, index, out.found.data(), out.found.size(), nullptr) != SL_DISC_OK)
            return SL_ERROR_IO;
        out.found.resize(length);
        file_size = entry.size;
    } else {
        host = files;
        for (size_t i = 0; i < parts.size(); ++i) {
            const bool last = i + 1 == parts.size();
            const fs::HostKind want = last ? fs::HostKind::file : fs::HostKind::directory;
            std::string name = parts[i];
            if (fs::host_stat((host + "/" + name).c_str()).kind != want) {
                FoldMatch match{folded(name), {}};
                if (fs::host_list(host.c_str(), &FoldMatch::visit, &match) != SL_OK || !match.found)
                    return SL_ERROR_NOT_FOUND;
                name = match.best;
            }
            const fs::HostEntry found = fs::host_stat((host + "/" + name).c_str());
            if (found.kind != want)
                return SL_ERROR_NOT_FOUND;
            host += "/" + name;
            out.found += (out.found.empty() ? "" : "/") + name;
            file_size = found.size;
        }
    }
    if (has_control(out.found))
        return SL_ERROR_INVALID_ARGUMENT;
    if (input.offset > file_size || input.size > file_size - input.offset)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint64_t size = input.size ? input.size : file_size - input.offset;
    if (size > SIZE_MAX)
        return SL_ERROR_OUT_OF_MEMORY;
    out.offset = input.offset;
    out.bytes.resize(static_cast<size_t>(size));
    size_t read = 0;
    if (disc) {
        if (sl_disc_read_file(disc, index, input.offset, out.bytes.data(), out.bytes.size(), &read) != SL_DISC_OK)
            return SL_ERROR_IO;
    } else {
        fs::HostFile file;
        if (file.open_read(host.c_str()) != SL_OK ||
            file.read_at(input.offset, out.bytes.data(), out.bytes.size(), &read) != SL_OK)
            return SL_ERROR_IO;
    }
    return read == out.bytes.size() ? SL_OK : SL_ERROR_IO;
}

sl_result sl_import::add(const sl_import_entry& entry) {
    // 1. The path, refused when fs would refuse it or it would be both a file and a directory.
    if (!entry.path)
        return SL_ERROR_INVALID_ARGUMENT;
    const std::string virtual_path = std::string("package:") + entry.path;
    fs::VirtualPath parsed;
    if (fs::parse_virtual_path(virtual_path.c_str(), parsed) != SL_OK || parsed.rel_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const std::string path(parsed.rel, parsed.rel_size);
    const std::string folded_path = folded(path);
    if (folded_paths.count(folded_path) || folded_directories.count(folded_path))
        return SL_ERROR_INVALID_ARGUMENT;
    for (size_t at = folded_path.find('/'); at != std::string::npos; at = folded_path.find('/', at + 1)) {
        if (folded_paths.count(folded_path.substr(0, at)))
            return SL_ERROR_INVALID_ARGUMENT;
    }
    if (has_control(path) || !entry.convert || !valid_recipe(entry.recipe) || (entry.input_count && !entry.inputs))
        return SL_ERROR_INVALID_ARGUMENT;

    // 2. The inputs.
    std::vector<Input> inputs(entry.input_count);
    for (uint32_t i = 0; i < entry.input_count; ++i) {
        const sl_result result = find_input(entry.inputs[i], inputs[i]);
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
    char key_hex[2 * SL_SHA1_SIZE + 1];
    sl_sha1_digest(&key_state, key);
    sl_sha1_hex(key, key_hex);

    Added added{path, entry.recipe, entry.recipe_version, cache + "/" + key_hex, 0, 0, {}};
    added.provenance = "entry\t" + path + "\t" + entry.recipe + "\t" + std::to_string(entry.recipe_version) + "\n";
    for (const Input& input : inputs) {
        unsigned char digest[SL_SHA1_SIZE];
        char hex[2 * SL_SHA1_SIZE + 1];
        sl_sha1(input.bytes.data(), input.bytes.size(), digest);
        sl_sha1_hex(digest, hex);
        added.provenance += "input\t" + input.found + "\t" + std::to_string(input.offset) + "\t" +
                            std::to_string(input.bytes.size()) + "\t" + hex + "\n";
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
        sl_result result = entry.convert(entry.user, pointers.data(), sizes.data(), &converted_output);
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

    folded_paths.insert(folded_path);
    for (size_t at = folded_path.find('/'); at != std::string::npos; at = folded_path.find('/', at + 1))
        folded_directories.insert(folded_path.substr(0, at));
    entries.push_back(std::move(added));
    return SL_OK;
}

// Writes the package to `temporary`, flushed to the disk.
sl_result sl_import::write_package(const std::string& temporary, uint64_t& size) {
    std::sort(entries.begin(), entries.end(), [](const Added& a, const Added& b) { return a.path < b.path; });

    // The layout, then the tables: the entry table, the names and the provenance.
    const uint64_t names_offset = package::header_size + uint64_t{package::entry_size} * entries.size();
    std::string names;
    std::string provenance =
        "source\t" + id + "\t" + std::to_string(disc_number) + "\t" + std::to_string(revision) + "\n";
    for (const Added& added : entries) {
        names += added.path;
        names.push_back('\0');
        provenance += added.provenance;
    }
    const uint64_t provenance_offset = names_offset + names.size();
    uint64_t end = provenance_offset + provenance.size();
    std::vector<uint8_t> tables(static_cast<size_t>(names_offset) - package::header_size);
    std::vector<uint64_t> offsets(entries.size());
    uint64_t name_at = names_offset;
    for (size_t i = 0; i < entries.size(); ++i) {
        const Added& added = entries[i];
        offsets[i] = package::align_data(end);
        package::store_entry(
            package::Entry{name_at, static_cast<uint32_t>(added.path.size()), offsets[i], added.size, added.hash},
            tables.data() + i * package::entry_size);
        name_at += added.path.size() + 1;
        end = offsets[i] + added.size;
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

    fs::HostFile file;
    sl_result result = file.open_write(temporary.c_str());
    if (result == SL_OK)
        result = file.write_at(0, header_bytes, sizeof header_bytes);
    if (result == SL_OK)
        result = file.write_at(package::header_size, tables.data(), tables.size());
    // Each entry from its cache file, checked again, after the zeros of its gap.
    const uint8_t zeros[package::data_alignment] = {};
    uint64_t written = package::header_size + tables.size();
    for (size_t i = 0; i <= entries.size() && result == SL_OK; ++i) {
        const uint64_t offset = i < entries.size() ? offsets[i] : end;
        if (offset > written)
            result = file.write_at(written, zeros, static_cast<size_t>(offset - written));
        if (result != SL_OK || i == entries.size())
            break;
        sonar::ByteBuffer cached;
        result = fs::host_read_file(entries[i].cache_file.c_str(), cached);
        if (result != SL_OK)
            break;
        if (cached.size() != cache_hash_size + entries[i].size || sl_load_le64(cached.data()) != entries[i].hash ||
            sl_hash_xxh3(cached.data() + cache_hash_size, cached.size() - cache_hash_size, 0) != entries[i].hash) {
            result = SL_ERROR_IO;
            break;
        }
        result = file.write_at(offset, cached.data() + cache_hash_size, cached.size() - cache_hash_size);
        written = offset + entries[i].size;
    }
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
