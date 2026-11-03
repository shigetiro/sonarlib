// GX textures as native textures (texture_cache.h), as the GX front end's find_texture makes and keeps them: the
// levels hashed with their palette, decoded once per hash, and released once unfound for 30 frames.
#include <sonar/gx/texture_cache.h>

#include <sonar/base/hash.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstdint>

namespace {

constexpr uint64_t texture_seed = 0x736c677874637831; // "slgxtcx1"
constexpr uint64_t frames_kept = 30;                  // frames a texture nothing binds stays cached for

// A native texture made from GX levels, found again by their hash.
struct CachedTexture {
    uint64_t hash;
    sl_texture handle;
    uint64_t used; // the frame that last found it
};

sl_wrap native_wrap(uint32_t wrap) {
    if (wrap == SL_GX_CLAMP)
        return SL_WRAP_CLAMP;
    return wrap == SL_GX_MIRROR ? SL_WRAP_MIRROR : SL_WRAP_REPEAT; // 3 repeats
}

// Bytes core takes one level of a texture in target in: sl_texture_desc's packing.
size_t native_level_bytes(sl_gx_target target, uint32_t width, uint32_t height) {
    const size_t w = width, h = height;
    switch (target) {
    case SL_GX_TARGET_RGBA8: return w * h * 4;
    case SL_GX_TARGET_R8: return w * h;
    case SL_GX_TARGET_RG8:
    case SL_GX_TARGET_RGB565: return w * h * 2;
    case SL_GX_TARGET_BC1: return ((w + 3) / 4) * ((h + 3) / 4) * 8;
    default: return 0;
    }
}

uint32_t halved(uint32_t size, uint32_t level) { return size >> level > 1 ? size >> level : 1u; }

} // namespace

struct sl_gx_texture_cache {
    sonar::Vector<CachedTexture> textures;
    uint64_t frame = 0;
    sonar::Vector<uint8_t> decoded; // a texture's levels, decoded for sl_texture_create
};

void sl_gx_sampler(const sl_gx_texmap* texmap, sl_sampler_desc* out) {
    if (!out)
        return;
    *out = {};
    if (!texmap)
        return;
    const uint32_t min = texmap->min_filter;
    out->wrap_u = native_wrap(texmap->wrap_s);
    out->wrap_v = native_wrap(texmap->wrap_t);
    out->min_filter = min == SL_GX_NEAR || min == SL_GX_NEAR_MIP_NEAR || min == SL_GX_NEAR_MIP_LIN ? SL_FILTER_NEAREST
                                                                                                   : SL_FILTER_LINEAR;
    out->mag_filter = texmap->mag_filter == SL_GX_NEAR ? SL_FILTER_NEAREST : SL_FILTER_LINEAR;
    out->mip_filter = min == SL_GX_NEAR_MIP_LIN || min == SL_GX_LIN_MIP_LIN ? SL_FILTER_LINEAR : SL_FILTER_NEAREST;
    out->min_lod = texmap->min_lod;
    out->max_lod = texmap->max_lod;
    out->lod_bias = texmap->lod_bias;
}

sl_gx_texture_cache* sl_gx_texture_cache_create(void) { return sonar::mem_new<sl_gx_texture_cache>(); }

void sl_gx_texture_cache_destroy(sl_gx_texture_cache* cache) {
    if (!cache)
        return;
    for (const CachedTexture& t : cache->textures)
        sl_texture_release(t.handle);
    sonar::mem_delete(cache);
}

sl_texture sl_gx_texture_cache_get(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count) {
    if (!cache || !levels || count == 0)
        return {};
    if (count > SL_GX_MAX_LEVELS)
        count = SL_GX_MAX_LEVELS;
    const sl_gx_texture& first = levels[0];
    sl_gx_target target = sl_gx_native_target(first.format);
    if (target > SL_GX_TARGET_BC1)
        target = SL_GX_TARGET_RGBA8;

    // The levels that decode whole, each half the last's size, down to 1 x 1, of the first's format and palette.
    uint32_t n = 0;
    size_t total = 0;
    for (; n < count; ++n) {
        const sl_gx_texture& t = levels[n];
        const size_t bytes = native_level_bytes(target, t.width, t.height);
        if ((n && halved(first.width, n - 1) == 1 && halved(first.height, n - 1) == 1) || t.format != first.format ||
            t.width != halved(first.width, n) || t.height != halved(first.height, n) ||
            (n && (t.tlut != first.tlut || t.tlut_format != first.tlut_format || t.tlut_count != first.tlut_count)) ||
            !bytes || sl_gx_texture_decoded_size(&t, target) != bytes)
            break;
        total += bytes;
    }
    if (n == 0)
        return {};

    sl_hash_state state;
    sl_hash_reset(&state, texture_seed);
    const uint32_t header[6] = {static_cast<uint32_t>(first.format),
                                first.width,
                                first.height,
                                n,
                                static_cast<uint32_t>(target),
                                first.tlut ? static_cast<uint32_t>(first.tlut_format) : 0u};
    sl_hash_update(&state, header, sizeof header);
    for (uint32_t i = 0; i < n; ++i)
        sl_hash_update(&state, levels[i].data, levels[i].size);
    if (first.tlut)
        sl_hash_update(&state, first.tlut, size_t{first.tlut_count} * 2);
    const uint64_t hash = sl_hash_digest(&state);
    for (CachedTexture& t : cache->textures)
        if (t.hash == hash) {
            t.used = cache->frame;
            return t.handle;
        }

    if (!cache->decoded.resize(total))
        return {};
    size_t offset = 0;
    for (uint32_t i = 0; i < n; ++i)
        offset += sl_gx_texture_decode(&levels[i], target, cache->decoded.data() + offset, total - offset);
    sl_texture_desc d{};
    d.width = first.width;
    d.height = first.height;
    d.format = static_cast<sl_texture_format>(target);
    d.mip_count = n;
    d.data = cache->decoded.data();
    d.debug_name = "gx texture";
    const sl_texture handle = sl_texture_create(&d);
    if (!handle.id)
        return {};
    if (!cache->textures.push_back({hash, handle, cache->frame})) {
        sl_texture_release(handle);
        return {};
    }
    return handle;
}

// The render module keeps a released texture until the frames that drew it are done with it.
void sl_gx_texture_cache_frame(sl_gx_texture_cache* cache) {
    if (!cache)
        return;
    ++cache->frame;
    size_t kept = 0;
    for (size_t i = 0; i < cache->textures.size(); ++i) {
        if (cache->frame - cache->textures[i].used > frames_kept)
            sl_texture_release(cache->textures[i].handle);
        else
            cache->textures[kept++] = cache->textures[i];
    }
    (void)cache->textures.resize(kept); // shrinking cannot fail
}
