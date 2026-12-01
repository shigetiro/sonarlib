// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GX textures as native textures: for a kit whose middleware hands the GPU textures in GX's encodings at runtime. A
   cache makes a native texture from a texture's levels, decoded to their format's native target (a CI format's to RGBA8
   through its palette), once per content hash of their texels and palette, and releases one that nothing has found for
   30 frames; sl_gx_sampler() maps GX's sampling to a native sampler. Both do as the GX front end, a development
   tool, does for the texture maps a display list or FIFO log sets up. A kit that knows a texture before it is drawn,
   when the game loads it, makes it then (sl_gx_texture_cache_prepare), so that its first draw decodes nothing, and the
   cache holds it until its texels change (sl_gx_texture_cache_texels_changed).

   While a texture pack is in use (sl_texture_get_pack_generation), a texture the cache makes is named as Dolphin names
   it, `tex1_<width>x<height>[_m]_<texels>[_<palette>]_<format>`, `_m` for more than one level given, and made with
   the pack's entry for the first of its names a pack holds (sl_texture_pack_find). A texture made before the packs in
   use changed is looked up in them when it is found again and given its entry, keeping its handle
   (sl_texture_set_pack). While the scene's classes are wanted (sl_texture_get_names_generation), a texture is given
   the same names at its make, and when found again after their generation changed (sl_texture_set_names). A CI
   texture whose indices pass its palette is not named.

   Game thread, as the render module's textures are. */
#ifndef SONAR_FMT_GX_TEXTURE_CACHE_H
#define SONAR_FMT_GX_TEXTURE_CACHE_H

#include <sonar/config.h>
#include <sonar/fmt/gx/texture.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** The most levels a native texture made from GX levels has: a 1024 x 1024 texture's. */
#define SL_GX_MAX_LEVELS 11u

/** The native sampler for GX's sampling of a texture: its wrap modes (3 repeating), its minifying filter nearest for
    NEAR, NEAR_MIP_NEAR and NEAR_MIP_LIN, its magnifying filter nearest for NEAR, its level filter linear for the
    LIN_MIP ones, and its LOD range and bias. Zeroed for a NULL texmap; a NULL out is ignored. Any thread. */
SL_API void sl_gx_sampler(const sl_gx_texmap* texmap, sl_sampler_desc* out);

/** A cache of native textures made from GX levels: sl_gx_texture_cache_create makes one and
    sl_gx_texture_cache_destroy frees it. */
typedef struct sl_gx_texture_cache sl_gx_texture_cache;

/** An empty cache, or NULL when out of memory. Game thread. */
SL_API sl_gx_texture_cache* sl_gx_texture_cache_create(void);
/** Releases the native textures it made and frees the cache: before the render module stops, whose textures they
    are. NULL is ignored. Game thread. */
SL_API void sl_gx_texture_cache_destroy(sl_gx_texture_cache* cache);

/** The native texture for count levels, of which it takes at most SL_GX_MAX_LEVELS: those before the first that is
    not half the last in each side, rounded down to 1, past 1 x 1, of another format or palette, or does not decode
    whole to its target. Made once per content: a hash of their format and sizes, each level's texels' hash and the
    palette. The zero handle when cache or levels is NULL, count is 0, the first level does not decode, memory runs
    out or the render module refuses the texture. The cache owns the texture and releases it once nothing has found
    it for 30 frames; the caller does not release it. Game thread. */
SL_API sl_texture sl_gx_texture_cache_get(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count);
/** As sl_gx_texture_cache_get for one level, whose texels' hash the caller has: sl_hash_xxh3 of the level's size bytes
    with seed 0, as a caller keeps it for texels it holds unchanged. The texels are read only to make the texture. A
    NULL level gives the zero handle. Game thread. */
SL_API sl_texture sl_gx_texture_cache_get_hashed(sl_gx_texture_cache* cache, const sl_gx_texture* level,
                                                 uint64_t texels_hash);

/** As sl_gx_texture_cache_get, made ahead of its first draw, as when the game loads the texture: the texture is held,
    not released however long nothing finds it, until texels_changed is told of a change to any byte from its first
    level's texels to the end of the last level's it took. It is released 30 frames after that, unless found or held
    again. Levels made ahead over bytes held for another texture end that hold, as the bytes are the new texture's now;
    made ahead again from the same bytes, a texture is held once. Out of memory for the hold, the texture is kept as a
    found one is. Game thread. */
SL_API sl_texture sl_gx_texture_cache_prepare(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count);
/** As sl_gx_texture_cache_prepare for one level, whose texels' hash the caller has, as for
    sl_gx_texture_cache_get_hashed. Game thread. */
SL_API sl_texture sl_gx_texture_cache_prepare_hashed(sl_gx_texture_cache* cache, const sl_gx_texture* level,
                                                     uint64_t texels_hash);
/** The size bytes at texels have changed, or are freed: the textures made ahead from any of them are no longer held
    (sl_gx_texture_cache_prepare). Textures found in the cache are found by content, so a change needs no call for
    them. A NULL cache or texels, or a size of 0, is ignored. Game thread. */
SL_API void sl_gx_texture_cache_texels_changed(sl_gx_texture_cache* cache, const void* texels, size_t size);

/** Starts a new frame: textures nothing has found for 30 frames are released, unless held
    (sl_gx_texture_cache_prepare), and when the texture packs in use have changed to others since the last, every
    texture is looked up in them when found again; when the names generation has changed to another nonzero, every
    texture is named again when found. Once per frame drawn. A NULL cache is ignored. Game thread. */
SL_API void sl_gx_texture_cache_frame(sl_gx_texture_cache* cache);

SL_EXTERN_C_END

#endif
