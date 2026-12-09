// SPDX-License-Identifier: GPL-3.0-or-later
// sl-package: lists, verifies and extracts a package, the native data a port's importer writes (sonar/import.h)
// and fs mounts (src/core/fs/package_format.hpp).
#include "fs/host_io.hpp"
#include "fs/package_format.hpp"
#include "fs/package_lz4.hpp"
#include "tool_options.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/sonar.h>

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = sonar::fs;
namespace package = sonar::fs::package;

constexpr std::string_view usage_text =
    "usage: sl-package list PACKAGE [--provenance] [--any-abi]\n"
    "       sl-package verify PACKAGE [--any-abi]\n"
    "       sl-package extract PACKAGE DIRECTORY [--any-abi]\n"
    "       sl-package pack INPUT OUTPUT [--any-abi] [--block-size KIB] [--exclude-ext EXT]...\n"
    "\n"
    "list     prints the importer, its version and the ABI the package was written for, then each\n"
    "         entry's data hash, size and path. --provenance adds the disc it was imported from, the\n"
    "         paths its importer left out with their reasons, and\n"
    "         each entry's recipe and inputs: offset, size, SHA-1 and disc path.\n"
    "verify   checks the package as a mount does, but for the importer it has no id or version to\n"
    "         compare with, and every entry's data hash. Exits 1 at the first failure, naming it.\n"
    "extract  writes each entry as a file under DIRECTORY.\n"
    "pack     writes a format v2 package at OUTPUT with seekable LZ4-block compression on compressible\n"
    "         entries, preserving the input package's ABI, importer metadata, hashes and provenance.\n"
    "         --exclude-ext omits entries whose path ends with EXT (case-insensitive, repeatable).\n";

void usage() { std::fwrite(usage_text.data(), 1, usage_text.size(), stderr); }

// An opened and checked package.
struct Package {
    fs::HostFile file;
    package::Index index;

    // Exits with 2 when the file cannot be opened and with 1 when it is not a good package, else 0.
    int open(const char* path, bool check_abi = true) {
        if (fs::host_stat(path).kind != fs::HostKind::file || file.open_read(path) != SL_OK) {
            std::fprintf(stderr, "sl-package: cannot read %s\n", path);
            return 2;
        }
        const char* failure = "";
        const sl_result result = package::read_index(file, nullptr, 0, index, &failure, check_abi);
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

int list(const char* path, bool provenance, bool check_abi) {
    Package pkg;
    if (const int status = pkg.open(path, check_abi))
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

int verify(const char* path, bool check_abi) {
    Package pkg;
    if (const int status = pkg.open(path, check_abi))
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

sl_result read_entry_uncompressed(const fs::HostFile& file, const package::Index::File& f, std::vector<uint8_t>& out) {
    if (f.data_size > SIZE_MAX)
        return SL_ERROR_OUT_OF_MEMORY;
    out.resize(static_cast<size_t>(f.data_size));
    if (f.data_size == 0)
        return SL_OK;
    if (f.flags == package::entry_flag_lz4_blocks) {
        package::BlockTable table;
        sl_result result = package::read_block_table(file, f, table);
        if (result != SL_OK)
            return result;
        sonar::ByteBuffer scratch;
        const uint32_t block_count = static_cast<uint32_t>(table.offsets.size() - 1);
        for (uint32_t b = 0; b < block_count; ++b) {
            size_t raw_len = 0;
            result = package::read_block(file, f, table, b, scratch, out.data() + size_t{b} * table.block_size,
                                         &raw_len);
            if (result != SL_OK)
                return result;
        }
        return SL_OK;
    }
    size_t read = 0;
    const sl_result result = file.read_at(f.data_offset, out.data(), out.size(), &read);
    return result == SL_OK && read == out.size() ? SL_OK : (result != SL_OK ? result : SL_ERROR_IO);
}

int extract(const char* path, const char* directory, bool check_abi) {
    Package pkg;
    if (const int status = pkg.open(path, check_abi))
        return status;
    std::vector<uint8_t> buffer(1 << 16);
    for (const package::Index::File& f : pkg.index.files) {
        const std::string out = std::string(directory) + "/" + std::string(f.path, f.path_size);
        const std::string parent = out.substr(0, out.find_last_of('/'));
        fs::HostFile file;
        sl_result result = fs::host_create_directories(parent.c_str());
        if (result == SL_OK)
            result = file.open_write(out.c_str());
        if (result == SL_OK && f.flags == package::entry_flag_lz4_blocks) {
            package::BlockTable table;
            result = package::read_block_table(pkg.file, f, table);
            if (result == SL_OK) {
                sonar::ByteBuffer raw_buf;
                sonar::ByteBuffer scratch;
                if (!raw_buf.resize(table.block_size))
                    result = SL_ERROR_OUT_OF_MEMORY;
                const uint32_t block_count = static_cast<uint32_t>(table.offsets.size() - 1);
                for (uint32_t b = 0; b < block_count && result == SL_OK; ++b) {
                    size_t raw_len = 0;
                    result = package::read_block(pkg.file, f, table, b, scratch, raw_buf.data(), &raw_len);
                    if (result == SL_OK)
                        result = file.write_at(uint64_t{b} * table.block_size, raw_buf.data(), raw_len);
                }
            }
        } else {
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
        }
        if (result != SL_OK) {
            std::fprintf(stderr, "sl-package: cannot write %s: %s\n", out.c_str(), sl_result_string(result));
            return 2;
        }
    }
    return 0;
}

// Compresses `raw` into a seekable LZ4-block payload if it saves at least 5% over `raw.size()`.
// Returns true and fills `out` with the compressed payload; returns false if the entry should be stored raw.
bool compress_entry_lz4(const std::vector<uint8_t>& raw, uint32_t block_size, std::vector<uint8_t>& out) {
    out.clear();
    if (raw.size() < 256)
        return false;
    const uint64_t block_count64 = (raw.size() + block_size - 1) / block_size;
    if (block_count64 == 0 || block_count64 > UINT32_MAX)
        return false;
    const uint32_t block_count = static_cast<uint32_t>(block_count64);
    const size_t header_bytes = 8 + size_t{block_count + 1} * 4;
    if (header_bytes >= raw.size())
        return false;

    std::vector<uint8_t> comp_buf(package::lz4_compress_bound(block_size));

    // Fast probe on large streaming media (>= 4 blocks): if neither block 0 nor block 1 saves >= 4%, skip.
    if (block_count >= 4) {
        size_t probe_raw = 0;
        size_t probe_comp = 0;
        for (uint32_t b = 0; b < 2; ++b) {
            const size_t off = size_t{b} * block_size;
            const size_t len = std::min<size_t>(block_size, raw.size() - off);
            const size_t c = package::lz4_compress_block(raw.data() + off, len, comp_buf.data(), comp_buf.size());
            probe_raw += len;
            probe_comp += (c > 0 && c < len) ? c : len;
        }
        if (probe_comp + probe_raw / 25 >= probe_raw)
            return false;
    }

    out.resize(header_bytes, 0);
    sl_store_le32(out.data(), block_size);
    sl_store_le32(out.data() + 4, block_count);
    std::vector<uint32_t> offsets(block_count + 1);
    offsets[0] = static_cast<uint32_t>(header_bytes);

    for (uint32_t b = 0; b < block_count; ++b) {
        const size_t off = size_t{b} * block_size;
        const size_t len = std::min<size_t>(block_size, raw.size() - off);
        const size_t c = package::lz4_compress_block(raw.data() + off, len, comp_buf.data(), comp_buf.size());
        if (c > 0 && c < len) {
            out.insert(out.end(), comp_buf.data(), comp_buf.data() + c);
        } else {
            out.insert(out.end(), raw.data() + off, raw.data() + off + len);
        }
        if (out.size() > UINT32_MAX || out.size() + raw.size() / 20 >= raw.size()) {
            out.clear();
            return false;
        }
        offsets[b + 1] = static_cast<uint32_t>(out.size());
    }
    for (uint32_t i = 0; i <= block_count; ++i)
        sl_store_le32(out.data() + 8 + size_t{i} * 4, offsets[i]);
    return true;
}

bool ends_with_icase(std::string_view text, std::string_view suffix) {
    if (suffix.size() > text.size())
        return false;
    const size_t off = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        auto a = static_cast<unsigned char>(text[off + i]);
        auto b = static_cast<unsigned char>(suffix[i]);
        if (a >= 'A' && a <= 'Z')
            a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

bool excluded_by_ext(std::string_view path, const std::vector<std::string>& exclude_exts) {
    for (const std::string& ext : exclude_exts) {
        if (ends_with_icase(path, ext))
            return true;
    }
    return false;
}

int pack(const char* in_path, const char* out_path, bool check_abi, uint32_t block_size,
         const std::vector<std::string>& exclude_exts) {
    Package pkg;
    if (const int status = pkg.open(in_path, check_abi))
        return status;
    const package::Header& ih = pkg.index.header;

    std::vector<size_t> kept;
    kept.reserve(pkg.index.files.size());
    for (size_t i = 0; i < pkg.index.files.size(); ++i) {
        const package::Index::File& f = pkg.index.files[i];
        if (!excluded_by_ext(std::string_view(f.path, f.path_size), exclude_exts))
            kept.push_back(i);
    }
    const size_t count = kept.size();
    const size_t excluded_count = pkg.index.files.size() - count;

    std::string out_names;
    std::string out_prov;
    uint64_t out_names_offset = ih.names_offset;
    uint64_t out_names_size = ih.names_size;
    uint64_t out_prov_offset = ih.provenance_offset;
    uint64_t out_prov_size = ih.provenance_size;
    if (excluded_count != 0) {
        out_names.reserve(static_cast<size_t>(ih.names_size));
        for (const size_t src_i : kept) {
            const package::Index::File& f = pkg.index.files[src_i];
            out_names.append(f.path, f.path_size);
            out_names.push_back('\0');
        }
        // Filter provenance entry/input blocks for excluded paths while keeping source and left lines.
        const std::vector<std::string_view> lines = provenance_lines(pkg.index);
        out_prov.reserve(static_cast<size_t>(ih.provenance_size));
        bool keep_inputs = true;
        for (const std::string_view line : lines) {
            if (line.substr(0, 6) == "entry\t") {
                const std::vector<std::string_view> fs = fields(line);
                keep_inputs = fs.empty() || !excluded_by_ext(fs[0], exclude_exts);
                if (!keep_inputs)
                    continue;
            } else if (line.substr(0, 6) == "input\t") {
                if (!keep_inputs)
                    continue;
            } else {
                keep_inputs = true;
            }
            out_prov.append(line.data(), line.size());
            out_prov.push_back('\n');
        }
        out_names_offset = package::header_size + uint64_t{count} * package::entry_size;
        out_names_size = out_names.size();
        out_prov_offset = out_names_offset + out_names_size;
        out_prov_size = out_prov.size();
    }

    const std::string out_str(out_path);
    const std::string temp_path = out_str + ".tmp";
    const size_t slash = out_str.find_last_of("/\\");
    const std::string parent = slash == std::string::npos ? "." : out_str.substr(0, slash == 0 ? 1 : slash);
    if (fs::host_create_directories(parent.c_str()) != SL_OK) {
        std::fprintf(stderr, "sl-package: cannot create directory %s\n", parent.c_str());
        return 2;
    }

    fs::HostFile out_file;
    if (out_file.open_write(temp_path.c_str()) != SL_OK) {
        std::fprintf(stderr, "sl-package: cannot write %s\n", temp_path.c_str());
        return 2;
    }

    const uint64_t tables_end = out_prov_offset + out_prov_size;
    std::vector<uint64_t> out_offsets(count, 0);
    std::vector<uint32_t> out_flags(count, 0);
    std::vector<uint64_t> out_stored(count, 0);
    const uint8_t zeros[package::data_alignment] = {};

    const unsigned hw = std::thread::hardware_concurrency();
    const unsigned workers = std::clamp(hw ? hw : 4u, 1u, 16u);
    uint64_t cursor = tables_end;
    size_t compressed_count = 0;
    sl_result write_err = SL_OK;

    // Process entries in bounded-memory batches so multi-GB packages never exhaust host RAM.
    size_t batch_start = 0;
    while (batch_start < count && write_err == SL_OK) {
        size_t batch_end = batch_start;
        uint64_t batch_bytes = 0;
        constexpr uint64_t batch_budget = 128ull << 20;
        while (batch_end < count &&
               (batch_end == batch_start || batch_bytes + pkg.index.files[kept[batch_end]].data_size <= batch_budget)) {
            batch_bytes += pkg.index.files[kept[batch_end]].data_size;
            ++batch_end;
        }
        const size_t n = batch_end - batch_start;

        struct PackedEntry {
            std::vector<uint8_t> bytes;
            uint32_t flags = 0;
            bool stream_copy = false;
            sl_result err = SL_OK;
        };
        std::vector<PackedEntry> packed(n);

        // Large entries (> 32 MiB) that don't benefit from batching into RAM are checked/streamed on one thread;
        // regular entries compress in parallel across workers.
        std::atomic<size_t> next_idx{0};
        const unsigned batch_workers = static_cast<unsigned>(std::min<size_t>(workers, n));
        std::vector<std::thread> threads;
        threads.reserve(batch_workers);
        for (unsigned w = 0; w < batch_workers; ++w) {
            threads.emplace_back([&] {
                for (;;) {
                    const size_t local = next_idx.fetch_add(1, std::memory_order_relaxed);
                    if (local >= n)
                        break;
                    const package::Index::File& f = pkg.index.files[kept[batch_start + local]];
                    PackedEntry& dst = packed[local];
                    // Very large already-uncompressed streaming media (> 32 MiB): probe first 2 blocks before
                    // reading the whole file into RAM.
                    if (f.flags == 0 && f.data_size > (32ull << 20)) {
                        std::vector<uint8_t> probe(size_t{block_size} * 2u);
                        size_t got = 0;
                        if (pkg.file.read_at(f.data_offset, probe.data(), probe.size(), &got) == SL_OK &&
                            got == probe.size()) {
                            std::vector<uint8_t> cbuf(package::lz4_compress_bound(block_size));
                            size_t c0 = package::lz4_compress_block(probe.data(), block_size, cbuf.data(), cbuf.size());
                            size_t c1 = package::lz4_compress_block(probe.data() + block_size, block_size, cbuf.data(),
                                                                    cbuf.size());
                            const size_t pcomp = ((c0 > 0 && c0 < block_size) ? c0 : block_size) +
                                                 ((c1 > 0 && c1 < block_size) ? c1 : block_size);
                            if (pcomp + probe.size() / 25 >= probe.size()) {
                                dst.flags = 0;
                                dst.stream_copy = true;
                                continue;
                            }
                        }
                    }
                    std::vector<uint8_t> raw;
                    dst.err = read_entry_uncompressed(pkg.file, f, raw);
                    if (dst.err != SL_OK)
                        continue;
                    if (sl_hash_xxh3(raw.data(), raw.size(), 0) != f.data_hash) {
                        dst.err = SL_ERROR_IO;
                        continue;
                    }
                    std::vector<uint8_t> comp;
                    if (compress_entry_lz4(raw, block_size, comp)) {
                        dst.bytes = std::move(comp);
                        dst.flags = package::entry_flag_lz4_blocks;
                    } else {
                        dst.bytes = std::move(raw);
                        dst.flags = 0;
                    }
                }
            });
        }
        for (std::thread& t : threads)
            t.join();

        std::vector<uint8_t> stream_buf;
        for (size_t local = 0; local < n && write_err == SL_OK; ++local) {
            const size_t idx = batch_start + local;
            const package::Index::File& f = pkg.index.files[kept[idx]];
            PackedEntry& pe = packed[local];
            if (pe.err != SL_OK) {
                write_err = pe.err;
                break;
            }
            const uint64_t aligned = package::align_data(cursor);
            if (aligned > cursor) {
                write_err = out_file.write_at(cursor, zeros, static_cast<size_t>(aligned - cursor));
                if (write_err != SL_OK)
                    break;
            }
            out_offsets[idx] = aligned;
            out_flags[idx] = pe.flags;
            if (pe.stream_copy) {
                if (stream_buf.empty())
                    stream_buf.resize(1u << 20);
                sl_hash_state hs;
                sl_hash_reset(&hs, 0);
                for (uint64_t done = 0; done < f.data_size && write_err == SL_OK;) {
                    const size_t take = static_cast<size_t>(std::min<uint64_t>(stream_buf.size(), f.data_size - done));
                    size_t got = 0;
                    write_err = pkg.file.read_at(f.data_offset + done, stream_buf.data(), take, &got);
                    if (write_err == SL_OK && got != take)
                        write_err = SL_ERROR_IO;
                    if (write_err == SL_OK) {
                        sl_hash_update(&hs, stream_buf.data(), take);
                        write_err = out_file.write_at(aligned + done, stream_buf.data(), take);
                    }
                    done += take;
                }
                if (write_err == SL_OK && sl_hash_digest(&hs) != f.data_hash)
                    write_err = SL_ERROR_IO;
                out_stored[idx] = f.data_size;
                cursor = aligned + f.data_size;
            } else {
                if (!pe.bytes.empty())
                    write_err = out_file.write_at(aligned, pe.bytes.data(), pe.bytes.size());
                out_stored[idx] = pe.bytes.size();
                if (pe.flags != 0)
                    ++compressed_count;
                cursor = aligned + pe.bytes.size();
                pe.bytes.clear();
                pe.bytes.shrink_to_fit();
            }
        }
        batch_start = batch_end;
    }

    if (write_err == SL_OK) {
        std::vector<uint8_t> tables;
        if (excluded_count == 0) {
            tables.assign(pkg.index.tables.data(), pkg.index.tables.data() + pkg.index.tables.size());
        } else {
            tables.resize(static_cast<size_t>(tables_end - package::header_size), 0);
            if (!out_names.empty())
                std::memcpy(tables.data() + static_cast<size_t>(out_names_offset - package::header_size),
                            out_names.data(), out_names.size());
            if (!out_prov.empty())
                std::memcpy(tables.data() + static_cast<size_t>(out_prov_offset - package::header_size),
                            out_prov.data(), out_prov.size());
        }
        uint64_t name_at = out_names_offset;
        for (size_t i = 0; i < count; ++i) {
            const package::Index::File& f = pkg.index.files[kept[i]];
            package::Entry e{};
            e.name_offset = name_at;
            e.name_size = static_cast<uint32_t>(f.path_size);
            e.data_offset = out_offsets[i];
            e.data_size = f.data_size;
            e.data_hash = f.data_hash;
            e.flags = out_flags[i];
            e.stored_size = out_flags[i] != 0 ? out_stored[i] : 0;
            package::store_entry(e, tables.data() + i * package::entry_size);
            name_at += f.path_size + 1;
        }

        package::Header oh = ih;
        oh.version = package::format_version_compressed;
        oh.entry_count = static_cast<uint32_t>(count);
        oh.names_offset = out_names_offset;
        oh.names_size = out_names_size;
        oh.provenance_offset = out_prov_offset;
        oh.provenance_size = out_prov_size;
        oh.file_size = cursor;
        oh.tables_hash = sl_hash_xxh3(tables.data(), tables.size(), 0);
        uint8_t header_bytes[package::header_size];
        package::store_header(oh, header_bytes);

        write_err = out_file.write_at(package::header_size, tables.data(), tables.size());
        if (write_err == SL_OK)
            write_err = out_file.write_at(0, header_bytes, sizeof header_bytes);
        if (write_err == SL_OK)
            write_err = out_file.sync();
    }
    out_file.close();
    if (write_err != SL_OK || fs::host_rename(temp_path.c_str(), out_path) != SL_OK) {
        (void)fs::host_remove(temp_path.c_str());
        std::fprintf(stderr, "sl-package: failed to pack %s -> %s: %s\n", in_path, out_path,
                     sl_result_string(write_err != SL_OK ? write_err : SL_ERROR_IO));
        return 1;
    }
    (void)fs::host_sync_directory(parent.c_str());
    const double pct = ih.file_size ? (100.0 * static_cast<double>(cursor) / static_cast<double>(ih.file_size)) : 100.0;
    if (excluded_count != 0) {
        std::printf("sl-package: packed %s -> %s (%" PRIu64 " -> %" PRIu64
                    " bytes, %.1f%%, %zu/%zu entries compressed, %zu excluded)\n",
                    in_path, out_path, ih.file_size, cursor, pct, compressed_count, count, excluded_count);
    } else {
        std::printf("sl-package: packed %s -> %s (%" PRIu64 " -> %" PRIu64 " bytes, %.1f%%, %zu/%zu entries compressed)\n",
                    in_path, out_path, ih.file_size, cursor, pct, compressed_count, count);
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (const int status = sonar::tools::answer_standard_options(argc, argv, "sl-package", usage_text); status >= 0)
        return status;
    if (argc < 3) {
        usage();
        return 2;
    }
    const char* cmd = argv[1];
    if (std::strcmp(cmd, "list") == 0) {
        bool provenance = false;
        bool check_abi = true;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--provenance") == 0)
                provenance = true;
            else if (std::strcmp(argv[i], "--any-abi") == 0)
                check_abi = false;
            else {
                usage();
                return 2;
            }
        }
        return list(argv[2], provenance, check_abi);
    }
    if (std::strcmp(cmd, "verify") == 0) {
        bool check_abi = true;
        for (int i = 3; i < argc; ++i) {
            if (std::strcmp(argv[i], "--any-abi") == 0)
                check_abi = false;
            else {
                usage();
                return 2;
            }
        }
        return verify(argv[2], check_abi);
    }
    if (std::strcmp(cmd, "extract") == 0 && argc >= 4) {
        bool check_abi = true;
        for (int i = 4; i < argc; ++i) {
            if (std::strcmp(argv[i], "--any-abi") == 0)
                check_abi = false;
            else {
                usage();
                return 2;
            }
        }
        return extract(argv[2], argv[3], check_abi);
    }
    if (std::strcmp(cmd, "pack") == 0 && argc >= 4) {
        bool check_abi = true;
        uint32_t block_size = package::default_lz4_block_size;
        std::vector<std::string> exclude_exts;
        for (int i = 4; i < argc; ++i) {
            if (std::strcmp(argv[i], "--any-abi") == 0) {
                check_abi = false;
            } else if (std::strcmp(argv[i], "--block-size") == 0 && i + 1 < argc) {
                const unsigned long kib = std::strtoul(argv[++i], nullptr, 10);
                const uint64_t bytes = uint64_t{kib} * 1024u;
                if (bytes < package::min_lz4_block_size || bytes > package::max_lz4_block_size ||
                    (bytes & (bytes - 1)) != 0) {
                    std::fprintf(stderr, "sl-package: --block-size must be a power of two between 4 and 1024 KiB\n");
                    return 2;
                }
                block_size = static_cast<uint32_t>(bytes);
            } else if (std::strcmp(argv[i], "--exclude-ext") == 0 && i + 1 < argc) {
                std::string ext = argv[++i];
                if (ext.empty()) {
                    usage();
                    return 2;
                }
                if (ext[0] != '.')
                    ext.insert(ext.begin(), '.');
                exclude_exts.push_back(std::move(ext));
            } else {
                usage();
                return 2;
            }
        }
        return pack(argv[2], argv[3], check_abi, block_size, exclude_exts);
    }
    usage();
    return 2;
}
