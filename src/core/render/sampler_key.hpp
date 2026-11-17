// The sampler key the GPU sink makes samplers from, and the texture detail's rules for it (rendering.md,
// Samplers; Texture detail). Any thread.
#pragma once

#include <sonar/render.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace sonar::render {

// What a sampler is made from: an sl_sampler_desc without the level bias, which the shader applies, with its levels
// made canonical and the floats kept as their bits.
struct SamplerKey {
    uint8_t wrap_u = 0, wrap_v = 0;                         // sl_wrap
    uint8_t min_filter = 0, mag_filter = 0, mip_filter = 0; // sl_filter
    uint8_t anisotropy = 0;                                 // detail_key's count, 2 to 16; 0: none
    uint8_t unused[2] = {};
    uint32_t min_lod = 0, max_lod = 0; // float bits; both 0: every level

    bool operator==(const SamplerKey&) const = default;
};
static_assert(sizeof(SamplerKey) == 16 && std::has_unique_object_representations_v<SamplerKey>);

inline uint32_t float_bits(float f) {
    uint32_t bits;
    std::memcpy(&bits, &f, sizeof bits);
    return bits;
}

inline float bits_float(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

// The sampler of a binding, which passed the checks at submit: known enums and finite values.
inline SamplerKey sampler_key(const sl_sampler_desc& desc) {
    SamplerKey key;
    key.wrap_u = static_cast<uint8_t>(desc.wrap_u);
    key.wrap_v = static_cast<uint8_t>(desc.wrap_v);
    key.min_filter = static_cast<uint8_t>(desc.min_filter);
    key.mag_filter = static_cast<uint8_t>(desc.mag_filter);
    key.mip_filter = static_cast<uint8_t>(desc.mip_filter);
    // Adding 0 turns -0 into 0, so equal ranges have equal bits.
    const float min_lod = std::max(desc.min_lod, 0.0f) + 0.0f;
    const float max_lod = std::max(desc.max_lod, 0.0f) + 0.0f;
    if (min_lod != 0.0f || max_lod != 0.0f) {
        key.min_lod = float_bits(min_lod);
        key.max_lod = float_bits(std::max(max_lod, min_lod));
    }
    return key;
}

// What stands in for a texture in a draw prepared now (GpuSink::stand_ins_): nothing, a texture pack's replacement,
// one whose levels its loader made, or the texture's own made levels.
enum StandIn : uint32_t { stand_in_none, stand_in_pack, stand_in_pack_levels, stand_in_levels };

// The sampler a draw takes for a texture, from the game's (sampler_key), what stands in for it, and the anisotropy
// asked, 0 or 1 for off (rendering.md, Samplers). Made levels are sampled by a linear level filter over every level
// where the game minifies by a linear filter; by nearest, a game's own texture's first level alone (the draw binds
// the texture) and a pack's by its level filter nearest and its LOD 0 to 0.25. Anisotropy makes both filters linear
// unless both are nearest, and the level filter linear unless a first level is sampled alone, as Dolphin does.
inline SamplerKey detail_key(SamplerKey key, uint32_t stand_in, uint32_t anisotropy) {
    if (stand_in == stand_in_levels || stand_in == stand_in_pack_levels) {
        if (key.min_filter == SL_FILTER_LINEAR) {
            key.mip_filter = SL_FILTER_LINEAR;
            key.min_lod = key.max_lod = 0; // every level
        } else if (stand_in == stand_in_pack_levels) {
            key.mip_filter = SL_FILTER_NEAREST;
            key.min_lod = float_bits(0.0f);
            key.max_lod = float_bits(0.25f);
        }
    }
    if (anisotropy >= 2 && (key.min_filter != SL_FILTER_NEAREST || key.mag_filter != SL_FILTER_NEAREST)) {
        const bool first_alone = key.max_lod != 0 && bits_float(key.max_lod) <= 0.5f;
        key.min_filter = key.mag_filter = SL_FILTER_LINEAR;
        if (!first_alone)
            key.mip_filter = SL_FILTER_LINEAR;
        key.anisotropy = static_cast<uint8_t>(anisotropy);
    }
    return key;
}

// A texture's bias as its draws apply it: the game's, with the texture detail's, in hundredths of a level, added.
inline float detail_bias(float game, int16_t hundredths) {
    return hundredths ? game + static_cast<float>(hundredths) / 100.0f : game;
}

} // namespace sonar::render
