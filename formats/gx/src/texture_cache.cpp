// SPDX-License-Identifier: GPL-3.0-or-later
// GX textures as native textures (texture_cache.h), as the GX front end's find_texture makes and keeps them: the
// levels hashed with their palette, decoded once per hash, and released once unfound for 30 frames, or, made ahead
// (sl_gx_texture_cache_prepare), held until their texels change and released 30 unfound frames after; while a texture
// pack is in use, each made with the pack's entry for its Dolphin names, or given it when found again after the packs
// changed; and while the scene's classes are wanted, each given those names at its make, or when found again after
// their generation changed.
#include <sonar/fmt/gx/texture_cache.h>

#include "pack_name.hpp"

#include <sonar/hash.h>
#include <sonar/base/config.h>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstdint>
#if defined(SL_PLATFORM_DREAMCAST)
#include <malloc.h>
extern "C" void* sbrk(int);
extern "C" uint32_t _arch_mem_top;
#endif

namespace {

constexpr uint64_t texture_seed = 0x736c677874637831; // "slgxtcx1"
#if defined(SL_PLATFORM_DREAMCAST)
constexpr uint64_t frames_kept = 6; // release finished transition/logo textures promptly from PowerVR2 VRAM
#else
constexpr uint64_t frames_kept = 30; // frames a texture nothing binds stays cached for
#endif

// A native texture made from GX levels, found again by their hash.
struct CachedTexture {
    uint64_t hash;
    sl_texture handle;
    bool stale;     // made before the packs in use or the names generation changed, and not found since: in stale
    uint64_t used;  // the frame that last found it
    uint32_t packs; // the texture packs' generation it was made or looked up in; 0: none
    uint32_t names; // the names generation it was named in (sl_texture_get_names_generation); 0: none
    uint32_t holds; // the holds on it (Hold): released only with none
};

// Texels a texture was made ahead from, holding it until they change: the bytes from begin to end, and its hash.
struct Hold {
    uintptr_t begin;
    uintptr_t end;
    uint64_t hash;
};

// What get_levels took: the texture's hash and how many of the levels.
struct Taken {
    uint64_t hash;
    uint32_t levels;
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
    // The textures made before the texture packs in use or the names generation changed, until found again and
    // looked up in them or named: a hit in index costs what it does without packs or classes.
    sonar::HashMap<uint64_t, uint32_t> stale;
    uint64_t frame = 0;
    uint32_t packs = 0;             // the texture packs' generation at the frame's start
    uint32_t names = 0;             // the names generation at the frame's start
    sonar::Vector<uint8_t> decoded; // a texture's levels, decoded for sl_texture_create
    sonar::Vector<Hold> holds;      // the texels textures were made ahead from, unchanged since
};

void sl_gx_sampler(const sl_gx_texmap* texmap, sl_sampler_desc* out) {
    if (!out)
        return;
    if (!texmap) {
        *out = {};
        return;
    }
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
// hash, sl_hash_xxh3 of its size bytes with seed 0, which the caller has. What it took goes in taken, when given.
sl_texture get_levels(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count, const uint64_t* known,
                      Taken* taken = nullptr) {
    if (!cache || !levels || count == 0)
        return {};
    if (count > SL_GX_MAX_LEVELS)
        count = SL_GX_MAX_LEVELS;
#if defined(SL_PLATFORM_DREAMCAST)
    // PowerVR2 FixedSink uploads level 0 only; skip decoding mip levels to avoid 1.33x RGBA8 decode RAM spikes.
    count = 1;
#endif
    const sl_gx_texture& first = levels[0];
    sl_gx_target target = sl_gx_native_target(first.format);
#if defined(SL_PLATFORM_DREAMCAST)
    // PowerVR2 has no hardware BC1; decode CMPR directly through the 8-row 16-bit banded path.
    if (target >= SL_GX_TARGET_BC1)
        target = SL_GX_TARGET_RGBA8;
#else
    if (target > SL_GX_TARGET_BC1)
        target = SL_GX_TARGET_RGBA8;
#endif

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
    const uint32_t header[6] = {static_cast<uint32_t>(first.format),
                                first.width,
                                first.height,
                                n,
                                static_cast<uint32_t>(target),
                                first.tlut ? static_cast<uint32_t>(first.tlut_format) : 0u};
    uint64_t hash;
    if (n == 1 && !first.tlut) {
        const uint64_t texel_hash = known ? *known : sl_hash_xxh3(levels[0].data, levels[0].size, 0);
        uint8_t key[sizeof header + sizeof texel_hash];
        std::memcpy(key, header, sizeof header);
        std::memcpy(key + sizeof header, &texel_hash, sizeof texel_hash);
        hash = sl_hash_xxh3(key, sizeof key, texture_seed);
    } else {
        sl_hash_state state;
        sl_hash_reset(&state, texture_seed);
        sl_hash_update(&state, header, sizeof header);
        uint64_t texels[SL_GX_MAX_LEVELS];
        for (uint32_t i = 0; i < n; ++i)
            texels[i] = i == 0 && known ? *known : sl_hash_xxh3(levels[i].data, levels[i].size, 0);
        sl_hash_update(&state, texels, sizeof texels[0] * n);
        if (first.tlut)
            sl_hash_update(&state, first.tlut, size_t{first.tlut_count} * 2);
        hash = sl_hash_digest(&state);
    }
    if (taken)
        *taken = {hash, n};
    if (const uint32_t* found = cache->index.find(hash)) {
        CachedTexture& t = cache->textures[*found];
        t.used = cache->frame;
        return t.handle;
    }

    // The texture's Dolphin names, computed once, while a pack is in use or classes are wanted: nullptr for none.
    sonar::gx::PackNames names;
    int named = -1;
    const auto name_list = [&]() -> const char* const* {
        if (named < 0)
            named = sonar::gx::pack_names(first, count > 1, &names) ? 1 : 0;
        return named ? names.list : nullptr;
    };
    const auto pack_entry = [&] {
        const char* const* list = name_list();
        return list ? sl_texture_pack_find(list, sonar::gx::PackNames::count) : uint64_t{0};
    };
    const uint32_t packs = sl_texture_get_pack_generation();
    const uint32_t classes = sl_texture_get_names_generation();

    // A texture made before the packs or the names generation changed: looked up in the packs in use, or named, it
    // keeps its handle.
    if (!cache->stale.empty()) {
        if (const uint32_t* found = cache->stale.find(hash)) {
            const uint32_t place = *found;
            CachedTexture& t = cache->textures[place];
            t.used = cache->frame;
            if (!cache->index.try_emplace(hash, place).value)
                return t.handle; // looked up when found again
            (void)cache->stale.erase(hash);
            t.stale = false;
            if (packs != 0 && t.packs != packs)
                sl_texture_set_pack(t.handle, pack_entry());
            t.packs = packs;
            if (classes != 0 && t.names != classes)
                if (const char* const* list = name_list())
                    sl_texture_set_names(t.handle, list, sonar::gx::PackNames::count);
            t.names = classes;
            return t.handle;
        }
    }

    const uint64_t pack = packs != 0 ? pack_entry() : 0;

    sl_texture handle{};
#if defined(SL_PLATFORM_CONSOLE)
    if (n == 1 &&
        (target == SL_GX_TARGET_RGBA8 || target == SL_GX_TARGET_RGB565 || target == SL_GX_TARGET_RG8 ||
         target == SL_GX_TARGET_R8) &&
        size_t{first.width} * first.height >= 16384u && (first.width & 7u) == 0 && (first.height & 7u) == 0) {
        // Decode large GX textures (including 128x128/256x256 CI4/CI8/RGB5A3/RGB565/IA4/IA8 and 512x256 I4/I8 font
        // atlases) in 8-row GX tile bands into compact 8/16-bit pixels (max 128 KiB), falling back to 2x2
        // half-resolution (32 KiB) if fragmented console RAM cannot satisfy 128 KiB, so textures never drop out or
        // retry every frame.
        const uint32_t band_h = 8u;
        const size_t band_src = sl_gx_texture_size(first.format, first.width, band_h);
        const size_t band_bpp = target == SL_GX_TARGET_RGBA8 ? 4u : (target == SL_GX_TARGET_R8 ? 1u : 2u);
        const size_t out_bpp = target == SL_GX_TARGET_R8 ? 1u : 2u;
        const size_t band_bytes = size_t{first.width} * band_h * band_bpp;
        uint32_t out_w = first.width;
        uint32_t out_h = first.height;
        bool half_res = false;
        if (size_t{out_w} * out_h > 65536u && out_w >= 16u && out_h >= 16u) {
            out_w >>= 1;
            out_h >>= 1;
            half_res = true;
        }
#if defined(SL_PLATFORM_DREAMCAST)
        if (!half_res && size_t{out_w} * out_h * out_bpp >= 131072u && out_w >= 16u && out_h >= 16u) {
            const uintptr_t cur_brk = reinterpret_cast<uintptr_t>(sbrk(0));
            const uintptr_t mem_top = static_cast<uintptr_t>(_arch_mem_top);
            const struct mallinfo mi = mallinfo();
            const size_t free_ram = (mem_top > cur_brk ? (mem_top - cur_brk) : 0u) + static_cast<size_t>(mi.fordblks);
            if (free_ram < (768u << 10)) {
                out_w >>= 1;
                out_h >>= 1;
                half_res = true;
            }
        }
#endif
        size_t out_bytes = size_t{out_w} * out_h * out_bpp;
        sonar::Vector<uint8_t> band_buf;
        if (band_src > 0 && band_buf.resize(band_bytes)) {
            if (out_bytes > cache->decoded.capacity())
                sonar::Vector<uint8_t>{}.swap(cache->decoded);
            bool got_dst = cache->decoded.resize(out_bytes);
            if (!got_dst && !half_res && out_w >= 16u && out_h >= 16u) {
                out_w >>= 1;
                out_h >>= 1;
                out_bytes = size_t{out_w} * out_h * out_bpp;
                half_res = true;
                got_dst = cache->decoded.resize(out_bytes);
            }
            if (got_dst) {
                bool ok = true;
                auto* dst8 = cache->decoded.data();
                auto* dst16 = reinterpret_cast<uint16_t*>(dst8);
                const auto* src_base = static_cast<const uint8_t*>(first.data);
                for (uint32_t y = 0; y < first.height; y += band_h) {
                    sl_gx_texture band = first;
                    band.height = band_h;
                    band.data = src_base + size_t{y / band_h} * band_src;
                    band.size = band_src;
                    if (sl_gx_texture_decode(&band, target, band_buf.data(), band_bytes) != band_bytes) {
                        ok = false;
                        break;
                    }
                    if (target == SL_GX_TARGET_RGBA8) {
                        const uint8_t* bp = band_buf.data();
                        if (!half_res) {
                            const size_t px_count = size_t{first.width} * band_h;
                            uint16_t* row_dst = dst16 + size_t{y} * first.width;
                            for (size_t k = 0; k < px_count; ++k) {
                                const uint8_t* px = bp + k * 4u;
                                row_dst[k] = static_cast<uint16_t>(((px[0] >> 4) << 12) | ((px[1] >> 4) << 8) |
                                                                   ((px[2] >> 4) << 4) | (px[3] >> 4));
                            }
                        } else {
                            const uint32_t out_band_h = band_h >> 1;
                            const size_t src_stride = size_t{first.width} * 4u;
                            for (uint32_t by = 0; by < out_band_h; ++by) {
                                const uint8_t* r0 = bp + size_t{by * 2u} * src_stride;
                                const uint8_t* r1 = r0 + src_stride;
                                uint16_t* row_dst = dst16 + size_t{(y >> 1) + by} * out_w;
                                for (uint32_t bx = 0; bx < out_w; ++bx) {
                                    const uint8_t* p00 = r0 + size_t{bx * 2u} * 4u;
                                    const uint8_t* p01 = p00 + 4u;
                                    const uint8_t* p10 = r1 + size_t{bx * 2u} * 4u;
                                    const uint8_t* p11 = p10 + 4u;
                                    const uint32_t r = (uint32_t{p00[0]} + p01[0] + p10[0] + p11[0] + 2u) >> 6;
                                    const uint32_t g = (uint32_t{p00[1]} + p01[1] + p10[1] + p11[1] + 2u) >> 6;
                                    const uint32_t b = (uint32_t{p00[2]} + p01[2] + p10[2] + p11[2] + 2u) >> 6;
                                    const uint32_t a = (uint32_t{p00[3]} + p01[3] + p10[3] + p11[3] + 2u) >> 6;
                                    row_dst[bx] = static_cast<uint16_t>((r << 12) | (g << 8) | (b << 4) | a);
                                }
                            }
                        }
                    } else if (target == SL_GX_TARGET_R8) {
                        const uint8_t* bp = band_buf.data();
                        if (!half_res) {
                            std::memcpy(dst8 + size_t{y} * first.width, bp, band_bytes);
                        } else {
                            const uint32_t out_band_h = band_h >> 1;
                            for (uint32_t by = 0; by < out_band_h; ++by) {
                                const uint8_t* r0 = bp + size_t{by * 2u} * first.width;
                                const uint8_t* r1 = r0 + first.width;
                                uint8_t* row_dst = dst8 + size_t{(y >> 1) + by} * out_w;
                                for (uint32_t bx = 0; bx < out_w; ++bx) {
                                    const size_t sx = size_t{bx} * 2u;
                                    row_dst[bx] = static_cast<uint8_t>(
                                        (uint32_t{r0[sx]} + r0[sx + 1u] + r1[sx] + r1[sx + 1u] + 2u) >> 2);
                                }
                            }
                        }
                    } else {
                        const auto* bp16 = reinterpret_cast<const uint16_t*>(band_buf.data());
                        if (!half_res) {
                            std::memcpy(dst16 + size_t{y} * first.width, bp16, band_bytes);
                        } else {
                            const uint32_t out_band_h = band_h >> 1;
                            for (uint32_t by = 0; by < out_band_h; ++by) {
                                const uint16_t* r0 = bp16 + size_t{by * 2u} * first.width;
                                uint16_t* row_dst = dst16 + size_t{(y >> 1) + by} * out_w;
                                for (uint32_t bx = 0; bx < out_w; ++bx)
                                    row_dst[bx] = r0[bx * 2u];
                            }
                        }
                    }
                }
                band_buf = sonar::Vector<uint8_t>{};
                if (ok) {
                    sl_texture_desc d{};
                    d.width = out_w;
                    d.height = out_h;
                    d.format =
                        target == SL_GX_TARGET_RGBA8 ? SL_TEXTURE_RGBA4444 : static_cast<sl_texture_format>(target);
                    d.mip_count = 1;
                    d.data = cache->decoded.data();
                    d.debug_name = "gx texture";
                    d.pack = pack;
                    handle = sl_texture_create(&d);
                }
                if (cache->decoded.capacity() > 32768u)
                    sonar::Vector<uint8_t>{}.swap(cache->decoded);
            }
        }
    } else
#endif
    {
#if defined(SL_PLATFORM_CONSOLE)
        if (total > cache->decoded.capacity())
            sonar::Vector<uint8_t>{}.swap(cache->decoded);
#endif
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
        handle = sl_texture_create(&d);
#if defined(SL_PLATFORM_CONSOLE)
        if (cache->decoded.capacity() > 65536u)
            sonar::Vector<uint8_t>{}.swap(cache->decoded);
#endif
    }
    if (!handle.id)
        return {};
    const auto place = static_cast<uint32_t>(cache->textures.size());
    if (classes != 0)
        if (const char* const* list = name_list())
            sl_texture_set_names(handle, list, sonar::gx::PackNames::count);
    if (!cache->textures.push_back({hash, handle, false, cache->frame, packs, classes, 0u})) {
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

// The texture made with hash, in index or in stale; nullptr for none.
CachedTexture* texture_of(sl_gx_texture_cache* cache, uint64_t hash) {
    const uint32_t* place = cache->index.find(hash);
    if (!place && !cache->stale.empty())
        place = cache->stale.find(hash);
    return place ? &cache->textures[*place] : nullptr;
}

// Ends hold i: its texture is released once unfound for 30 frames from now, with no other hold on it.
void end_hold(sl_gx_texture_cache* cache, size_t i) {
    if (CachedTexture* t = texture_of(cache, cache->holds[i].hash)) {
        if (t->holds)
            --t->holds;
        t->used = cache->frame;
    }
    cache->holds.swap_remove(i);
}

// As get_levels, and holds the texture made or found until its levels' texels change: the bytes from the first's to
// the end of the last, whose holds for other textures end, as those texels are this texture's now.
sl_texture prepare_levels(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count,
                          const uint64_t* known) {
    Taken taken{};
    const sl_texture handle = get_levels(cache, levels, count, known, &taken);
    if (!handle.id)
        return handle;
    uintptr_t begin = UINTPTR_MAX, end = 0;
    for (uint32_t i = 0; i < taken.levels; ++i) {
        const auto at = reinterpret_cast<uintptr_t>(levels[i].data);
        begin = at < begin ? at : begin;
        end = at + levels[i].size > end ? at + levels[i].size : end;
    }
    for (size_t i = 0; i < cache->holds.size();) {
        const Hold& h = cache->holds[i];
        if (h.begin == begin && h.end == end && h.hash == taken.hash)
            return handle; // held already
        if (h.begin < end && begin < h.end)
            end_hold(cache, i);
        else
            ++i;
    }
    // Out of memory for the hold, the texture is kept as a found one is.
    CachedTexture* t = texture_of(cache, taken.hash);
    if (t && cache->holds.push_back({begin, end, taken.hash}))
        ++t->holds;
    return handle;
}

} // namespace

sl_texture sl_gx_texture_cache_prepare(sl_gx_texture_cache* cache, const sl_gx_texture* levels, uint32_t count) {
    return prepare_levels(cache, levels, count, nullptr);
}

sl_texture sl_gx_texture_cache_prepare_hashed(sl_gx_texture_cache* cache, const sl_gx_texture* level,
                                              uint64_t texels_hash) {
    return prepare_levels(cache, level, 1, &texels_hash);
}

void sl_gx_texture_cache_texels_changed(sl_gx_texture_cache* cache, const void* texels, size_t size) {
    if (!cache || !texels || size == 0)
        return;
    const auto begin = reinterpret_cast<uintptr_t>(texels);
    const uintptr_t end = begin + size;
    for (size_t i = 0; i < cache->holds.size();) {
        if (cache->holds[i].begin < end && begin < cache->holds[i].end)
            end_hold(cache, i);
        else
            ++i;
    }
}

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
    // module draws every texture as it is. So too for the names, while classes are wanted.
    const uint32_t packs = sl_texture_get_pack_generation();
    const uint32_t names = sl_texture_get_names_generation();
    if ((packs != cache->packs && packs != 0) || (names != cache->names && names != 0)) {
        for (size_t i = 0; i < cache->textures.size(); ++i) {
            CachedTexture& t = cache->textures[i];
            if (!t.stale && cache->stale.try_emplace(t.hash, static_cast<uint32_t>(i)).value) {
                (void)cache->index.erase(t.hash);
                t.stale = true;
            }
        }
    }
    cache->packs = packs;
    cache->names = names;
    size_t kept = 0;
    for (size_t i = 0; i < cache->textures.size(); ++i) {
        const CachedTexture t = cache->textures[i];
        sonar::HashMap<uint64_t, uint32_t>& map = t.stale ? cache->stale : cache->index;
        if (t.holds == 0 && cache->frame - t.used > frames_kept) {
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
