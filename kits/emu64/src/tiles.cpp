// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's tile commands and tile setup (texture.h, texture.hpp): dl_G_SETTIMG, dl_G_SETTILE, dl_G_SETTILE_DOLPHIN,
// dl_G_SETTILESIZE, dl_G_LOADBLOCK, dl_G_LOADTILE and dl_G_LOADTLUT, setup_texture_tile, and the texture block of
// dirty_check, in src/static/libforest/emu64/emu64.c of the Animal Crossing decompilation (ac-decomp), with emu64's
// debug flags (aflags) clear.
#include "texture.hpp"

#include <sonar/base/endian.h>

#include <cstdint>
#include <cstring>

namespace {

using namespace sonar::emu64;

constexpr uint32_t G_SETTIMG = 0xFD, G_SETTILE = 0xF5, G_SETTILE_DOLPHIN = 0xD2, G_SETTILESIZE = 0xF2,
                   G_LOADBLOCK = 0xF3, G_LOADTILE = 0xF4, G_LOADTLUT = 0xF0;
constexpr uint32_t G_IM_FMT_CI = 2;
constexpr uint32_t G_IM_SIZ_32b = 3;
constexpr uint32_t G_TF_BILERP = 0x2000, G_CYC_COPY = 2u << 20;

// emu64::fmtxtbl, by N64 format and size; none where emu64 has -1.
constexpr uint16_t none = 0xFFFF;
constexpr uint16_t GX_CTF_A8 = 0x27, GX_TF_Z8 = 0x11, GX_TF_Z16 = 0x13, GX_TF_Z24X8 = 0x16;
constexpr uint16_t fmtxtbl[8][4] = {{SL_GX_TF_CMPR, none, SL_GX_TF_RGB5A3, SL_GX_TF_RGBA8}, // RGBA
                                    {none, none, none, none},                               // YUV
                                    {SL_GX_TF_CI4, SL_GX_TF_CI8, SL_GX_TF_CI14X2, none},    // CI
                                    {none, SL_GX_TF_IA4, SL_GX_TF_IA8, none},               // IA
                                    {SL_GX_TF_I4, SL_GX_TF_I8, SL_GX_TF_RGB565, none},      // I
                                    {SL_GX_TF_CMPR, GX_CTF_A8, SL_GX_TF_RGB5A3, none},
                                    {none, GX_TF_Z8, GX_TF_Z16, GX_TF_Z24X8},
                                    {none, none, none, none}};

// cvtN64ToDol: I4 where fmtxtbl has none.
uint32_t cvt_n64_to_dol(uint32_t fmt, uint32_t siz) {
    const uint16_t dol = fmtxtbl[fmt & 7][siz & 3];
    return dol == none ? uint32_t{SL_GX_TF_I4} : dol;
}

// Gsetimg2's fields.
uint32_t img_fmt(uint32_t w0) { return w0 >> 21 & 7; }
uint32_t img_siz(uint32_t w0) { return w0 >> 19 & 3; }
bool img_dolphin(uint32_t w0) { return (w0 >> 18 & 1) != 0; }
uint32_t img_ht(uint32_t w0) { return w0 >> 10 & 0xFF; }
uint32_t img_wd(uint32_t w0) { return w0 & 0x3FF; }

// Gloadtile's fields, which Gloadblock and Gsettilesize share.
struct Load {
    uint32_t sl, tl, tile, sh, th;
};
Load load(uint32_t w0, uint32_t w1) {
    return {w0 >> 12 & 0xFFF, w0 & 0xFFF, w1 >> 24 & 7, w1 >> 12 & 0xFFF, w1 & 0xFFF};
}

// get_dol_wd_ht: each side up to its block.
void get_dol_wd_ht(uint32_t siz, uint32_t in_wd, uint32_t in_ht, uint32_t& wd, uint32_t& ht) {
    static constexpr uint8_t blk[4][2] = {{8, 8}, {8, 4}, {4, 4}, {4, 4}};
    const uint32_t w = blk[siz][0] - 1u, h = blk[siz][1] - 1u;
    wd = (in_wd + w) & ~w;
    ht = (in_ht + h) & ~h;
}

// setup_texture_tile's wrap mode for a side of size texels: repeated or mirrored at a power of two from 4 to 512,
// clamped, or mirrored inside a clamped tile longer than the side, and clamped at any other size.
uint32_t wrap(uint32_t size, uint8_t clamp, uint8_t mirror, uint32_t tile_len) {
    switch (size) {
    case 4:
    case 8:
    case 16:
    case 32:
    case 64:
    case 128:
    case 256:
    case 512:
        if (clamp)
            return mirror && size < tile_len ? SL_GX_MIRROR : SL_GX_CLAMP;
        return mirror ? SL_GX_MIRROR : SL_GX_REPEAT;
    default: return SL_GX_CLAMP;
    }
}

int point_sampled(uint32_t othermode_high) {
    return (othermode_high & G_TF_BILERP) == 0 || (othermode_high & G_CYC_COPY) != 0;
}

// The tile a setup leaves: refused, and the tile as it was, for a format formats/gx has no texels for.
void set_tile(sl_emu64_textures& textures, uint32_t tile, const void* texels, uint32_t width, uint32_t height,
              uint32_t format, uint32_t wrap_s, uint32_t wrap_t, uint32_t palette, uint32_t othermode_high) {
    const sl_emu64_tile desc{texels, width, height, format, wrap_s, wrap_t, palette, point_sampled(othermode_high)};
    sl_emu64_set_tile(&textures, tile, &desc);
}

// dirty_check's setup of a Dolphin tile, from its G_SETTILE_DOLPHIN and texture_info, the image as given.
void setup_dolphin_tile(sl_emu64_textures& textures, uint32_t t, uint32_t othermode_high) {
    const Commands& c = textures.commands;
    const TextureInfo& info = c.texture_info[t];
    const SetTileDolphin& d = c.settile_dolphin[t];
    set_tile(textures, t, reinterpret_cast<const void*>(info.img_addr), info.width, info.height,
             cvt_n64_to_dol(info.format, info.size), d.wrap_s, d.wrap_t, info.format == G_IM_FMT_CI ? d.tlut_name : 0,
             othermode_high);
}

// setup_texture_tile. A load from a Dolphin image never reaches the TMEM map (dl_G_LOADTILE and dl_G_LOADBLOCK
// return first), so its branches for one never run and are left out.
void setup_texture_tile(sl_emu64_textures& textures, uint32_t t, uint32_t othermode_high) {
    Commands& c = textures.commands;
    const SetTile& st = c.settile[t];
    if (st.line == 0)
        return;
    const TmemEntry& e = c.tmem_map[st.tmem / 4];
    if (e.addr == 0)
        return;

    const auto stride = static_cast<uint16_t>(st.line << (4 - st.siz));
    const uint32_t sizet = st.maskt != 0 ? 1u << st.maskt : 1u << 10;
    const uint32_t setimg_siz = img_siz(e.setimg);
    const bool block = img_wd(e.setimg) == 0;

    uint32_t width = 0, height = 0, twd0 = 0, tht0 = 0, end_wd = 0, end_ht = 0, line_siz = 0;
    uintptr_t orig = e.addr;
    if (block) {
        // The height of a 32-bit tile shifts left by 2 - 3; what that gives on the console is not known.
        if (st.siz == G_IM_SIZ_32b)
            return;
        const Load lb = load(e.loadblock[0], e.loadblock[1]);
        if (lb.th == 0) {
            width = stride;
            height = static_cast<uint16_t>(((lb.sh + 1) << (2 - st.siz)) / stride);
        } else {
            width = static_cast<uint16_t>(((1u << (15 - st.siz)) - 1) / lb.th + 1);
            height = static_cast<uint16_t>(((lb.sh + 1) << (2 - st.siz)) / width);
        }
        twd0 = width;
        tht0 = height;
        if (st.ct) {
            const uint32_t tlen = c.settilesize[t].tlen + 1u;
            if (tht0 > tlen)
                tht0 = tlen;
        }
        if (tht0 > sizet)
            tht0 = sizet;
        // texconv_block_new.
        end_wd = width - 1;
        end_ht = tht0 - 1;
        line_siz = lb.th > 0 ? 0 : st.line;
    } else {
        width = static_cast<uint16_t>(((img_wd(e.setimg) + 1) << setimg_siz) >> st.siz);
        const Load lt = load(e.loadtile[0], e.loadtile[1]);
        const uint32_t w0 = ((lt.sl << setimg_siz) >> st.siz) / 4, w1 = ((lt.sh << setimg_siz) >> st.siz) / 4;
        const uint32_t h0 = lt.tl / 4, h1 = lt.th / 4;
        twd0 = w1 - w0 + 1;
        tht0 = h1 - h0 + 1;
        orig = e.addr + (((w0 + width * h0) << st.siz) / 2);
        end_wd = w1 - w0;
        end_ht = h1 - h0;
    }

    const uint32_t format = cvt_n64_to_dol(st.fmt, st.siz);
    uint32_t w = 0, h = 0;
    get_dol_wd_ht(st.siz, twd0, tht0, w, h);
    const void* converted = nullptr;
    uint64_t hash = 0;
    size_t size = 0;
    // A size GX cannot draw needs no texels: the tile stays as it was, as sl_emu64_set_tile leaves it.
    if (sl_gx_texture_size(static_cast<sl_gx_texture_format>(format), w, h) != 0) {
        // get_dol_tex_siz.
        size = (size_t{w} * h << st.siz) / 2;
        converted =
            convert_texels(textures, e.addr, width, st.fmt, st.siz, end_wd, end_ht, line_siz, size, format, w, h, hash);
        if (!converted)
            return;
    }

    const uint32_t wrap_s = wrap(w, st.cs, st.ms, c.settilesize[t].slen + 1u);
    const uint32_t wrap_t = wrap(h, st.ct, st.mt, c.settilesize[t].tlen + 1u);
    c.texture_info[t] = {orig, static_cast<uint16_t>(w), static_cast<uint16_t>(h), st.fmt, st.siz};
    if (converted) {
        set_tile(textures, t, converted, w, h, format, wrap_s, wrap_t, st.fmt == G_IM_FMT_CI ? st.palette : 0,
                 othermode_high);
        // The buffer's bytes stay as they are while a tile holds it.
        Tile& tile = textures.tiles[t];
        if (tile.desc.texels == converted) {
            tile.texels_hash = hash;
            tile.hashed_size = size;
        }
    }
}

// Reads count palette entries at addr, in the host's byte order, converted from RGBA5551 to RGB5A3 or as they are.
void read_palette(uintptr_t addr, uint32_t count, bool convert, uint16_t* out) {
    std::memcpy(out, reinterpret_cast<const void*>(addr), size_t{count} * 2);
    if (convert)
        for (uint32_t i = 0; i < count; ++i)
            out[i] = rgba5551_to_rgb5a3(out[i]);
}

void load_tlut(sl_emu64_textures& textures, uint32_t w0, uintptr_t w1, const void* image) {
    Commands& c = textures.commands;
    if ((w0 >> 22 & 3) == 2) {
        // Gloadtlut_dolphin: RGB5A3 entries as they are.
        const uint32_t count = w0 & 0x3FFF, name = w0 >> 16 & 0xF;
        const auto addr = reinterpret_cast<uintptr_t>(image);
        if (addr == c.tlut_addresses[name])
            return;
        c.tlut_addresses[name] = addr;
        if (addr != 0) {
            uint16_t entries[SL_EMU64_PALETTE_ENTRIES];
            const uint32_t n = count < SL_EMU64_PALETTE_ENTRIES ? count : SL_EMU64_PALETTE_ENTRIES;
            read_palette(addr, n, false, entries);
            sl_emu64_load_palette(&textures, name, entries, n);
        }
        return;
    }
    // Gloadtlut: count entries at the image, into the palette at the tile's TMEM address and those after it.
    uint32_t count = ((static_cast<uint32_t>(w1) >> 14) & 0x3FF) + 1;
    uintptr_t addr = c.now_setimg.image;
    uint32_t name = (c.settile[static_cast<uint32_t>(w1) >> 24 & 7].tmem / 16) & 0xF;
    if (addr == c.tlut_addresses[name] || addr == 0)
        return;
    uint16_t entries[0x400];
    read_palette(addr, count, !img_dolphin(c.now_setimg.w0), entries);
    const uint16_t* tlut = entries;
    while (count != 0 && name < SL_EMU64_PALETTES) {
        c.tlut_addresses[name] = addr;
        sl_emu64_load_palette(&textures, name, tlut, count);
        ++name;
        if (count <= 16)
            break;
        count -= 16;
        addr += 32;
        tlut += 16;
    }
}

} // namespace

int sl_emu64_tile_command(sl_emu64_textures* textures, uint32_t w0, uintptr_t w1, const void* image) {
    if (!textures)
        return 0;
    Commands& c = textures->commands;
    const auto lo = static_cast<uint32_t>(w1);
    switch (w0 >> 24) {
    case G_SETTIMG: c.now_setimg = {w0, reinterpret_cast<uintptr_t>(image)}; return 1;
    case G_SETTILE: {
        const uint32_t t = lo >> 24 & 7;
        c.use_dolphin[t] = false;
        c.settile_dolphin[t] = SetTileDolphin{};
        c.settile[t] = {static_cast<uint8_t>(w0 >> 21 & 7),     static_cast<uint8_t>(w0 >> 19 & 3),
                        static_cast<uint16_t>(w0 >> 9 & 0x1FF), static_cast<uint16_t>(w0 & 0x1FF),
                        static_cast<uint8_t>(lo >> 20 & 0xF),   static_cast<uint8_t>(lo >> 19 & 1),
                        static_cast<uint8_t>(lo >> 18 & 1),     static_cast<uint8_t>(lo >> 14 & 0xF),
                        static_cast<uint8_t>(lo >> 10 & 0xF),   static_cast<uint8_t>(lo >> 9 & 1),
                        static_cast<uint8_t>(lo >> 8 & 1),      static_cast<uint8_t>(lo >> 4 & 0xF),
                        static_cast<uint8_t>(lo & 0xF)};
        c.dirty = static_cast<uint8_t>(c.dirty | 1u << t);
        return 1;
    }
    case G_SETTILE_DOLPHIN: {
        const uint32_t t = w0 >> 16 & 7;
        const uint32_t img = c.now_setimg.w0;
        c.use_dolphin[t] = true;
        c.settile_dolphin[t] = {static_cast<uint8_t>(w0 >> 12 & 0xF), static_cast<uint8_t>(w0 >> 10 & 3),
                                static_cast<uint8_t>(w0 >> 8 & 3), static_cast<uint8_t>(w0 >> 4 & 0xF),
                                static_cast<uint8_t>(w0 & 0xF)};
        c.settile[t] = SetTile{};
        c.settilesize[t] = {0, 0, static_cast<uint16_t>(img_wd(img)),
                            static_cast<uint16_t>(((img_ht(img) + 1) * 4 - 1) & 0x3FF)};
        c.texture_info[t] = {c.now_setimg.image, static_cast<uint16_t>(img_wd(img) + 1),
                             static_cast<uint16_t>((img_ht(img) + 1) * 4), static_cast<uint8_t>(img_fmt(img)),
                             static_cast<uint8_t>(img_siz(img))};
        c.dirty = static_cast<uint8_t>(c.dirty | 1u << t);
        return 1;
    }
    case G_SETTILESIZE: {
        const uint32_t t = lo >> 24 & 7;
        if (lo >> 31) {
            // Gsettilesize_Dolphin.
            c.settilesize[t] = {static_cast<uint16_t>(w0 >> 10 & 0x3FFF), static_cast<uint16_t>(lo >> 10 & 0x3FFF),
                                static_cast<uint16_t>(w0 & 0x3FF), static_cast<uint16_t>(lo & 0x3FF)};
        } else {
            const Load s = load(w0, lo);
            const auto s_len = static_cast<uint16_t>(((static_cast<int>(s.sh) - static_cast<int>(s.sl)) >> 2) + 1);
            const auto t_len = static_cast<uint16_t>(((static_cast<int>(s.th) - static_cast<int>(s.tl)) >> 2) + 1);
            c.settilesize[t] = {static_cast<uint16_t>(s.sl * 4 & 0x3FFF), static_cast<uint16_t>(s.tl * 4 & 0x3FFF),
                                static_cast<uint16_t>((s_len - 1) & 0x3FF), static_cast<uint16_t>((t_len - 1) & 0x3FF)};
        }
        c.dirty = static_cast<uint8_t>(c.dirty | 1u << t);
        return 1;
    }
    case G_LOADTILE: {
        if (img_dolphin(c.now_setimg.w0))
            return 1;
        const Load lt = load(w0, lo);
        const uint32_t img = c.now_setimg.w0;
        const uint32_t offset = (((lt.tl / 4) * (img_wd(img) + 1) + lt.sl / 4) << img_siz(img)) / 2;
        TmemEntry& e = c.tmem_map[c.settile[lt.tile].tmem / 4];
        e.addr = c.now_setimg.image + offset;
        e.loadtile[0] = w0;
        e.loadtile[1] = lo;
        e.setimg = img;
        return 1;
    }
    case G_LOADBLOCK: {
        if (img_dolphin(c.now_setimg.w0))
            return 1;
        const Load lb = load(w0, lo);
        const uint32_t first = c.settile[lb.tile].tmem / 4u;
        uintptr_t addr = c.now_setimg.image;
        for (uint32_t i = first; i < first + (lb.sh + 1) / 16 && i < tmem_entries; ++i) {
            TmemEntry& e = c.tmem_map[i];
            e.addr = addr;
            e.loadblock[0] = w0;
            e.loadblock[1] = lo;
            e.setimg = c.now_setimg.w0;
            addr += 32;
        }
        return 1;
    }
    case G_LOADTLUT: load_tlut(*textures, w0, w1, image); return 1;
    default: return 0;
    }
}

sonar::emu64::TileState sonar::emu64::tile_state(const sl_emu64_textures& textures, uint32_t tile) {
    const Commands& c = textures.commands;
    const uint32_t t = tile & 7;
    const bool dolphin = c.use_dolphin[t];
    return {c.settilesize[t].sl,
            c.settilesize[t].tl,
            c.texture_info[t].width,
            c.texture_info[t].height,
            dolphin ? c.settile_dolphin[t].shift_s : c.settile[t].shifts,
            dolphin ? c.settile_dolphin[t].shift_t : c.settile[t].shiftt};
}

bool sonar::emu64::texture_block(sl_emu64_textures& textures, int tile, int n_tiles, uint32_t othermode_high) {
    Commands& c = textures.commands;
    const bool matrices = (c.dirty & 3) != 0;
    const int end = tile + n_tiles + 1;
    for (int i = tile; i <= end; ++i) {
        const uint32_t t = static_cast<uint32_t>(i) & 7;
        if (!(c.dirty & 1u << t))
            continue;
        c.dirty = static_cast<uint8_t>(c.dirty & ~(1u << t));
        if (c.use_dolphin[t])
            setup_dolphin_tile(textures, t, othermode_high);
        else
            setup_texture_tile(textures, t, othermode_high);
    }
    return matrices;
}

void sonar::emu64::dirty_tiles(sl_emu64_textures& textures) { textures.commands.dirty = 0xFF; }
