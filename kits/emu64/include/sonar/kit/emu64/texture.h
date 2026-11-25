// SPDX-License-Identifier: GPL-3.0-or-later
/* emu64's textures. emu64 keeps eight tiles and sixteen palettes. Its tile commands (dl_G_SETTIMG, dl_G_SETTILE,
   dl_G_SETTILE_DOLPHIN, dl_G_SETTILESIZE, dl_G_LOADBLOCK, dl_G_LOADTILE and dl_G_LOADTLUT) keep each tile's state and
   the TMEM map, and load palettes; dirty_check and setup_texture_tile then point a dirty tile at texels in one of GX's
   texture formats, an N64 tile's after converting them and a Dolphin tile's as they are, with the wrap modes it works
   out for the tile and the point sampling othermode high asks for. The kit keeps the same state, tiles and palettes,
   sets the tiles up when the materials' draw path runs (material.h), and makes a tile a native texture and sampler when
   a draw binds it, through formats/gx's texture cache. The port's emu64 glue hands it the tile commands, or sets tiles
   and loads palettes itself.

   N64 texels are converted as texconv_tile does, read in the console's byte order, into buffers kept by their content:
   setups that convert to the same texels share one, and one no tile has held for 30 frames is released. A Dolphin
   tile's texels stay in place. Either is read when a draw binds the tile, again after the tile or its palette changes
   and at each frame; in one of emu64's tasks, not again where a draw of the task bound the same texels, size, format
   and palette (sl_emu64_bind_tile). A palette is copied when it loads, its entries in the host's byte order; an N64
   palette is converted from RGBA5551 to RGB5A3 as it loads. Memory is read where the commands point, as given, with no
   rounding to the console's 32-byte alignment. No tile has mipmaps, and a tile not point sampled is filtered linearly.
   emu64's debug flags (aflags) are left clear, as the game leaves them. A copy the kit records from a GX list (emu64.h)
   writes a copy target kept for the memory it copies to: a texture of its own for each texel pointer, size and read
   format. A tile that is not CI and whose texels, size and format are a target's binds that target in place of its
   memory, which is then never read; a copy makes every tile bind again from the next draw. A target is released after
   30 frames with no copy into it and no tile binding it. A frame copy on a wider display keeps the display's columns,
   so its target is wider than the tile, and a draw other than the whole frame's rectangle reads its columns squeezed
   into the tile's. Game thread, as the render module's textures are. */
#ifndef SONAR_KIT_EMU64_TEXTURE_H
#define SONAR_KIT_EMU64_TEXTURE_H

#include <sonar/config.h>
#include <sonar/fmt/gx/texture.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

#define SL_EMU64_TILES 8u             /* emu64's NUM_TILES */
#define SL_EMU64_PALETTES 16u         /* emu64's NUM_TLUTS */
#define SL_EMU64_PALETTE_ENTRIES 256u /* the entries a palette keeps: the most a CI8 texel reads */

/* A tile's texture. */
typedef struct sl_emu64_tile {
    const void* texels;      /* NULL: the tile has no texture */
    uint32_t width, height;  /* 1 to 1024 */
    uint32_t format;         /* sl_gx_texture_format */
    uint32_t wrap_s, wrap_t; /* sl_gx_wrap; 3 repeats */
    uint32_t palette;        /* for a CI format, the palette it reads: 0 to 15 */
    int nearest;             /* not 0: point sampled */
} sl_emu64_tile;

typedef struct sl_emu64_textures sl_emu64_textures;

/* emu64's tiles and palettes as emu64_init leaves them: every tile its black texture, 8 x 4 I8 texels of 0x88,
   clamped and linear, and every palette entry 0. NULL when out of memory. */
SL_API sl_emu64_textures* sl_emu64_textures_create(void);
/* Releases the native textures it made: before the render module stops, whose textures they are. NULL is
   ignored. */
SL_API void sl_emu64_textures_destroy(sl_emu64_textures* textures);

/* emu64_init's part of the textures: every tile black, as create leaves it, and the tile commands' state zeroed:
   each tile's G_SETTILE, G_SETTILE_DOLPHIN and G_SETTILESIZE, its size, the image, the TMEM map, the dirty tiles and
   the palette addresses G_LOADTLUT compares. The palettes' entries and the converted texels are kept. NULL is
   ignored. */
SL_API void sl_emu64_textures_reset(sl_emu64_textures* textures);

/* One of emu64's tile commands, w0 and w1 its words: G_SETTIMG, G_SETTILE, G_SETTILE_DOLPHIN, G_SETTILESIZE,
   G_LOADBLOCK, G_LOADTILE or G_LOADTLUT, as its handler keeps it. image is the address seg2k0 resolves the
   command's address to: G_SETTIMG's image, and a Dolphin G_LOADTLUT's palette; the other commands ignore it. Only
   G_SETTILE, G_SETTILE_DOLPHIN and G_SETTILESIZE mark a tile dirty, for the next draw to set up. G_LOADBLOCK writes
   no TMEM map entry past 128, and G_LOADTLUT loads palettes 16 entries apart while entries remain and the palette is
   below 16. Returns 1, or 0, changing nothing, for any other command byte or NULL textures. */
SL_API int sl_emu64_tile_command(sl_emu64_textures* textures, uint32_t w0, uintptr_t w1, const void* image);

/* dl_G_LOADTLUT's load: count RGB5A3 entries copied into palette palette, 0 to 15. It keeps the first 256, and
   entries past count keep what they held. Returns 1, or 0, changing nothing, for a palette past 15 or NULL entries
   with a count. */
SL_API int sl_emu64_load_palette(sl_emu64_textures* textures, uint32_t palette, const uint16_t* entries,
                                 uint32_t count);

/* setup_texture_tile's and dirty_check's tile: tile tile, 0 to 7, is tile's texture until its next setup. It
   touches none of the tile commands' state. Returns 1, or 0, changing nothing, for a tile past 7, a NULL desc, a
   side out of range, a format GX has no texels for, a wrap mode past 3 or a CI format's palette past 15. */
SL_API int sl_emu64_set_tile(sl_emu64_textures* textures, uint32_t tile, const sl_emu64_tile* desc);

/* Tile tile's texture as a native texture, for the draw's texture binding tile, which emu64's TEV stages read as
   texture map tile: its texels, through a CI format's palette, and its sampler. Returns 1, or 0, with out's texture
   the zero handle, which a combiner reads as white, for a tile without texels or when the render module refuses the
   texture; out's sampler is the tile's even then, and zeroed for a tile past 7. Texels are hashed once where they
   cannot change unseen: a tile's setup that converted them keeps their hash, and texels in a static range of the
   sl_emu64 these textures are part of keep theirs by address until sl_emu64_written covers them or
   sl_emu64_refresh; others, and all under SL_EMU64_VALIDATE, are hashed at each frame's first bind. In sl_emu64_task,
   during which memory does not change, texels a draw of the task bound, with the same size, format and palette, bind
   that draw's texture without being read again, from a table of 128 the task keeps; not under SL_EMU64_VALIDATE. */
SL_API int sl_emu64_bind_tile(sl_emu64_textures* textures, uint32_t tile, sl_texture_binding* out);

/* Starts a new frame, once per frame emu64 draws: tiles find their textures again, by the hashes kept for their
   texels or by reading them (sl_emu64_bind_tile), textures nothing has bound for 30 frames are released, and so are
   converted texels no tile has held for 30 frames. */
SL_API void sl_emu64_textures_frame(sl_emu64_textures* textures);

SL_EXTERN_C_END

#endif
