// SPDX-License-Identifier: GPL-3.0-or-later
// Frame captures (include/sonar/dev/render_capture.h): a submitted frame's draws flattened into triangles, evaluated
// per vertex as the GPU sink's vertex shader evaluates them (shaders/mesh.hlsli), and compared.
#pragma once

#include "render/frame.hpp"
#include "render/sink.hpp"

#include <sonar/dev/render_capture.h>

#include <cstdint>

namespace sonar::render {

// A texture's content hash: sl_hash from seed 0 over its width, height and level count as three little-endian 32-bit
// values, then every level as RGBA8, as the GPU sink samples it, or as its blocks for BC2, BC3 and BC7. data holds
// every level, as Texture::data_bytes() counts them. 0 for a copy target.
uint64_t texture_hash(const Texture& texture, const void* data);

// The capture of a frame the sink has checked (draw_ok set), with the resources as they are at its submit: meshes
// with their kept data and textures with their hashes. nullptr when out of memory. Game thread.
sl_capture* build_capture(const Frame& frame, const Resources& resources);

// Frees a capture build_capture made. nullptr is ignored.
void free_capture(sl_capture* capture);

// sl_capture_compare.
int compare_captures(const sl_capture* a, const sl_capture* b, const sl_capture_tolerance* tolerance,
                     sl_capture_difference* difference);

} // namespace sonar::render
