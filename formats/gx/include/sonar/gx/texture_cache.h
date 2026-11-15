/* GX textures as native textures (rendering.md, Resources): for a kit whose middleware hands the GPU textures in
   GX's encodings at runtime. A cache makes a native texture from a texture's levels, decoded to their format's
   native target (a CI format's to RGBA8 through its palette), once per content hash of their texels and palette,
   and releases one that nothing has found for 30 frames; sl_gx_sampler() maps GX's sampling to a native sampler.
   Both do as the GX front end does for the texture maps a display list or FIFO log sets up.

   Game thread, as the render module's textures are. */
#ifndef SONAR_GX_TEXTURE_CACHE_H
#define SONAR_GX_TEXTURE_CACHE_H

#include <sonar/base/config.h>
#include <sonar/gx/texture.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/* The most levels a native texture made from GX levels has: a 1024 x 1024 texture's. */
#define SL_GX_MAX_LEVELS 11u

/* The native sampler for GX's sampling of a texture: its wrap modes (3 repeating), its minifying filter nearest for
   NEAR, NEAR_MIP_NEAR and NEAR_MIP_LIN, its magnifying filter nearest for NEAR, its level filter linear for the
   LIN_MIP ones, and its LOD range and bias. Zeroed for a NULL texmap. */
SL_API void sl_gx_sampler(const sl_gx_texmap* texmap, sl_sampler_desc* out);

typedef struct sl_gx_texture_cache sl_gx_texture_cache;

/* An empty cache, or NULL when out of memory. */
SL_API sl_gx_texture_cache* sl_gx_texture_cache_create(void);
/* Releases the native textures it made: before the render module stops, whose textures they are. NULL is
   ignored. */
SL_API void sl_gx_texture_cache_destroy(sl_gx_texture_cache* cache);

/* The native texture for count levels, of which it takes at most SL_GX_MAX_LEVELS: those before the first that is
   not half the last in each side, rounded down to 1, past 1 x 1, of another format or palette, or does not decode
   whole to its target. Made once per content: a hash of their format and sizes, each level's texels' hash and the
   palette. The zero handle when the first level does not decode or the render module refuses the texture. */
SL_API sl_texture sl_gx_texture_cache_get(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count);
/* As sl_gx_texture_cache_get for one level, whose texels' hash the caller has: sl_hash64 of the level's size bytes
   with seed 0, as a caller keeps it for texels it holds unchanged. The texels are read only to make the texture. */
SL_API sl_texture sl_gx_texture_cache_get_hashed(sl_gx_texture_cache* cache, const sl_gx_texture* level,
                                                 uint64_t texels_hash);

/* Starts a new frame: textures nothing has found for 30 frames are released. Once per frame drawn. */
SL_API void sl_gx_texture_cache_frame(sl_gx_texture_cache* cache);

SL_EXTERN_C_END

#endif
