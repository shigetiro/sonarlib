// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's textures (texture.h): its tiles and palettes as emu64_init, setup_texture_tile, dirty_check and
// dl_G_LOADTLUT in src/static/libforest/emu64/emu64.c of the Animal Crossing decompilation (ac-decomp) leave them,
// made native textures through formats/gx's texture cache.
#include "texture.hpp"

#include "compile.hpp"

#include <sonar/base/endian.h>
#include <sonar/base/hash.h>
#include <sonar/base/memory.hpp>
#include <sonar/gx/texture_cache.h>

#include <cstddef>
#include <cstdint>

namespace {

using namespace sonar::emu64;

// emu64_init's black_texture.
constexpr uint8_t black[32] = {0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                               0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                               0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88};

constexpr uint64_t targets_kept = 30; // frames a copy target is kept unused, as converted texels are

bool is_ci(uint32_t format) { return format == SL_GX_TF_CI4 || format == SL_GX_TF_CI8 || format == SL_GX_TF_CI14X2; }

// The index of the copy target a tile of texels, width, height and format reads; the count when none.
size_t find_target(const sl_emu64_textures& textures, const void* texels, uint32_t width, uint32_t height,
                   uint32_t format) {
    const size_t n = textures.targets.size();
    for (size_t i = 0; i < n; ++i) {
        const CopyTarget& t = textures.targets.data()[i];
        if (t.texels == texels && t.width == width && t.height == height && t.format == format)
            return i;
    }
    return n;
}

void release_target(const CopyTarget& t) {
    if (t.texture.id != 0)
        sl_texture_release(t.texture);
}

void blacken(sl_emu64_textures& textures) {
    for (Tile& t : textures.tiles)
        t = {{black, 8, 4, SL_GX_TF_I8, SL_GX_CLAMP, SL_GX_CLAMP, 0, 0}, ++textures.serial, 0, 0};
}

} // namespace

sl_emu64_textures* sl_emu64_textures_create(void) {
    sl_emu64_textures* textures = sonar::mem_new<sl_emu64_textures>();
    if (!textures)
        return nullptr;
    textures->cache = sl_gx_texture_cache_create();
    if (!textures->cache) {
        sl_emu64_textures_destroy(textures);
        return nullptr;
    }
    blacken(*textures);
    return textures;
}

void sl_emu64_textures_destroy(sl_emu64_textures* textures) {
    if (!textures)
        return;
    sl_gx_texture_cache_destroy(textures->cache);
    buffers_release(*textures);
    for (const CopyTarget& t : textures->targets)
        release_target(t);
    sonar::mem_delete(textures);
}

void sl_emu64_textures_reset(sl_emu64_textures* textures) {
    if (!textures)
        return;
    blacken(*textures);
    textures->commands = Commands{};
}

int sl_emu64_load_palette(sl_emu64_textures* textures, uint32_t palette, const uint16_t* entries, uint32_t count) {
    if (!textures || palette >= SL_EMU64_PALETTES || (!entries && count))
        return 0;
    Palette& p = textures->palettes[palette];
    for (uint32_t i = 0; i < count && i < SL_EMU64_PALETTE_ENTRIES; ++i)
        sl_store_be16(p.entries + i * 2, entries[i]);
    p.serial = ++textures->serial;
    return 1;
}

int sl_emu64_set_tile(sl_emu64_textures* textures, uint32_t tile, const sl_emu64_tile* desc) {
    if (!textures || tile >= SL_EMU64_TILES || !desc ||
        !sl_gx_texture_size(static_cast<sl_gx_texture_format>(desc->format), desc->width, desc->height) ||
        desc->wrap_s > 3 || desc->wrap_t > 3 || (is_ci(desc->format) && desc->palette >= SL_EMU64_PALETTES))
        return 0;
    textures->tiles[tile] = {*desc, ++textures->serial, 0, 0};
    return 1;
}

namespace {

// The cache's texture for a tile's level: with the texels' hash its setup kept, or kept for a static range's texels,
// the cache hashes them no more.
sl_texture get_texture(sl_emu64_textures& textures, const sonar::emu64::Tile& tile, const sl_gx_texture& level) {
    if (tile.hashed_size != 0 && tile.hashed_size == level.size)
        return sl_gx_texture_cache_get_hashed(textures.cache, &level, tile.texels_hash);
    const auto begin = reinterpret_cast<uintptr_t>(level.data);
    if (textures.validate || !textures.ranges || !textures.ranges->find(begin, begin + level.size))
        return sl_gx_texture_cache_get(textures.cache, &level, 1);
    if (const sonar::emu64::StaticTexels* found = textures.statics.find(begin); found && found->size == level.size)
        return sl_gx_texture_cache_get_hashed(textures.cache, &level, found->hash);
    const uint64_t hash = sl_hash64(level.data, level.size, 0);
    (void)textures.statics.insert_or_assign(begin, sonar::emu64::StaticTexels{level.size, hash});
    return sl_gx_texture_cache_get_hashed(textures.cache, &level, hash);
}

// The table's place for a level's texels, size, format and palette.
Seen& seen_for(sl_emu64_textures& textures, const sl_gx_texture& level, uint64_t palette) {
    const auto at = reinterpret_cast<uintptr_t>(level.data);
    const uint64_t mix = (at ^ at >> 17 ^ palette * 0x9E3779B97F4A7C15ull ^ uint64_t{level.width} << 7 ^
                          uint64_t{level.height} << 19 ^ uint64_t{level.format} << 3) *
                         0xFF51AFD7ED558CCDull;
    return textures.seen[(mix >> 32) % seen_entries];
}

} // namespace

int sl_emu64_bind_tile(sl_emu64_textures* textures, uint32_t tile, sl_texture_binding* out) {
    sl_texture_binding unused;
    sl_texture_binding& b = out ? *out : unused;
    b = {};
    if (!textures || tile >= SL_EMU64_TILES)
        return 0;
    const sl_emu64_tile& d = textures->tiles[tile].desc;
    sl_gx_texmap sampling{};
    sampling.wrap_s = static_cast<uint8_t>(d.wrap_s);
    sampling.wrap_t = static_cast<uint8_t>(d.wrap_t);
    sampling.min_filter = sampling.mag_filter = d.nearest ? SL_GX_NEAR : SL_GX_LINEAR;
    sl_gx_sampler(&sampling, &b.sampler);

    const bool ci = is_ci(d.format);
    const Palette& p = textures->palettes[ci ? d.palette : 0];
    Found& f = textures->found[tile];
    if (!f.valid || f.tile != textures->tiles[tile].serial || (ci && f.palette != p.serial) ||
        f.frame != textures->frame) {
        f = {textures->tiles[tile].serial, p.serial, textures->frame, true, {}};
        // A copy's target, in place of the memory under it; a CI format is never a copy's.
        const size_t target =
            ci ? textures->targets.size() : find_target(*textures, d.texels, d.width, d.height, d.format);
        if (d.texels && target < textures->targets.size()) {
            CopyTarget& t = textures->targets.data()[target];
            t.used = textures->frame;
            f.texture = t.texture;
        } else if (d.texels) {
            sl_gx_texture level{};
            level.format = static_cast<sl_gx_texture_format>(d.format);
            level.width = d.width;
            level.height = d.height;
            level.data = d.texels;
            level.size = sl_gx_texture_size(level.format, d.width, d.height);
            if (ci) {
                level.tlut = p.entries;
                level.tlut_format = SL_GX_TL_RGB5A3;
                level.tlut_count = d.format == SL_GX_TF_CI4 ? 16u : SL_EMU64_PALETTE_ENTRIES;
            }
            // In a task, texels a draw of the task bound with this size, format and palette find its texture.
            const uint64_t palette = ci ? p.serial : 0;
            Seen* seen = textures->in_task && !textures->validate ? &seen_for(*textures, level, palette) : nullptr;
            if (seen && seen->task == textures->frame + 1 && seen->texels == level.data && seen->size == level.size &&
                seen->format == d.format && seen->width == d.width && seen->height == d.height &&
                seen->palette == palette) {
                f.texture = seen->texture;
            } else {
                f.texture = get_texture(*textures, textures->tiles[tile], level);
                if (seen && f.texture.id != 0)
                    *seen = {.texels = level.data,
                             .size = level.size,
                             .format = d.format,
                             .width = d.width,
                             .height = d.height,
                             .palette = palette,
                             .task = textures->frame + 1,
                             .texture = f.texture};
            }
        }
    }
    b.texture = f.texture;
    return f.texture.id != 0;
}

void sl_emu64_textures_frame(sl_emu64_textures* textures) {
    if (!textures)
        return;
    ++textures->frame;
    buffers_frame(*textures);
    for (size_t i = textures->targets.size(); i-- > 0;) {
        const CopyTarget& t = textures->targets.data()[i];
        if (textures->frame - t.used > targets_kept) {
            release_target(t);
            textures->targets.swap_remove(i);
        }
    }
    sl_gx_texture_cache_frame(textures->cache);
}

void sonar::emu64::forget_texels(sl_emu64_textures& textures, uintptr_t begin, uintptr_t end) {
    Vector<uint64_t> forgotten;
    for (auto entry : textures.statics) {
        if (entry.key < end && begin < entry.key + entry.value.size && !forgotten.push_back(entry.key)) {
            forget_statics(textures);
            return;
        }
    }
    for (const uint64_t key : forgotten)
        textures.statics.erase(key);
}

void sonar::emu64::forget_statics(sl_emu64_textures& textures) { textures.statics.clear(); }

sl_texture sonar::emu64::copy_target(sl_emu64_textures& textures, const void* texels, uint32_t width, uint32_t height,
                                     uint32_t format, uint32_t columns) {
    size_t i = find_target(textures, texels, width, height, format);
    if (i == textures.targets.size() && !textures.targets.push_back({texels, width, height, format, 0, {}, 0}))
        return {};
    CopyTarget& t = textures.targets.data()[i];
    if (t.columns != columns) {
        release_target(t);
        sl_texture_desc d{};
        d.width = columns;
        d.height = height;
        d.format = SL_TEXTURE_RGBA8;
        d.flags = SL_TEXTURE_COPY_TARGET;
        d.debug_name = "emu64 copy target";
        t.texture = sl_texture_create(&d);
        t.columns = columns;
        if (t.texture.id == 0) {
            textures.targets.swap_remove(i);
            return {};
        }
    }
    t.used = textures.frame;
    for (Found& f : textures.found)
        f.valid = false;
    return t.texture;
}

bool sonar::emu64::binds_frame_copy(const sl_emu64_textures& textures, uint32_t tile) {
    if (tile >= SL_EMU64_TILES)
        return false;
    const sl_emu64_tile& d = textures.tiles[tile].desc;
    const size_t i = find_target(textures, d.texels, d.width, d.height, d.format);
    return d.texels && i < textures.targets.size() && textures.targets.data()[i].columns > d.width;
}
