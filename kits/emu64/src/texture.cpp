// emu64's textures (texture.h): its tiles and palettes as emu64_init, setup_texture_tile, dirty_check and
// dl_G_LOADTLUT in src/static/libforest/emu64/emu64.c of the Animal Crossing decompilation (ac-decomp) leave them,
// made native textures through formats/gx's texture cache.
#include <sonar/emu64/texture.h>

#include <sonar/base/endian.h>
#include <sonar/base/memory.hpp>
#include <sonar/gx/texture_cache.h>

#include <cstdint>

namespace {

// emu64_init's black_texture.
constexpr uint8_t black[32] = {0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                               0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88,
                               0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88, 0x88};

bool is_ci(uint32_t format) { return format == SL_GX_TF_CI4 || format == SL_GX_TF_CI8 || format == SL_GX_TF_CI14X2; }

struct Tile {
    sl_emu64_tile desc;
    uint64_t serial; // changes whenever desc does
};

// Entries big-endian, as formats/gx's decoder reads a palette.
struct Palette {
    uint8_t entries[SL_EMU64_PALETTE_ENTRIES * 2] = {};
    uint64_t serial = 0;
};

// What a tile's texture was found to be, kept until the tile or its palette changes, or the next frame.
struct Found {
    uint64_t tile = 0, palette = 0, frame = 0;
    bool valid = false;
    sl_texture texture{};
};

} // namespace

struct sl_emu64_textures {
    sl_gx_texture_cache* cache = nullptr;
    Tile tiles[SL_EMU64_TILES];
    Palette palettes[SL_EMU64_PALETTES];
    Found found[SL_EMU64_TILES];
    uint64_t serial = 0;
    uint64_t frame = 0;
};

sl_emu64_textures* sl_emu64_textures_create(void) {
    sl_emu64_textures* textures = sonar::mem_new<sl_emu64_textures>();
    if (!textures)
        return nullptr;
    textures->cache = sl_gx_texture_cache_create();
    if (!textures->cache) {
        sl_emu64_textures_destroy(textures);
        return nullptr;
    }
    for (Tile& t : textures->tiles)
        t = {{black, 8, 4, SL_GX_TF_I8, SL_GX_CLAMP, SL_GX_CLAMP, 0, 0}, ++textures->serial};
    return textures;
}

void sl_emu64_textures_destroy(sl_emu64_textures* textures) {
    if (!textures)
        return;
    sl_gx_texture_cache_destroy(textures->cache);
    sonar::mem_delete(textures);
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
    textures->tiles[tile] = {*desc, ++textures->serial};
    return 1;
}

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
        if (d.texels) {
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
            f.texture = sl_gx_texture_cache_get(textures->cache, &level, 1);
        }
    }
    b.texture = f.texture;
    return f.texture.id != 0;
}

void sl_emu64_textures_frame(sl_emu64_textures* textures) {
    if (!textures)
        return;
    ++textures->frame;
    sl_gx_texture_cache_frame(textures->cache);
}
