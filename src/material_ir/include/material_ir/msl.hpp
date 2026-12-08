// SPDX-License-Identifier: GPL-3.0-or-later
// The Metal Shading Language writer: a validated Program as MSL 2.1 for macOS / Metal, its resources where SDL_GPU
// binds them ([[texture(n)]] and [[sampler(n)]] for sampled textures, [[buffer(n)]] for uniform buffers and
// [[buffer(uniforms + n)]] for read-only storage buffers). Ray query programs are unsupported (Vulkan SPIR-V only).
// The same program always gives the same source text.
//
// Threads. write_msl is a pure function, safe on any thread for its own objects.
#pragma once

#include <material_ir/ir.hpp>
#include <material_ir/spirv.hpp>

#include <sonar/result.h>
#include <sonar/base/vector.hpp>

namespace sonar::material_ir {

// The entry point name written by write_msl (Metal reserves "main").
inline constexpr const char* msl_entry_point = "main0";

struct Msl {
    Vector<char> source; // UTF-8 MSL 2.1 source text (no trailing NUL)
    Bindings bindings;
};

// SL_OK: *out holds the MSL source and bindings. SL_ERROR_UNSUPPORTED: the program declares ray scenes (SPIR-V only).
// SL_ERROR_OUT_OF_MEMORY: an allocation failed. SL_ERROR_INVALID_ARGUMENT: a null out, or a Program that
// Builder::finish did not make. *out is unchanged unless SL_OK.
[[nodiscard]] sl_result write_msl(const Program& program, Msl* out);

} // namespace sonar::material_ir
