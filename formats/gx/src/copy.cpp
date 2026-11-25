// SPDX-License-Identifier: GPL-3.0-or-later
// GX copies of the EFB (copy.h): BP 0x52's copy to a texture, as Dolphin's BPStructs reads its registers.
#include <sonar/fmt/gx/copy.h>

#include <sonar/fmt/gx/texture.h>
#include <sonar/base/sized.h>

#include <algorithm>

namespace {

constexpr float depth_scale = 16777215.0f; // the EFB's 24-bit depth

// The texture format a copy of format is read back as; -1 for XFB and the formats GX does not define.
int read_format(uint32_t format) {
    switch (format) {
    case SL_COPY_R4: return SL_GX_TF_I4;
    case SL_COPY_R8_1:
    case SL_COPY_A8:
    case SL_COPY_R8:
    case SL_COPY_G8:
    case SL_COPY_B8: return SL_GX_TF_I8;
    case SL_COPY_RA4: return SL_GX_TF_IA4;
    case SL_COPY_RA8:
    case SL_COPY_RG8:
    case SL_COPY_GB8: return SL_GX_TF_IA8;
    case SL_COPY_RGB565: return SL_GX_TF_RGB565;
    case SL_COPY_RGB5A3: return SL_GX_TF_RGB5A3;
    case SL_COPY_RGBA8: return SL_GX_TF_RGBA8;
    }
    return -1;
}

} // namespace

sl_gx_copy_kind sl_gx_copy_decode(const sl_gx_register_state* state, uint32_t efb_width, uint32_t efb_height,
                                  sl_gx_copy* out) {
    if (!state || !out || !SL_SIZED_CHECK(sl_gx_copy, out))
        return SL_GX_COPY_NONE;
    const sl_gx_register_state& r = *state;
    const uint32_t trigger = r.bp[0x52];
    if ((trigger >> 14) & 1u)
        return SL_GX_COPY_DISPLAY;
    const uint32_t xy = r.bp[0x49], wh = r.bp[0x4A];
    const uint32_t left = xy & 0x3FFu, top = (xy >> 10) & 0x3FFu;
    if (left >= efb_width || top >= efb_height || (r.bp[0x4D] & 0x3FFu) == 0)
        return SL_GX_COPY_NONE;
    const uint32_t right = std::min(left + (wh & 0x3FFu) + 1, efb_width);
    const uint32_t bottom = std::min(top + ((wh >> 10) & 0x3FFu) + 1, efb_height);
    const uint32_t bits = (trigger >> 3) & 0xFu, format = bits / 2 + (bits & 1u) * 8;
    const int read = read_format(format);
    const bool half = ((trigger >> 9) & 1u) != 0;
    const uint32_t width = right - left, height = bottom - top;
    if (read < 0 || (half && (width < 2 || height < 2)))
        return SL_GX_COPY_NONE;

    sl_copy_desc d{};
    d.source = {static_cast<int32_t>(left), static_cast<int32_t>(top), width, height};
    d.format = static_cast<sl_copy_format>(format);
    const uint32_t pixel_format = r.bp[0x43] & 7u;
    d.flags = SL_COPY_FLAG_FILTER | (half ? SL_COPY_FLAG_HALF : 0u) |
              (pixel_format == SL_GX_PF_Z24 ? SL_COPY_FLAG_DEPTH : 0u) |
              (pixel_format != SL_GX_PF_RGBA6_Z24 ? SL_COPY_FLAG_NO_ALPHA : 0u) |
              ((trigger & 1u) ? SL_COPY_FLAG_CLAMP_TOP : 0u) | ((trigger & 2u) ? SL_COPY_FLAG_CLAMP_BOTTOM : 0u) |
              (((trigger >> 15) & (trigger >> 16) & 1u) ? SL_COPY_FLAG_INTENSITY : 0u);
    const uint32_t f0 = r.bp[0x53], f1 = r.bp[0x54];
    const auto w = [](uint32_t word, uint32_t n) { return (word >> (6 * n)) & 0x3Fu; };
    d.filter[0] = static_cast<uint8_t>(w(f0, 0) + w(f0, 1));
    d.filter[1] = static_cast<uint8_t>(w(f0, 2) + w(f0, 3) + w(f1, 0));
    d.filter[2] = static_cast<uint8_t>(w(f1, 1) + w(f1, 2));
    static constexpr float gammas[4] = {1.0f, 1.7f, 2.2f, 2.2f};
    d.gamma = gammas[(trigger >> 7) & 3u];
    if ((trigger >> 11) & 1u) {
        if (((r.bp[0x41] >> 3) & 3u) != 0)
            d.flags |= SL_COPY_FLAG_CLEAR_COLOR;
        if ((r.bp[0x40] >> 4) & 1u)
            d.flags |= SL_COPY_FLAG_CLEAR_DEPTH;
        sl_gx_clear_values(state, &d.clear_color, &d.clear_depth);
    }

    sl_gx_copy copy{};
    copy.address = (r.bp[0x4B] & 0xFFFFFFu) << 5;
    copy.width = half ? width / 2 : width;
    copy.height = half ? height / 2 : height;
    copy.read_format = static_cast<uint32_t>(read);
    copy.bytes =
        static_cast<uint32_t>(sl_gx_texture_size(static_cast<sl_gx_texture_format>(read), copy.width, copy.height));
    copy.desc = d;
    SL_SIZED_WRITE(sl_gx_copy, out, copy);
    return SL_GX_COPY_TEXTURE;
}

void sl_gx_efb_values(sl_gx_pixel_format pixel_format, const uint8_t color[4], uint32_t z, sl_vec4* out_color,
                      float* out_depth) {
    if (color && out_color) {
        uint32_t c[4] = {color[0], color[1], color[2], color[3]};
        const auto keep = [](uint32_t v, uint32_t bits) { return (v >> (8 - bits) << (8 - bits)) | v >> bits; };
        if (pixel_format == SL_GX_PF_RGBA6_Z24)
            for (uint32_t& v : c)
                v = keep(v, 6);
        else
            c[3] = 255;
        if (pixel_format == SL_GX_PF_RGB565_Z16) {
            c[0] = keep(c[0], 5);
            c[1] = keep(c[1], 6);
            c[2] = keep(c[2], 5);
        }
        *out_color = {static_cast<float>(c[0]) / 255.0f, static_cast<float>(c[1]) / 255.0f,
                      static_cast<float>(c[2]) / 255.0f, static_cast<float>(c[3]) / 255.0f};
    }
    if (out_depth) {
        z &= 0xFFFFFFu;
        if (pixel_format == SL_GX_PF_RGB565_Z16)
            z = (z & 0xFFFF00u) | z >> 16;
        *out_depth = static_cast<float>(z) / depth_scale;
    }
}

void sl_gx_clear_values(const sl_gx_register_state* state, sl_vec4* color, float* depth) {
    if (!state)
        return;
    const sl_gx_register_state& r = *state;
    const uint32_t ar = r.bp[0x4F], gb = r.bp[0x50];
    const uint8_t c[4] = {static_cast<uint8_t>(ar), static_cast<uint8_t>(gb >> 8), static_cast<uint8_t>(gb),
                          static_cast<uint8_t>(ar >> 8)};
    sl_gx_efb_values(static_cast<sl_gx_pixel_format>(r.bp[0x43] & 7u), c, r.bp[0x51], color, depth);
}
