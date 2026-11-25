// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's textures (texture.h) as the kit's files share them: the tiles and palettes, the tile commands' state
// (tiles.cpp), the converted texels (texconv.cpp), and what the materials' draw path reads: dirty_check's texture
// block and each tile's state as texture_matrix, texture_gen and draw_rectangle read it.
#pragma once

#include <sonar/kit/emu64/texture.h>

#include <sonar/base/hash_map.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/fmt/gx/texture_cache.h>

#include <cstddef>
#include <cstdint>

namespace sonar::emu64 {

class StaticRanges; // compile.hpp

struct Tile {
    sl_emu64_tile desc;
    uint64_t serial; // changes whenever desc does
    // Its texels' hash, sl_hash64 of hashed_size bytes with seed 0, when its setup converted them into a buffer
    // kept by content; hashed_size is 0 otherwise.
    uint64_t texels_hash;
    size_t hashed_size;
};

// The hash of texels in a static range, kept by their address until a write over them or a refresh.
struct StaticTexels {
    size_t size;
    uint64_t hash;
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

// A texture a draw of the running task found for a tile's texels, size, format and palette: memory does not change
// during a task, so the same texels and palette find it again without reading them.
struct Seen {
    const void* texels = nullptr;
    size_t size = 0;
    uint32_t format = 0, width = 0, height = 0;
    uint64_t palette = 0; // the palette's serial; 0 for a format without one
    uint64_t task = 0;    // the textures' frame that found it, plus one; 0 for none
    sl_texture texture{};
};

constexpr size_t seen_entries = 128;

// G_SETTILE's fields (Gsettile).
struct SetTile {
    uint8_t fmt, siz;
    uint16_t line, tmem;
    uint8_t palette, ct, mt, maskt, shiftt, cs, ms, masks, shifts;
};

// G_SETTILE_DOLPHIN's fields (Gsettile_dolphin) that emu64 reads.
struct SetTileDolphin {
    uint8_t tlut_name, wrap_s, wrap_t, shift_s, shift_t;
};

// settilesize_dolphin_cmds: G_SETTILESIZE's corner in sixteenths of a texel and its lengths less 1, in either form.
struct TileSize {
    uint16_t sl, tl, slen, tlen;
};

// G_SETTIMG's word and the image seg2k0 resolves its address to (now_setimg).
struct SetImage {
    uint32_t w0;
    uintptr_t image;
};

// A TMEM map entry (tmem_t): the memory a load points at, the last G_LOADBLOCK's and G_LOADTILE's words, and the
// image they loaded from.
struct TmemEntry {
    uintptr_t addr;
    uint32_t loadblock[2], loadtile[2];
    uint32_t setimg;
};

// texture_info: what a tile's setup, or a G_SETTILE_DOLPHIN, found.
struct TextureInfo {
    uintptr_t img_addr;
    uint16_t width, height;
    uint8_t format, size;
};

constexpr size_t tmem_entries = 128; // TMEM_ENTRIES

// The tile commands' state, which emu64_init zeroes.
struct Commands {
    SetTile settile[SL_EMU64_TILES];
    SetTileDolphin settile_dolphin[SL_EMU64_TILES];
    bool use_dolphin[SL_EMU64_TILES];
    TileSize settilesize[SL_EMU64_TILES];
    TextureInfo texture_info[SL_EMU64_TILES];
    SetImage now_setimg;
    TmemEntry tmem_map[tmem_entries];
    uintptr_t tlut_addresses[SL_EMU64_PALETTES];
    uint8_t dirty; // bit n: tile n
};

// Converted texels, kept by content.
struct Buffer {
    uint64_t hash;
    uint32_t format, width, height;
    size_t size;
    uint8_t* bytes;
    uint64_t held; // the last frame a tile held it
};

// A copy target: the texture the copies into memory write, kept by the memory's host address and the width, height and
// format a texture map reads it at, so that a tile of exactly those binds it in place of the memory. Its texture is
// columns wide: the width, or a frame copy's display columns.
struct CopyTarget {
    const void* texels;
    uint32_t width, height, format;
    uint32_t columns;
    sl_texture texture;
    uint64_t used; // the last frame a copy wrote it or a tile bound it
};

} // namespace sonar::emu64

struct sl_emu64_textures {
    sl_gx_texture_cache* cache = nullptr;
    sonar::emu64::Tile tiles[SL_EMU64_TILES];
    sonar::emu64::Palette palettes[SL_EMU64_PALETTES];
    sonar::emu64::Found found[SL_EMU64_TILES];
    // While sl_emu64_task's replay runs, the textures its draws found, by their texels' address; unused under
    // validation.
    bool in_task = false;
    sonar::emu64::Seen seen[sonar::emu64::seen_entries];
    uint64_t serial = 0;
    uint64_t frame = 0;
    sonar::emu64::Commands commands{};
    sonar::Vector<sonar::emu64::Buffer> buffers;
    sonar::Vector<uint8_t> scratch; // where a setup converts before its buffer is found
    sonar::Vector<sonar::emu64::CopyTarget> targets;
    // The static ranges, whose texels' hashes are kept by address in statics; none under validation.
    const sonar::emu64::StaticRanges* ranges = nullptr;
    bool validate = false;
    sonar::HashMap<uint64_t, sonar::emu64::StaticTexels> statics;
};

namespace sonar::emu64 {

// A tile's state as texture_matrix, texture_gen and draw_rectangle read it.
struct TileState {
    uint16_t sl, tl;        // settilesize_dolphin_cmds' sl and tl, in sixteenths of a texel
    uint16_t width, height; // texture_info's; 0 until the tile is set up after a reset
    uint8_t shifts, shiftt; // G_SETTILE's, or a Dolphin tile's own
};

TileState tile_state(const sl_emu64_textures& textures, uint32_t tile);

// dirty_check's texture block: sets up each dirty tile from tile to tile + n_tiles + 1, each & 7, and returns
// whether tile 0 or 1 was dirty on entry. tile is 0 or more.
bool texture_block(sl_emu64_textures& textures, int tile, int n_tiles, uint32_t othermode_high);

// dl_G_GEOMETRYMODE's change of G_TEXTURE_GEN: every tile dirty.
void dirty_tiles(sl_emu64_textures& textures);

// texconv_tile's conversion of the N64 texels at source, a row wd texels wide, from (0, 0) to (end_wd, end_ht), into
// a buffer of size bytes kept by its content and the format, width and height GX reads it as, and its bytes' hash,
// sl_hash64 with seed 0. nullptr when out of memory.
const uint8_t* convert_texels(sl_emu64_textures& textures, uintptr_t source, uint32_t wd, uint32_t fmt, uint32_t siz,
                              uint32_t end_wd, uint32_t end_ht, uint32_t line_siz, size_t size, uint32_t format,
                              uint32_t width, uint32_t height, uint64_t& hash);

// The game wrote static data in [begin, end): the static texels' hashes kept over it are dropped.
void forget_texels(sl_emu64_textures& textures, uintptr_t begin, uintptr_t end);

// At a refresh: every static texels' hash is dropped.
void forget_statics(sl_emu64_textures& textures);

// rgba5551_to_rgb5a3.
uint16_t rgba5551_to_rgb5a3(uint16_t rgba5551);

// At sl_emu64_textures_frame: buffers a tile holds are held this frame, and those unheld for 30 frames released.
void buffers_frame(sl_emu64_textures& textures);

// Releases every buffer, at sl_emu64_textures_destroy.
void buffers_release(sl_emu64_textures& textures);

// The texture of the target of a copy into texels, which a texture map reads as format at width x height, made
// columns x height: the target kept, or one made at its first copy and again when its columns change. Every tile
// reads its texels again at its next bind, so one bound to that memory this frame binds the target from its next
// draw. The zero handle, keeping no target, when core refuses the texture or out of memory.
sl_texture copy_target(sl_emu64_textures& textures, const void* texels, uint32_t width, uint32_t height,
                       uint32_t format, uint32_t columns);

// Whether tile tile, 0 to 7, binds a frame copy's target: one of more columns than the tile reads.
bool binds_frame_copy(const sl_emu64_textures& textures, uint32_t tile);

} // namespace sonar::emu64
