// GX textures as native textures (texture_cache.h), as the GX front end's find_texture makes and keeps them: the
// levels hashed with their palette, decoded once per hash, and released once unfound for 30 frames; and while a
// texture pack is in use, each made with the pack's entry for its Dolphin names, or given it when found again after
// the packs changed.
#include <sonar/gx/texture_cache.h>

#include "pack_name.hpp"

#include <sonar/base/hash.h>
#include <sonar/base/hash_map.hpp>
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
    bool stale;    // made before the texture packs in use changed, and not found since: in stale, not index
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
    sonar::HashMap<uint64_t, uint32_t> index; // a texture's hash, to its place in textures
    // The textures made before the texture packs in use changed, until found again and looked up in them: a hit in
    // index costs what it does without packs.
    sonar::HashMap<uint64_t, uint32_t> stale;
    uint64_t frame = 0;
    uint32_t packs = 0;             // the texture packs' generation at the frame's start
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

namespace {

// The texture for count levels, as sl_gx_texture_cache_get makes it; known, when given, is the first level's texels'
// hash, sl_hash64 of its size bytes with seed 0, which the caller has.
sl_texture get_levels(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count, const uint64_t* known) {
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

    // The header, each level's texels' hash, then the palette.
    sl_hash_state state;
    sl_hash_reset(&state, texture_seed);
    const uint32_t header[6] = {static_cast<uint32_t>(first.format),
                                first.width,
                                first.height,
                                n,
                                static_cast<uint32_t>(target),
                                first.tlut ? static_cast<uint32_t>(first.tlut_format) : 0u};
    sl_hash_update(&state, header, sizeof header);
    uint64_t texels[SL_GX_MAX_LEVELS];
    for (uint32_t i = 0; i < n; ++i)
        texels[i] = i == 0 && known ? *known : sl_hash64(levels[i].data, levels[i].size, 0);
    sl_hash_update(&state, texels, sizeof texels[0] * n);
    if (first.tlut)
        sl_hash_update(&state, first.tlut, size_t{first.tlut_count} * 2);
    const uint64_t hash = sl_hash_digest(&state);
    if (const uint32_t* found = cache->index.find(hash)) {
        CachedTexture& t = cache->textures[*found];
        t.used = cache->frame;
        return t.handle;
    }

    // While a pack is in use, its entry for the texture's names.
    const auto pack_entry = [&] {
        sonar::gx::PackNames names;
        return sonar::gx::pack_names(first, count > 1, &names)
                   ? sl_texture_pack_find(names.list, sonar::gx::PackNames::count)
                   : uint64_t{0};
    };

    // A texture made before the packs changed: looked up in those in use, it keeps its handle.
    if (!cache->stale.empty()) {
        if (const uint32_t* found = cache->stale.find(hash)) {
            const uint32_t place = *found;
            CachedTexture& t = cache->textures[place];
            t.used = cache->frame;
            if (!cache->index.try_emplace(hash, place).value)
                return t.handle; // looked up when found again
            (void)cache->stale.erase(hash);
            t.stale = false;
            if (sl_texture_pack_generation() != 0)
                sl_texture_set_pack(t.handle, pack_entry());
            return t.handle;
        }
    }

    const uint64_t pack = sl_texture_pack_generation() != 0 ? pack_entry() : 0;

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
    d.pack = pack;
    const sl_texture handle = sl_texture_create(&d);
    if (!handle.id)
        return {};
    const auto place = static_cast<uint32_t>(cache->textures.size());
    if (!cache->textures.push_back({hash, handle, false, cache->frame})) {
        sl_texture_release(handle);
        return {};
    }
    if (!cache->index.try_emplace(hash, place).value) {
        cache->textures.pop_back();
        sl_texture_release(handle);
        return {};
    }
    return handle;
}

} // namespace

sl_texture sl_gx_texture_cache_get(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count) {
    return get_levels(cache, levels, count, nullptr);
}

sl_texture sl_gx_texture_cache_get_hashed(sl_gx_texture_cache* cache, const sl_gx_texture* level,
                                          uint64_t texels_hash) {
    return get_levels(cache, level, 1, &texels_hash);
}

// The render module keeps a released texture until the frames that drew it are done with it.
void sl_gx_texture_cache_frame(sl_gx_texture_cache* cache) {
    if (!cache)
        return;
    ++cache->frame;
    // Packs turned on or to others: every texture is looked up in them when found again. Turned off, the render
    // module draws every texture as it is.
    const uint32_t packs = sl_texture_pack_generation();
    if (packs != cache->packs && packs != 0) {
        for (size_t i = 0; i < cache->textures.size(); ++i) {
            CachedTexture& t = cache->textures[i];
            if (!t.stale && cache->stale.try_emplace(t.hash, static_cast<uint32_t>(i)).value) {
                (void)cache->index.erase(t.hash);
                t.stale = true;
            }
        }
    }
    cache->packs = packs;
    size_t kept = 0;
    for (size_t i = 0; i < cache->textures.size(); ++i) {
        const CachedTexture t = cache->textures[i];
        sonar::HashMap<uint64_t, uint32_t>& map = t.stale ? cache->stale : cache->index;
        if (cache->frame - t.used > frames_kept) {
            sl_texture_release(t.handle);
            (void)map.erase(t.hash);
        } else {
            if (kept != i)
                *map.find(t.hash) = static_cast<uint32_t>(kept);
            cache->textures[kept++] = t;
        }
    }
    (void)cache->textures.resize(kept); // shrinking cannot fail
}
