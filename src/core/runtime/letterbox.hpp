// SPDX-License-Identifier: GPL-3.0-or-later
// The letterbox: where an image lands in a window, as a function of sizes alone. It is defined with the swapchain
// that draws it (runtime/swapchain_target.cpp).
#pragma once

#include <cstdint>

namespace sonar {

// Where an image of src_width x src_height lands, scaled to fit a window of dst_width x dst_height with its
// aspect ratio kept and centered: the black bars are the rest. Zero sizes give an empty rectangle.
struct Letterbox {
    uint32_t x, y, width, height;
};
Letterbox letterbox(uint32_t src_width, uint32_t src_height, uint32_t dst_width, uint32_t dst_height);

} // namespace sonar
