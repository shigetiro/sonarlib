// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The textures' small copies a reflected ray's hit samples (M6 step 17m.1): one 2D texture array, RGBA8, hit_copy_size
// texels a side with all its levels, a layer for each texture made while hits are wanted. Its layers are found on the
// CPU apart from the GPU's objects, for unit tests.

#include "render/hit_records.hpp"
#include "render/sink.hpp"

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::render {

// A copy's side in texels, and its levels down to 1 x 1.
inline constexpr uint32_t hit_copy_size = 64;
inline constexpr uint32_t hit_copy_levels = 7;
// The array's layers at its first make, and at most: it doubles from the first to the most.
inline constexpr uint32_t hit_first_layers = 64;
inline constexpr uint32_t hit_most_layers = 1024;

// Whether a texture gets a copy: not a copy target (SL_TEXTURE_COPY_TARGET), whose texels copies write later.
bool hit_copied(const Texture& texture);

// The level of a texture of width x height and mip_count levels a copy is drawn from: the smallest whose larger side
// is at least hit_copy_size, or level 0 where none is.
uint32_t hit_copy_level(uint32_t width, uint32_t height, uint32_t mip_count);

// The array's layers: a freed layer taken first, else the next unused one, the array doubled when every layer is
// used, up to most; past it none, counted.
class HitLayers {
  public:
    explicit HitLayers(uint32_t first = hit_first_layers, uint32_t most = hit_most_layers)
        : layers_(first), most_(most) {}
    // A layer, or hit_none; layers() may have doubled, by which the array is made again with its layers kept.
    uint32_t take();
    // A layer take gave freed.
    void free(uint32_t layer);
    uint32_t layers() const { return layers_; }
    uint32_t used() const { return next_ - static_cast<uint32_t>(free_.size()); }
    uint32_t missed() const { return missed_; }

  private:
    Vector<uint32_t> free_;
    uint32_t next_ = 0;
    uint32_t layers_;
    uint32_t most_;
    uint32_t missed_ = 0;
};

} // namespace sonar::render
