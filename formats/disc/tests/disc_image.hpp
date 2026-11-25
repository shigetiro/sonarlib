// SPDX-License-Identifier: GPL-3.0-or-later
// A synthetic GameCube image for the tests that read discs: formats/disc's own, and the importer's
// (tests/unit/tools/import_test.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace disc_image {

inline void put32(std::vector<unsigned char>& image, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        image[at + static_cast<size_t>(i)] = static_cast<unsigned char>(value >> (24 - 8 * i));
}

struct Entry {
    unsigned char kind; // 0 file, 1 directory
    const char* name;
    uint32_t a, b; // file: offset, size; directory: parent, next
};

inline constexpr size_t fst_at = 0x4000;

// A GameCube image: the header, an apploader of 0x20 + 0x100 + 0x20 bytes, a DOL at 0x3000 whose sections end at
// 0x380, and this table at 0x4000:
//
//   0 (root)          next 6
//   1 opening.bnr     0x20 bytes at 0x5000
//   2 Data/           next 5
//   3   Forest.ARC    0x40 bytes at 0x5100
//   4   empty.bin     0 bytes
//   5 last.bin        0x10 bytes at 0x5200
inline const std::vector<Entry> standard_entries = {
    {1, "", 0, 6},          {0, "opening.bnr", 0x5000, 0x20}, {1, "Data", 0, 5}, {0, "Forest.ARC", 0x5100, 0x40},
    {0, "empty.bin", 0, 0}, {0, "last.bin", 0x5200, 0x10},
};

inline std::vector<unsigned char> make_image(const std::vector<Entry>& entries = standard_entries) {
    std::vector<unsigned char> image(0x5210);
    std::memcpy(image.data(), "SLTE01", 6);
    image[6] = 0; // disc number
    image[7] = 2; // revision
    put32(image, 0x1c, 0xc2339f3du);
    std::strcpy(reinterpret_cast<char*>(image.data() + 0x20), "Sonar Test Disc");
    put32(image, 0x420, 0x3000);
    put32(image, 0x2440 + 0x14, 0x100);
    put32(image, 0x2440 + 0x18, 0x20);
    put32(image, 0x3000 + 0x00, 0x100); // text 0
    put32(image, 0x3000 + 0x90, 0x200);
    put32(image, 0x3000 + 0x1c, 0x300); // data 0
    put32(image, 0x3000 + 0xac, 0x80);

    std::string names;
    std::vector<uint32_t> name_offsets;
    for (const Entry& e : entries) {
        name_offsets.push_back(static_cast<uint32_t>(names.size()));
        names += e.name;
        names += '\0';
    }
    const size_t fst_size = entries.size() * 12 + names.size();
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t at = fst_at + 12 * i;
        put32(image, at, name_offsets[i]);
        image[at] = entries[i].kind;
        put32(image, at + 4, entries[i].a);
        put32(image, at + 8, entries[i].b);
    }
    std::memcpy(image.data() + fst_at + entries.size() * 12, names.data(), names.size());
    put32(image, 0x424, fst_at);
    put32(image, 0x428, static_cast<uint32_t>(fst_size));
    for (uint32_t i = 0; i < 0x40; ++i)
        image[0x5100 + i] = static_cast<unsigned char>(i);
    return image;
}

} // namespace disc_image
