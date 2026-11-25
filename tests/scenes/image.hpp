// SPDX-License-Identifier: GPL-3.0-or-later
// Images for the scene tests: RGBA, 8 bits per channel, rows from the top, read and written as PNG through SDL.
// Goldens are PNGs so a person can review them.
#pragma once

#include <cstdint>
#include <vector>

namespace sonar::scenes {

struct Image {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba; // width * height * 4 bytes

    const uint8_t* at(uint32_t x, uint32_t y) const { return rgba.data() + (size_t{y} * width + x) * 4; }
};

// False when the file is missing or is not a PNG SDL can read.
bool load_png(const char* path, Image& out);
// Creates the file's directory when missing. False when it cannot be written.
bool save_png(const char* path, const Image& image);

// How two images of one size differ. A pixel differs when any channel is further apart than the threshold.
struct Diff {
    uint32_t differing = 0; // pixels
    double share = 0.0;     // differing pixels over all pixels
    int largest = 0;        // the largest channel difference anywhere
};
Diff compare(const Image& actual, const Image& expected, int threshold);

// A picture of the difference: differing pixels red, the rest the expected image dimmed to gray.
Image diff_image(const Image& actual, const Image& expected, int threshold);

} // namespace sonar::scenes
