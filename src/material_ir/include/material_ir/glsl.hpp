// SPDX-License-Identifier: GPL-3.0-or-later
// The GLSL 430 / ESSL 310 writer: a validated Program as GLSL for the OpenGL backup backend, matching the fixed
// binding names of gl_device.cpp and sl-shader-cross (sl_vs_uboN / sl_fs_uboN, sl_vs_texN / sl_fs_texN,
// sl_vs_ssboN at bindings 0..7, sl_fs_ssboN at bindings 8..15, sl_varyingN). Ray query programs are unsupported
// (Vulkan SPIR-V only). Vertex programs remap clip Z from [0, w] to GL's [-w, w].
// The same program always gives the same source text.
//
// Threads. write_glsl is a pure function, safe on any thread for its own objects.
#pragma once

#include <material_ir/ir.hpp>
#include <material_ir/spirv.hpp>

#include <sonar/result.h>
#include <sonar/base/vector.hpp>

namespace sonar::material_ir {

struct Glsl {
    Vector<char> source; // UTF-8 GLSL 430 or ESSL 310 source text (no trailing NUL)
    Bindings bindings;
};

// SL_OK: *out holds the GLSL/ESSL source and bindings. SL_ERROR_UNSUPPORTED: the program declares ray scenes
// (SPIR-V only). SL_ERROR_OUT_OF_MEMORY: an allocation failed. SL_ERROR_INVALID_ARGUMENT: a null out, or a Program
// that Builder::finish did not make. *out is unchanged unless SL_OK.
[[nodiscard]] sl_result write_glsl(const Program& program, Glsl* out, bool es = false);

} // namespace sonar::material_ir
