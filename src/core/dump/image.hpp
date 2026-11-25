// SPDX-License-Identifier: GPL-3.0-or-later
// Where the image holding sonarlib keeps its writable data, for state dumps, its read-only and initialized data
// (mem.h, sl_mem_image_data) and its zero-initialized data (sl_mem_image_zero_data). Linked to the shared libsonar,
// that image is libsonar, not the game's executable: a known gap, to fix.
#pragma once

#include "dump/format.hpp"

#include <cstddef>
#include <cstdint>

namespace sonar::dump {

struct AddressRange {
    uint64_t address; // link address
    uint64_t size;
};

struct ImageLayout {
    uint64_t load_bias = 0; // run-time address minus link address
    uint64_t start = 0;     // the lowest link address the image loads, and the end of the highest
    uint64_t end = 0;
    AddressRange writable[max_writable_ranges] = {};
    uint32_t writable_count = 0;
    // The loadable segments without execute permission, each for its file size, so without a zero-filled tail:
    // the image's read-only and initialized data (sl_mem_image_data). A segment past the last slot is not counted.
    AddressRange data[max_writable_ranges] = {};
    uint32_t data_count = 0;
    // The same segments' zero-filled tails, from file size to memory size: the image's zero-initialized data
    // (sl_mem_image_zero_data). A tail past the last slot is not counted.
    AddressRange zero_data[max_writable_ranges] = {};
    uint32_t zero_data_count = 0;
    uint32_t build_id_size = 0;
    uint8_t build_id[max_build_id] = {};
};

// The layout of the image holding sonarlib's own code: the executable, or the shared library sonarlib is linked
// into. False where the host gives no way to read it (only ELF hosts do so far). Any thread.
bool image_layout(ImageLayout& out);

// Copies bytes the game may be writing, or that a sanitizer marks unreadable (ASan's red zones around globals),
// without the sanitizer's checks. Any thread.
void raw_copy(void* dst, const void* src, size_t size);

} // namespace sonar::dump
