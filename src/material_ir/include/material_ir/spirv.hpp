// SPDX-License-Identifier: GPL-3.0-or-later
// The SPIR-V writer: a validated Program as SPIR-V 1.0 for Vulkan 1.0, its resources where SDL_GPU binds them
// (textures, then storage buffers, in set 0 or 2; uniform buffers in set 1 or 3). The same program always gives the
// same words. The writer adds no float arithmetic of its own.
//
// Threads. write_spirv is a pure function, safe on any thread for its own objects.
#pragma once

#include <material_ir/ir.hpp>

#include <sonar/result.h>
#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::material_ir {

// The device layer's ShaderDesc counts for the module. storage_textures is always 0.
struct Bindings {
    uint32_t samplers, storage_textures, storage_buffers, uniform_buffers;
    uint32_t acceleration_structures; // the ray scenes, bound after the storage buffers
};

struct Spirv {
    Vector<uint32_t> words;
    Bindings bindings;
};

// SL_OK: *out holds the module. SL_ERROR_OUT_OF_MEMORY: an allocation failed. SL_ERROR_INVALID_ARGUMENT: a null out,
// or a Program that Builder::finish did not make. *out is unchanged unless SL_OK.
[[nodiscard]] sl_result write_spirv(const Program& program, Spirv* out);

} // namespace sonar::material_ir
