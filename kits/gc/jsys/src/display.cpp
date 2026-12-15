// SPDX-License-Identifier: GPL-3.0-or-later
// JFWDisplay's clear of the EFB as core's view (jsys/display.h).
#include <sonar/fmt/gx/copy.h>
#include <sonar/kit/jsys/display.h>

#include <cstdint>
#include <cstring>

namespace {

// Whether the format is one an EFB a frame draws into has, read as its bits: C can pass any value, and a C++ load of
// one past the enum's values is undefined, so a compiler may take every value for a known one.
bool drawn_into(const sl_gx_pixel_format& pixel_format) {
    unsigned int value = 0;
    static_assert(sizeof value == sizeof pixel_format, "a pixel format is an unsigned int's size");
    std::memcpy(&value, &pixel_format, sizeof value);
    return value == static_cast<unsigned int>(SL_GX_PF_RGB8_Z24) ||
           value == static_cast<unsigned int>(SL_GX_PF_RGBA6_Z24) ||
           value == static_cast<unsigned int>(SL_GX_PF_RGB565_Z16);
}

} // namespace

sl_result sl_jsys_display_clear(sl_frame* frame, sl_gx_pixel_format pixel_format, const uint8_t color[4], uint32_t z) {
    if (!frame || !color || !drawn_into(pixel_format))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.view = sl_mat34_identity();
    d.camera.projection = sl_mat44_identity();
    d.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    sl_gx_efb_values(pixel_format, color, z, &d.clear_color, &d.clear_depth);
    d.anchor = SL_ANCHOR_STRETCH;
    return sl_frame_view(frame, &d).id ? SL_OK : SL_ERROR_BUSY;
}
