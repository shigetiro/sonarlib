// SPDX-License-Identifier: GPL-3.0-or-later
// The user's files a render feature reads from its folder of user:, by the game's ID: texture packs in user:textures
// and the scene's rule files in user:classes. The game's ID, a folder's walk and a file's read, shared by both.
//
// Threads: user_files_set_game_id at sl_init and sl_shutdown; the rest on any thread, a walk and its listings on
// one.
#pragma once

#include <sonar/base/vector.hpp>

#include <atomic>
#include <cstdint>
#include <string_view>

namespace sonar::render {

// The game's ID the folders are found by (sl_init_desc.game_id), copied; NULL clears it. False, clearing it, for an
// ID that is not 1 to 15 ASCII letters and digits, which name a folder.
bool user_files_set_game_id(const char* id);
// The ID, NUL-terminated; empty while none is set.
void user_files_game_id(char (&out)[16]);

// Whether text ends in suffix, a lowercase one, in any case.
bool ends_with_folded(std::string_view text, std::string_view suffix);

// What a walk of a folder finds: every file whose name ends in one of the suffixes, lowercase ones matched in any
// case, at any depth to 32 folders, each one's path from the root NUL-terminated in chars. Stopped when serial,
// if given, no longer reads wanted.
struct UserWalk {
    static constexpr uint32_t max_depth = 32;

    Vector<char> chars;
    Vector<uint32_t> files; // offsets in chars
    const std::string_view* suffixes = nullptr;
    uint32_t suffix_count = 0;
    const std::atomic<uint64_t>* serial = nullptr;
    uint64_t wanted = 0;

    bool stopped() const { return serial && serial->load(std::memory_order_relaxed) != wanted; }

    // path holds the directory, size bytes of it, in a buffer of SL_FS_PATH_SIZE; root_size of them are the root's.
    // False when stopped or memory ran out.
    bool directory(char* path, size_t size, size_t root_size, uint32_t depth);
    // Walks root, a NUL-terminated path shorter than SL_FS_PATH_SIZE: as directory.
    bool walk(const char* root);

    std::string_view file(uint32_t i) const { return chars.data() + files[i]; }
    // Sorts files by the byte order of their paths.
    void sort();
};

// Reads a whole file of at most 1 GiB into out; false with why, a phrase, otherwise.
bool read_user_file(const char* path, Vector<uint8_t>& out, const char** why);

} // namespace sonar::render
