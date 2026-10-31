/* GX textures (rendering.md, Resources): decoding the GameCube's and Wii's texture encodings into the formats the
   render module takes. The importer converts textures with these once; textures the game writes at runtime go
   through them too, cached by content hash.

   Encodings. GX stores a texture in tiles of 32 bytes (64 for RGBA8), row by row of tiles, each tile's texels row
   by row, multi-byte values big-endian. A texture's size rounds up to whole tiles: 8 x 8 texels for I4, CI4 and
   CMPR, 8 x 4 for I8, IA4 and CI8, and 4 x 4 for the rest. Each mip level is its own tiled image, the next
   starting where the last ends.

   Targets. Each format decodes to RGBA8, and to the native target rendering.md gives it:
     I4, I8           R8: the intensity, swizzled to every channel in the sampler
     IA4, IA8         RG8: the intensity in R, the alpha in G
     RGB565           RGB565, where the GPU has it
     CMPR             BC1, block by block: the encoded bits unchanged, so the GPU samples the original data. BC1
                      interpolates its 4-color blocks at thirds where the GameCube blends at 3/8 and 5/8, and its
                      3-color blocks' transparent texels are black where the GameCube's are the colors' average;
                      RGBA8 decodes as the GameCube does.
     CI4, CI8         INDEX8: the palette indices, for a palette that changes at runtime; RGBA8 through a static
     CI14X2           INDEX16                                         palette
   Decoded images are tightly packed rows, top row first; BC1 is rows of 4 x 4 blocks of 8 bytes.

   Every function is pure and thread-safe, and never allocates. */
#ifndef SONAR_GX_TEXTURE_H
#define SONAR_GX_TEXTURE_H

#include <sonar/base/config.h>

SL_EXTERN_C_BEGIN

/* Largest width and height GX can address. */
#define SL_GX_TEXTURE_MAX_SIZE 1024u
/* Most palette entries: CI14X2's 14-bit indices. */
#define SL_GX_TLUT_MAX_ENTRIES 16384u

/* Texture formats, numbered as GX's texture image register numbers them. */
typedef enum sl_gx_texture_format {
    SL_GX_TF_I4 = 0x0,
    SL_GX_TF_I8 = 0x1,
    SL_GX_TF_IA4 = 0x2, /* alpha in the high nibble */
    SL_GX_TF_IA8 = 0x3, /* alpha in the first byte */
    SL_GX_TF_RGB565 = 0x4,
    SL_GX_TF_RGB5A3 = 0x5, /* RGB555 when the top bit is set, else 3 bits of alpha and RGB444 */
    SL_GX_TF_RGBA8 = 0x6,  /* each tile holds the texels' AR pairs, then their GB pairs */
    SL_GX_TF_CI4 = 0x8,
    SL_GX_TF_CI8 = 0x9,
    SL_GX_TF_CI14X2 = 0xA, /* 14-bit indices in 16 bits; the top 2 are ignored */
    SL_GX_TF_CMPR = 0xE    /* each tile holds four DXT1-like blocks: top left, top right, bottom left, bottom right */
} sl_gx_texture_format;

/* Palette entry formats, as GX numbers them. Entries are 16-bit, big-endian. */
typedef enum sl_gx_tlut_format {
    SL_GX_TL_IA8 = 0x0,
    SL_GX_TL_RGB565 = 0x1,
    SL_GX_TL_RGB5A3 = 0x2
} sl_gx_tlut_format;

typedef enum sl_gx_target {
    SL_GX_TARGET_RGBA8 = 0,
    SL_GX_TARGET_R8 = 1,
    SL_GX_TARGET_RG8 = 2,
    SL_GX_TARGET_RGB565 = 3, /* 16 bits, little-endian, red in the top 5 */
    SL_GX_TARGET_BC1 = 4,
    SL_GX_TARGET_INDEX8 = 5,
    SL_GX_TARGET_INDEX16 = 6 /* 16 bits, little-endian */
} sl_gx_target;

/* One mip level of a texture. */
typedef struct sl_gx_texture {
    sl_gx_texture_format format;
    uint32_t width, height; /* 1 to SL_GX_TEXTURE_MAX_SIZE */
    const void* data;       /* the encoded level */
    size_t size;            /* bytes at data: at least sl_gx_texture_size() */
    /* The palette, for a CI format decoded to RGBA8: tlut_count entries at tlut. An index past the last entry
       reads as transparent black. */
    const void* tlut;
    sl_gx_tlut_format tlut_format;
    uint32_t tlut_count; /* at most SL_GX_TLUT_MAX_ENTRIES */
} sl_gx_texture;

/* Bytes one level of width x height takes in GX memory, rounded up to whole tiles. 0 for an unknown format or a
   size out of range. */
SL_API size_t sl_gx_texture_size(sl_gx_texture_format format, uint32_t width, uint32_t height);

/* The format's native target, as the table above gives it; CI formats give their index target. */
SL_API sl_gx_target sl_gx_native_target(sl_gx_texture_format format);

/* Bytes the texture decodes to in target. 0 when the descriptor is invalid (an unknown format, a size out of
   range, too little data, a CI format to RGBA8 without a palette) or the target is not one the format decodes
   to. */
SL_API size_t sl_gx_texture_decoded_size(const sl_gx_texture* texture, sl_gx_target target);

/* Decodes the texture into out, which holds out_size bytes, and returns the bytes written:
   sl_gx_texture_decoded_size(), or 0, writing nothing, when that is 0 or more than out_size. */
SL_API size_t sl_gx_texture_decode(const sl_gx_texture* texture, sl_gx_target target, void* out, size_t out_size);

/* Decodes count palette entries to RGBA8, 4 bytes each, for a palette texture that a shader looks indices up in.
   Returns the bytes written: 0, writing nothing, for an unknown format, a count of 0 or past
   SL_GX_TLUT_MAX_ENTRIES, a null pointer, or out_size below count * 4. */
SL_API size_t sl_gx_tlut_decode(sl_gx_tlut_format format, const void* tlut, uint32_t count, void* out,
                                size_t out_size);

SL_EXTERN_C_END

#endif
