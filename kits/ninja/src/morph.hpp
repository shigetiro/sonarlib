// SPDX-License-Identifier: GPL-3.0-or-later
// A morph (morph.cpp): a chunk model's keys' moves of its writes, kept for its CPU sections, and the core meshes and
// model of its sections with a morph target per key, which the chunk draw (draw.cpp) draws in place of the model's.
#pragma once

#include "compile.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/kit/ninja/ninja.h>

#include <cstdint>

struct sl_ninja_morph {
    const sl_ninja_model* base = nullptr;
    uint32_t key_count = 0;
    uint32_t flags = 0; // SL_NINJA_MORPH_*
    sl_ninja_morph_counts counts{};
    // With CPU sections only: key by key, each of the base's writes' move, its position's then its normal's, and per
    // write 1 where a key moves it (sonar::ninja::TermMoves).
    sonar::Vector<float> term_deltas;
    sonar::Vector<uint8_t> moved;
    sl_mesh meshes[2] = {}; // as the base's: the rigid sections', then the terms', or either alone
    uint32_t mesh_count = 0;
    sl_model model{};

    sl_ninja_morph() = default;
    sl_ninja_morph(const sl_ninja_morph&) = delete;
    sl_ninja_morph& operator=(const sl_ninja_morph&) = delete;
    ~sl_ninja_morph();
};
