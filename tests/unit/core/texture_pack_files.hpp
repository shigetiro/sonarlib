// SPDX-License-Identifier: GPL-3.0-or-later
// Files of Dolphin's texture packs, made by the texture pack tests: DDS files of any header, and PNG files of RGBA8
// texels, stored without compression.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sonar::test {

inline void put_le32(std::string& s, size_t at, uint32_t v) {
    for (size_t i = 0; i < 4; ++i)
        s[at + i] = static_cast<char>(v >> (8 * i));
}

constexpr uint32_t dds_fourcc(const char (&c)[5]) {
    return uint32_t(uint8_t(c[0])) | uint32_t(uint8_t(c[1])) << 8 | uint32_t(uint8_t(c[2])) << 16 |
           uint32_t(uint8_t(c[3])) << 24;
}

// A DDS file: its header's fields, then texels as they are. By default an A8B8G8R8 file of one level, which holds
// RGBA8's bytes.
struct DdsFile {
    uint32_t width = 4, height = 4;
    uint32_t mips = 0;       // the header's level count, with the mipmap flag; 0: neither
    uint32_t fourcc = 0;     // a block format's; 0: the bit masks below
    uint32_t dxgi = 0;       // with fourcc DX10
    uint32_t array_size = 1; // DX10's
    uint32_t pf_flags = 0x41, bits = 32, r = 0x000000ff, g = 0x0000ff00, b = 0x00ff0000, a = 0xff000000;
    uint32_t flags = 0x1007; // DDS_HEADER.dwFlags, the mipmap flag aside
    uint32_t header_size = 124;
    uint32_t pitch = 0;
    uint32_t caps2 = 0;
    std::string texels;

    std::string bytes() const {
        const bool dx10 = fourcc == dds_fourcc("DX10");
        std::string s(4 + 124 + (dx10 ? 20 : 0), '\0');
        put_le32(s, 0, 0x20534444);
        put_le32(s, 4, header_size);
        put_le32(s, 8, flags | (mips ? 0x20000u : 0u));
        put_le32(s, 12, height);
        put_le32(s, 16, width);
        put_le32(s, 20, pitch);
        put_le32(s, 28, mips);
        put_le32(s, 76, 32);
        put_le32(s, 80, fourcc ? 0x4 : pf_flags);
        put_le32(s, 84, fourcc);
        if (!fourcc) {
            put_le32(s, 88, bits);
            put_le32(s, 92, r);
            put_le32(s, 96, g);
            put_le32(s, 100, b);
            put_le32(s, 104, a);
        }
        put_le32(s, 108, 0x1000);
        put_le32(s, 112, caps2);
        if (dx10) {
            put_le32(s, 128, dxgi);
            put_le32(s, 132, 3); // a 2D texture
            put_le32(s, 140, array_size);
        }
        return s + texels;
    }
};

// width x height RGBA8 texels, each its byte offset's low byte, alpha 0xff, plus `salt`.
inline std::string rgba_texels(uint32_t width, uint32_t height, uint8_t salt = 0) {
    std::string s(size_t{width} * height * 4, '\0');
    for (size_t i = 0; i < s.size(); ++i)
        s[i] = static_cast<char>(i % 4 == 3 ? 0xff : static_cast<uint8_t>(i + salt));
    return s;
}

// An A8B8G8R8 DDS file of one level, width x height, of rgba_texels.
inline std::string rgba_dds(uint32_t width, uint32_t height, uint8_t salt = 0) {
    DdsFile f;
    f.width = width;
    f.height = height;
    f.texels = rgba_texels(width, height, salt);
    return f.bytes();
}

// A PNG file of width x height RGBA8 texels, rows top to bottom, deflate's stored blocks in its one IDAT chunk.
inline std::string rgba_png(uint32_t width, uint32_t height, const std::string& texels) {
    const auto crc32 = [](const std::string& data, size_t from) {
        uint32_t crc = 0xffffffffu;
        for (size_t i = from; i < data.size(); ++i) {
            crc ^= uint8_t(data[i]);
            for (int k = 0; k < 8; ++k)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
        return ~crc;
    };
    const auto be32 = [](uint32_t v) {
        std::string s(4, '\0');
        for (size_t i = 0; i < 4; ++i)
            s[i] = static_cast<char>(v >> (24 - 8 * i));
        return s;
    };
    const auto chunk = [&](const char* type, const std::string& data) {
        std::string c = std::string(type, 4) + data;
        return be32(static_cast<uint32_t>(data.size())) + c + be32(crc32(c, 0));
    };
    std::string raw;
    const size_t row = size_t{width} * 4;
    for (uint32_t y = 0; y < height; ++y)
        raw += '\0' + texels.substr(y * row, row); // filter: none
    std::string z = "\x78\x01";
    for (size_t at = 0; at < raw.size() || at == 0; at += 65535) {
        const size_t n = std::min<size_t>(raw.size() - at, 65535);
        z += static_cast<char>(at + n >= raw.size() ? 1 : 0);
        z += static_cast<char>(n & 0xff);
        z += static_cast<char>(n >> 8);
        z += static_cast<char>(~n & 0xff);
        z += static_cast<char>((~n >> 8) & 0xff);
        z += raw.substr(at, n);
        if (raw.empty())
            break;
    }
    uint32_t s1 = 1, s2 = 0;
    for (const char c : raw) {
        s1 = (s1 + uint8_t(c)) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    z += be32(s2 << 16 | s1);
    std::string header = be32(width) + be32(height) + std::string("\x08\x06\x00\x00\x00", 5);
    return std::string("\x89PNG\r\n\x1a\n", 8) + chunk("IHDR", header) + chunk("IDAT", z) + chunk("IEND", "");
}

} // namespace sonar::test
