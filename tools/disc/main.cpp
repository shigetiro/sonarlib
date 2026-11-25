// SPDX-License-Identifier: GPL-3.0-or-later
// sl-disc: the bring-your-own build's first steps: show what a disc image is, verify it against
// the IDs, revisions and hashes a port declares, and extract it in the layout decompilation builds read.
#include "tool_options.hpp"

#include <sonar/base/sha1.h>
#include <sonar/fmt/disc/disc.h>

#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr std::string_view usage_text =
    "usage: sl-disc info IMAGE\n"
    "       sl-disc verify IMAGE --id ID [--revision N] [--sha1 PATH=DIGEST]...\n"
    "       sl-disc extract IMAGE DIRECTORY\n"
    "\n"
    "info     prints the disc's ID, revision, name, system areas and files.\n"
    "verify   checks the disc's ID (such as GAFE01) and revision, and the SHA-1 of each file named,\n"
    "         and prints what differs. PATH is a file on the disc, or sys/main.dol, sys/boot.bin,\n"
    "         sys/bi2.bin, sys/apploader.img or sys/fst.bin for a system area. Several --id and\n"
    "         --revision options accept any of them. Exits 1 when the image does not match.\n"
    "extract  writes the system areas to DIRECTORY/sys and the files to DIRECTORY/files, the layout\n"
    "         Dolphin and decomp-toolkit read.\n";

void usage() { std::fwrite(usage_text.data(), 1, usage_text.size(), stderr); }

struct HostFile {
    std::FILE* file = nullptr;
    ~HostFile() {
        if (file)
            std::fclose(file);
    }
};

int read_host(void* user, uint64_t offset, void* buffer, size_t size) {
    std::FILE* file = static_cast<HostFile*>(user)->file;
#if defined(_WIN32)
    if (_fseeki64(file, static_cast<__int64>(offset), SEEK_SET) != 0)
        return 0;
#else
    if (fseeko(file, static_cast<off_t>(offset), SEEK_SET) != 0)
        return 0;
#endif
    return std::fread(buffer, 1, size, file) == size;
}

// An opened image, closed when it goes out of scope.
struct Image {
    HostFile host;
    sl_disc* disc = nullptr;
    ~Image() { sl_disc_close(disc); }

    bool open(const char* path) {
        host.file = std::fopen(path, "rb");
        std::error_code error;
        const uintmax_t size = fs::file_size(path, error);
        if (!host.file || error) {
            std::fprintf(stderr, "sl-disc: cannot read %s\n", path);
            return false;
        }
        const sl_disc_source source{.read = read_host, .user = &host, .size = static_cast<uint64_t>(size)};
        sl_disc_format format = SL_DISC_FORMAT_UNKNOWN;
        sl_disc_identify(&source, &format);
        const sl_disc_result result = sl_disc_open(&source, &disc);
        if (result == SL_DISC_OK)
            return true;
        static constexpr const char* format_names[] = {"unknown", "GameCube", "Wii",  "RVZ", "WIA",
                                                       "GCZ",     "CISO",     "WBFS", "TGC"};
        if (result == SL_DISC_UNSUPPORTED)
            std::fprintf(stderr,
                         "sl-disc: %s is a %s image, which is not read yet; convert it to a plain ISO with Dolphin "
                         "or nodtool\n",
                         path, format_names[format]);
        else
            std::fprintf(stderr, "sl-disc: %s: %s\n", path, sl_disc_result_string(result));
        return false;
    }
};

// Calls fn(offset, size) for successive pieces of a range of the image, each read into buffer.
template <typename Fn>
bool read_range(const sl_disc* disc, uint64_t offset, uint64_t size, std::vector<unsigned char>& buffer, Fn fn) {
    buffer.resize(1u << 20);
    while (size != 0) {
        const size_t take = size < buffer.size() ? static_cast<size_t>(size) : buffer.size();
        if (sl_disc_read(disc, offset, buffer.data(), take) != SL_DISC_OK)
            return false;
        if (!fn(take))
            return false;
        offset += take;
        size -= take;
    }
    return true;
}

// The image range a verify or extract path names: a system area under sys/, or a file.
bool locate(const sl_disc* disc, const std::string& path, sl_disc_range& range) {
    for (int i = 0; sl_disc_get_system(disc, static_cast<sl_disc_system>(i), &range) == SL_DISC_OK; ++i)
        if (path == std::string("sys/") + sl_disc_system_name(static_cast<sl_disc_system>(i)))
            return true;
    uint32_t index = 0;
    sl_disc_entry entry;
    if (sl_disc_find(disc, path.c_str(), &index) != SL_DISC_OK ||
        sl_disc_entry_get(disc, index, &entry) != SL_DISC_OK || entry.is_directory)
        return false;
    range = {entry.offset, entry.size};
    return true;
}

int info(const char* path) {
    Image image;
    if (!image.open(path))
        return 2;
    const sl_disc_info* info = sl_disc_get_info(image.disc);
    std::printf("id         %s\nrevision   %u\ndisc       %u\nname       %s\n", info->id, info->revision,
                info->disc_number + 1u, info->name);
    sl_disc_range range;
    for (int i = 0; sl_disc_get_system(image.disc, static_cast<sl_disc_system>(i), &range) == SL_DISC_OK; ++i)
        std::printf("sys/%-14s 0x%09" PRIx64 " %10" PRIu64 " bytes\n",
                    sl_disc_system_name(static_cast<sl_disc_system>(i)), range.offset, range.size);
    char name[1024];
    for (uint32_t i = 1; i < info->entry_count; ++i) {
        sl_disc_entry entry;
        if (sl_disc_entry_get(image.disc, i, &entry) != SL_DISC_OK ||
            sl_disc_entry_path(image.disc, i, name, sizeof name, nullptr) != SL_DISC_OK)
            return 2;
        if (entry.is_directory)
            std::printf("%-19s %21s %s/\n", "", "", name);
        else
            std::printf("%-19s 0x%09" PRIx64 " %10" PRIu64 " %s\n", "", entry.offset, entry.size, name);
    }
    return 0;
}

int verify(const char* path, int argc, char** argv) {
    std::vector<std::string> ids;
    std::vector<unsigned> revisions;
    std::vector<std::pair<std::string, std::string>> hashes;
    for (int i = 0; i < argc; ++i) {
        const bool has_value = i + 1 < argc;
        if (std::strcmp(argv[i], "--id") == 0 && has_value) {
            ids.emplace_back(argv[++i]);
        } else if (std::strcmp(argv[i], "--revision") == 0 && has_value) {
            char* end = nullptr;
            const unsigned long value = std::strtoul(argv[++i], &end, 0);
            if (*end != '\0' || value > 255) {
                usage();
                return 2;
            }
            revisions.push_back(static_cast<unsigned>(value));
        } else if (std::strcmp(argv[i], "--sha1") == 0 && has_value) {
            const std::string spec = argv[++i];
            const size_t equals = spec.rfind('=');
            unsigned char digest[SL_SHA1_SIZE];
            if (equals == std::string::npos || !sl_sha1_parse(spec.c_str() + equals + 1, digest)) {
                usage();
                return 2;
            }
            char text[2 * SL_SHA1_SIZE + 1];
            sl_sha1_hex(digest, text);
            hashes.emplace_back(spec.substr(0, equals), text);
        } else {
            usage();
            return 2;
        }
    }
    if (ids.empty()) {
        usage();
        return 2;
    }
    Image image;
    if (!image.open(path))
        return 2;
    const sl_disc_info* info = sl_disc_get_info(image.disc);
    bool ok = false;
    for (const std::string& id : ids)
        ok = ok || id == info->id;
    bool revision_ok = revisions.empty();
    for (const unsigned revision : revisions)
        revision_ok = revision_ok || revision == info->revision;
    if (!ok || !revision_ok) {
        std::fprintf(stderr, "sl-disc: %s is %s revision %u, which this port does not support\n", path, info->id,
                     info->revision);
        return 1;
    }
    std::vector<unsigned char> buffer;
    for (const auto& [file, want] : hashes) {
        sl_disc_range range;
        if (!locate(image.disc, file, range)) {
            std::fprintf(stderr, "sl-disc: %s has no file %s\n", path, file.c_str());
            ok = false;
            continue;
        }
        sl_sha1_state state;
        sl_sha1_reset(&state);
        if (!read_range(image.disc, range.offset, range.size, buffer, [&](size_t n) {
                sl_sha1_update(&state, buffer.data(), n);
                return true;
            })) {
            std::fprintf(stderr, "sl-disc: cannot read %s from %s\n", file.c_str(), path);
            return 2;
        }
        unsigned char digest[SL_SHA1_SIZE];
        char got[2 * SL_SHA1_SIZE + 1];
        sl_sha1_digest(&state, digest);
        sl_sha1_hex(digest, got);
        if (want != got) {
            std::fprintf(stderr, "sl-disc: %s: %s has SHA-1 %s, not %s\n", path, file.c_str(), got, want.c_str());
            ok = false;
        }
    }
    if (!ok)
        return 1;
    std::printf("%s: %s revision %u verified\n", path, info->id, info->revision);
    return 0;
}

bool write_range(const sl_disc* disc, const sl_disc_range& range, const fs::path& out,
                 std::vector<unsigned char>& buffer) {
    std::FILE* file = std::fopen(out.string().c_str(), "wb");
    if (!file) {
        std::fprintf(stderr, "sl-disc: cannot write %s: %s\n", out.string().c_str(), std::strerror(errno));
        return false;
    }
    const bool ok = read_range(disc, range.offset, range.size, buffer,
                               [&](size_t n) { return std::fwrite(buffer.data(), 1, n, file) == n; });
    const bool closed = std::fclose(file) == 0;
    if (!ok || !closed)
        std::fprintf(stderr, "sl-disc: writing %s failed\n", out.string().c_str());
    return ok && closed;
}

int extract(const char* path, const char* directory) {
    Image image;
    if (!image.open(path))
        return 2;
    const sl_disc_info* info = sl_disc_get_info(image.disc);
    const fs::path root(directory);
    std::error_code error;
    fs::create_directories(root / "sys", error);
    fs::create_directories(root / "files", error);
    if (error) {
        std::fprintf(stderr, "sl-disc: cannot create %s: %s\n", directory, error.message().c_str());
        return 2;
    }
    std::vector<unsigned char> buffer;
    sl_disc_range range;
    for (int i = 0; sl_disc_get_system(image.disc, static_cast<sl_disc_system>(i), &range) == SL_DISC_OK; ++i)
        if (!write_range(image.disc, range, root / "sys" / sl_disc_system_name(static_cast<sl_disc_system>(i)), buffer))
            return 2;
    char name[1024];
    for (uint32_t i = 1; i < info->entry_count; ++i) {
        sl_disc_entry entry;
        if (sl_disc_entry_get(image.disc, i, &entry) != SL_DISC_OK ||
            sl_disc_entry_path(image.disc, i, name, sizeof name, nullptr) != SL_DISC_OK)
            return 2;
        // A name that would leave the directory is refused rather than written.
        const fs::path relative = fs::path(name).lexically_normal();
        if (relative.empty() || relative.is_absolute() || *relative.begin() == "..") {
            std::fprintf(stderr, "sl-disc: %s names %s, outside the disc\n", path, name);
            return 2;
        }
        const fs::path out = root / "files" / relative;
        if (entry.is_directory) {
            fs::create_directories(out, error);
            if (error) {
                std::fprintf(stderr, "sl-disc: cannot create %s: %s\n", out.string().c_str(), error.message().c_str());
                return 2;
            }
        } else if (!write_range(image.disc, {entry.offset, entry.size}, out, buffer)) {
            return 2;
        }
    }
    std::printf("%s: extracted %s revision %u to %s\n", path, info->id, info->revision, directory);
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (const int status = sonar::tools::answer_standard_options(argc, argv, "sl-disc", usage_text); status >= 0)
        return status;
    if (argc >= 3 && std::strcmp(argv[1], "info") == 0 && argc == 3)
        return info(argv[2]);
    if (argc >= 3 && std::strcmp(argv[1], "verify") == 0)
        return verify(argv[2], argc - 3, argv + 3);
    if (argc == 4 && std::strcmp(argv[1], "extract") == 0)
        return extract(argv[2], argv[3]);
    usage();
    return 2;
}
