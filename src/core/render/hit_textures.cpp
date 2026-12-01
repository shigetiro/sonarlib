// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/hit_textures.hpp"

#include <algorithm>

namespace sonar::render {

bool hit_copied(const Texture& texture) { return !(texture.flags & SL_TEXTURE_COPY_TARGET); }

uint32_t hit_copy_level(uint32_t width, uint32_t height, uint32_t mip_count) {
    uint32_t side = std::max(width, height), level = 0;
    while (level + 1 < mip_count && side / 2 >= hit_copy_size) {
        side /= 2;
        ++level;
    }
    return level;
}

uint32_t HitLayers::take() {
    if (!free_.empty()) {
        const uint32_t layer = free_[free_.size() - 1];
        free_.pop_back();
        return layer;
    }
    if (next_ >= layers_) {
        if (layers_ >= most_) {
            ++missed_;
            return hit_none;
        }
        layers_ = std::min(layers_ * 2u, most_);
    }
    return next_++;
}

void HitLayers::free(uint32_t layer) {
    if (layer == hit_none || layer >= next_)
        return;
    if (!free_.push_back(layer))
        return; // out of memory: the layer is lost to later takes, not to correctness
}

} // namespace sonar::render
