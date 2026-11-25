// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/user_files.hpp"

#include <sonar/fs.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace sonar::render {
namespace {

std::mutex g_id_mutex;
char g_game_id[16] = {};

constexpr uint64_t max_file_bytes = uint64_t{1} << 30;

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// A directory's names, as sl_fs_list gives them, in byte order, kept until the walk has called fs again.
struct Listing {
    Vector<char> chars;
    Vector<uint32_t> names; // offsets of NUL-terminated names in chars
    Vector<uint8_t> directories;
    bool failed = false;

    static int visit(void* user, const char* name, int is_directory) {
        auto& self = *static_cast<Listing*>(user);
        const size_t length = std::strlen(name);
        const size_t at = self.chars.size();
        if (!self.chars.resize(at + length + 1) || !self.names.push_back(static_cast<uint32_t>(at)) ||
            !self.directories.push_back(is_directory ? 1 : 0)) {
            self.failed = true;
            return 1; // stop
        }
        std::memcpy(self.chars.data() + at, name, length + 1);
        return 0;
    }
};

} // namespace

bool user_files_set_game_id(const char* id) {
    std::lock_guard lock(g_id_mutex);
    std::memset(g_game_id, 0, sizeof g_game_id);
    if (!id)
        return true;
    size_t size = 0;
    for (; size < sizeof g_game_id && id[size]; ++size) {
        const char c = id[size];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
            return false;
    }
    if (size == 0 || size == sizeof g_game_id)
        return false;
    std::memcpy(g_game_id, id, size);
    return true;
}

void user_files_game_id(char (&out)[16]) {
    std::lock_guard lock(g_id_mutex);
    std::memcpy(out, g_game_id, sizeof out);
}

bool ends_with_folded(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size())
        return false;
    for (size_t i = 0; i < suffix.size(); ++i)
        if (lower(text[text.size() - suffix.size() + i]) != suffix[i])
            return false;
    return true;
}

bool UserWalk::directory(char* path, size_t size, size_t root_size, uint32_t depth) {
    Listing listing;
    if (sl_fs_list(path, &Listing::visit, &listing) != SL_OK)
        return true; // nothing there to read
    if (listing.failed)
        return false;
    for (size_t i = 0; i < listing.names.size(); ++i) {
        if (stopped())
            return false;
        const char* name = listing.chars.data() + listing.names[i];
        const size_t length = std::strlen(name);
        if (size + 1 + length >= SL_FS_PATH_SIZE)
            continue;
        path[size] = '/';
        std::memcpy(path + size + 1, name, length + 1);
        bool ok = true;
        if (listing.directories[i]) {
            if (depth < max_depth)
                ok = directory(path, size + 1 + length, root_size, depth + 1);
        } else {
            const std::string_view n(name, length);
            bool wanted_file = false;
            for (uint32_t s = 0; s < suffix_count && !wanted_file; ++s)
                wanted_file = ends_with_folded(n, suffixes[s]);
            if (wanted_file) {
                const size_t rel = root_size + 1, rel_size = size + 1 + length - rel;
                const size_t at = chars.size();
                ok = chars.resize(at + rel_size + 1) && files.push_back(static_cast<uint32_t>(at));
                if (ok)
                    std::memcpy(chars.data() + at, path + rel, rel_size + 1);
            }
        }
        path[size] = '\0';
        if (!ok)
            return false;
    }
    return true;
}

bool UserWalk::walk(const char* root) {
    char path[SL_FS_PATH_SIZE];
    const size_t size = std::strlen(root);
    if (size >= sizeof path)
        return true;
    std::memcpy(path, root, size + 1);
    return directory(path, size, size, 0);
}

void UserWalk::sort() {
    std::sort(files.begin(), files.end(), [&](uint32_t a, uint32_t b) {
        return std::string_view(chars.data() + a) < std::string_view(chars.data() + b);
    });
}

bool read_user_file(const char* path, Vector<uint8_t>& out, const char** why) {
    sl_file file{};
    if (sl_fs_open(path, 0, &file) != SL_OK) {
        *why = "it cannot be opened";
        return false;
    }
    uint64_t size = 0;
    size_t read = 0;
    bool ok = sl_fs_size(file, &size) == SL_OK;
    if (ok && size > max_file_bytes) {
        *why = "it is larger than 1 GiB";
        ok = false;
    } else if (ok && !out.resize(static_cast<size_t>(size))) {
        *why = "memory ran out";
        ok = false;
    } else if (ok && (sl_fs_read(file, 0, out.data(), out.size(), &read) != SL_OK || read != out.size())) {
        *why = "it cannot be read";
        ok = false;
    }
    (void)sl_fs_close(file);
    return ok;
}

} // namespace sonar::render
