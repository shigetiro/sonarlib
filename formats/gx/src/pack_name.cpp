// SPDX-License-Identifier: GPL-3.0-or-later
#include "pack_name.hpp"

#include <sonar/hash.h>

#include <algorithm>
#include <cinttypes>
#include <cstddef>
#include <cstdio>

namespace sonar::gx {

bool pack_names(const sl_gx_texture& first, bool levels, PackNames* out) {
    const size_t size = sl_gx_texture_size(first.format, first.width, first.height);
    if (!out || !first.data || size == 0 || first.size < size)
        return false;
    const auto* texels = static_cast<const uint8_t*>(first.data);

    // A CI format's palette: the range of indices its texels hold, read as Dolphin reads them. Its CI14X2 reading
    // takes each even byte alone as the index's high byte, so the names match Dolphin's.
    uint32_t low = 0xFFFF, high = 0;
    const bool palette =
        first.format == SL_GX_TF_CI4 || first.format == SL_GX_TF_CI8 || first.format == SL_GX_TF_CI14X2;
    const auto hold = [&](uint32_t index) {
        low = std::min(low, index);
        high = std::max(high, index);
    };
    if (first.format == SL_GX_TF_CI4) {
        for (size_t i = 0; i < size; ++i) {
            hold(texels[i] & 0xFu);
            hold(uint32_t{texels[i]} >> 4);
        }
    } else if (first.format == SL_GX_TF_CI8) {
        for (size_t i = 0; i < size; ++i)
            hold(texels[i]);
    } else if (first.format == SL_GX_TF_CI14X2) {
        for (size_t i = 0; i < size; i += 2)
            hold((uint32_t{texels[i]} << 8) & 0x3FFF);
    }
    char tlut[20] = "";
    if (palette) {
        if (!first.tlut || high >= first.tlut_count)
            return false;
        const auto* entries = static_cast<const uint8_t*>(first.tlut);
        const uint64_t hash = sl_hash_xxh64(entries + size_t{2} * low, size_t{2} * (high + 1 - low), 0);
        std::snprintf(tlut, sizeof tlut, "_%016" PRIx64, hash);
    }

    char base[32];
    std::snprintf(base, sizeof base, "tex1_%ux%u%s", first.width, first.height, levels ? "_m" : "");
    const uint64_t hash = sl_hash_xxh64(texels, size, 0);
    const auto format = static_cast<unsigned>(first.format);
    std::snprintf(out->names[0], sizeof out->names[0], "%s_%016" PRIx64 "%s_%u", base, hash, tlut, format);
    std::snprintf(out->names[1], sizeof out->names[1], "%s_%016" PRIx64 "_$_%u", base, hash, format);
    std::snprintf(out->names[2], sizeof out->names[2], "%s_$%s_%u", base, tlut, format);
    for (uint32_t i = 0; i < PackNames::count; ++i)
        out->list[i] = out->names[i];
    return true;
}

} // namespace sonar::gx
