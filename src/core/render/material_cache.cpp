// SPDX-License-Identifier: GPL-3.0-or-later
// Materials made at runtime (render.h, sl_material_cache): one material per description, found again by its bytes
// with what it ignores zeroed, and released once unfound for 30 frames, as formats/gx's texture cache keeps textures.
#include <sonar/render.h>

#include <sonar/hash.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

constexpr uint64_t material_seed = 0x736c6d6174637831; // "slmatcx1"
constexpr uint64_t frames_kept = 30;                   // frames a material nothing finds stays cached for

// A description as bytes: the blend, cull, flags, alpha cutoff, depth compare and depth offset as 32-bit values, the
// equation, whether there is a combiner, then the combiner. Every byte is written, so equal keys are equal
// descriptions.
struct Key {
    static constexpr size_t header = 6 * sizeof(uint32_t) + sizeof(sl_blend_equation) + 1;
    uint8_t bytes[header + sizeof(sl_combiner_desc)];
};

// The combiner as it draws: the stages, indirect lookups and generators past their counts, the lighting channels
// past the channel count, the alpha test's compares, references and op with the test off, the depth format without a
// depth texture and the constant alpha's value without a constant alpha, zeroed, as sl_material_create drops them.
void canonical(sl_combiner_desc& c) {
    for (size_t i = c.stage_count; i < SL_COMBINER_MAX_STAGES; ++i)
        c.stages[i] = sl_combiner_stage{};
    for (size_t i = c.indirect_count; i < SL_COMBINER_MAX_INDIRECTS; ++i)
        c.indirects[i] = sl_combiner_indirect{};
    for (size_t i = c.texgen_count; i < SL_COMBINER_MAX_TEXGENS; ++i)
        c.texgens[i] = sl_combiner_texgen{};
    // COLOR0, COLOR1, ALPHA0 and ALPHA1: channel 0 is the first and third, channel 1 the second and fourth.
    for (size_t i = 0; i < SL_COMBINER_LIGHTING_CHANNELS; ++i)
        if (i % 2 >= c.channel_count)
            c.lighting[i] = sl_combiner_lighting{};
    if (!c.alpha_test) {
        std::memset(c.alpha_comp, 0, sizeof c.alpha_comp);
        std::memset(c.alpha_ref, 0, sizeof c.alpha_ref);
        c.alpha_op = 0;
    }
    if (c.depth_texture == SL_COMBINER_DEPTH_TEXTURE_OFF)
        c.depth_format = 0;
    if (!c.constant_alpha)
        c.constant_alpha_value = 0;
}

void make_key(const sl_material_desc& d, Key& key) {
    std::memset(&key, 0, sizeof key);
    float cutoff = d.alpha_cutoff, offset = d.depth_offset;
    uint32_t cutoff_bits, offset_bits;
    std::memcpy(&cutoff_bits, &cutoff, sizeof cutoff_bits);
    std::memcpy(&offset_bits, &offset, sizeof offset_bits);
    const bool custom = d.blend == SL_BLEND_CUSTOM;
    // The flags a sink reads, the draw classes' among them: not SL_MATERIAL_UNLIT, nor bits that name no flag.
    const uint32_t flags =
        d.flags & (SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE | SL_MATERIAL_NO_COLOR_WRITE |
                   SL_MATERIAL_NO_ALPHA_WRITE | SL_MATERIAL_INDIRECT_STATED);
    // The offset counts without a depth test too: the depth written moves.
    const uint32_t words[6] = {static_cast<uint32_t>(d.blend),
                               static_cast<uint32_t>(d.cull),
                               flags,
                               cutoff_bits,
                               d.flags & SL_MATERIAL_NO_DEPTH_TEST ? 0u : static_cast<uint32_t>(d.depth_compare),
                               offset_bits};
    std::memcpy(key.bytes, words, sizeof words);
    const sl_blend_equation equation = custom ? d.blend_equation : sl_blend_equation{};
    std::memcpy(key.bytes + sizeof words, &equation, sizeof equation);
    if (d.combiner) {
        key.bytes[Key::header - 1] = 1;
        sl_combiner_desc c = *d.combiner;
        canonical(c);
        std::memcpy(key.bytes + Key::header, &c, sizeof c);
    }
}

struct CachedMaterial {
    uint64_t hash;
    sl_material handle;
    uint64_t used; // the frame that last found it
    Key key;
};

} // namespace

struct sl_material_cache {
    sonar::Vector<CachedMaterial> materials;
    uint64_t frame = 0;
};

sl_material_cache* sl_material_cache_create(void) { return sonar::mem_new<sl_material_cache>(); }

void sl_material_cache_destroy(sl_material_cache* cache) {
    if (!cache)
        return;
    for (const CachedMaterial& m : cache->materials)
        sl_material_release(m.handle);
    sonar::mem_delete(cache);
}

sl_material sl_material_cache_get(sl_material_cache* cache, const sl_material_desc* desc) {
    sl_material_desc scratch;
    if (!cache || !desc || !(desc = SL_SIZED_READ(sl_material_desc, desc, &scratch)))
        return {};
    CachedMaterial entry;
    make_key(*desc, entry.key);
    entry.hash = sl_hash_xxh3(entry.key.bytes, sizeof entry.key.bytes, material_seed);
    for (CachedMaterial& m : cache->materials)
        if (m.hash == entry.hash && std::memcmp(m.key.bytes, entry.key.bytes, sizeof entry.key.bytes) == 0) {
            m.used = cache->frame;
            return m.handle;
        }
    entry.handle = sl_material_create(desc);
    if (!entry.handle.id)
        return {};
    entry.used = cache->frame;
    if (!cache->materials.push_back(entry)) {
        sl_material_release(entry.handle);
        return {};
    }
    return entry.handle;
}

// The render module keeps a released material until the frames that drew it are done with it.
void sl_material_cache_advance(sl_material_cache* cache) {
    if (!cache)
        return;
    ++cache->frame;
    size_t kept = 0;
    for (size_t i = 0; i < cache->materials.size(); ++i) {
        if (cache->frame - cache->materials[i].used > frames_kept)
            sl_material_release(cache->materials[i].handle);
        else
            cache->materials[kept++] = cache->materials[i];
    }
    (void)cache->materials.resize(kept); // shrinking cannot fail
}
