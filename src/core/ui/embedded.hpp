// SPDX-License-Identifier: GPL-3.0-or-later
// The files the overlay carries in the library instead of reading them: its fonts, markup and stylesheet. The table
// is generated at build time by cmake/scripts/embed.cmake, each file by its name, its bytes followed by a NUL its
// size does not count, so text reads as a C string.
#pragma once

#include <cstddef>
#include <cstring>

namespace sonar::ui {

struct EmbeddedFile {
    const char* name;
    const unsigned char* data;
    size_t size;
};

extern const EmbeddedFile embedded_files[];
extern const unsigned embedded_file_count;

// The file of that name, or nullptr.
inline const EmbeddedFile* find_embedded(const char* name) {
    for (unsigned i = 0; i < embedded_file_count; ++i)
        if (std::strcmp(embedded_files[i].name, name) == 0)
            return &embedded_files[i];
    return nullptr;
}

} // namespace sonar::ui
