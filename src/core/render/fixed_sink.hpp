// SPDX-License-Identifier: GPL-3.0-or-later
// Shared fixed-function RenderSink for legacy console targets (Dreamcast KOS PowerVR2 PvrDriver, GameCube/Wii opengx,
// PSP pspgl, 3DS picaGL, PS2 ps2gl, PS Vita vitaGL, and desktop OpenGL 1.2 compatibility contexts).
//
// Zero FBOs, zero shaders, zero UBO/SSBOs: renders straight to the hardware backbuffer through sonar::gpu::FixedDriver,
// preserves native triangle strips (SL_PRIMITIVE_TRIANGLE_STRIP), sorts per-view draws into Opaque -> Punch-Through ->
// Translucent hardware lists, packs textures into 16-bit console formats on low-VRAM targets, performs CPU skinning
// and morphing when required, supports hardware antialiasing (MSAA/FSAA), and renders the full RmlUi overlay directly
// over the backbuffer via FixedUiRenderer.
#pragma once

#include "render/sink.hpp"

#include <gpu/fixed_driver.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// Creates a FixedSink backed by the platform's fixed-function driver (KOS PvrDriver on Dreamcast; GL 1.2 Gl1Driver on
// opengx / pspgl / picaGL / ps2gl / vitaGL / desktop SDL3 GL compatibility). Main thread.
sl_result create_fixed_sink(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials,
                            uint32_t max_textures, bool hash, RenderSink** out);

// Creates a FixedSink taking ownership of an already-constructed FixedDriver (primarily for unit tests and custom
// console drivers). On failure the caller retains ownership of `driver`. Main thread.
sl_result create_fixed_sink_with_driver(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials,
                                        uint32_t max_textures, bool hash, gpu::FixedDriver* driver, RenderSink** out);

// Smart 16-bit texture packing helper exposed for unit tests: inspects RGBA8 pixels and packs into RGB565 (opaque),
// RGB5A1 (1-bit punch-through alpha), or RGBA4444 (smooth alpha). Returns the chosen FixedTexFormat.
gpu::FixedTexFormat pack_rgba8_smart_16bit(const uint8_t* rgba, uint32_t width, uint32_t height,
                                           Vector<uint16_t>& out_pixels);

} // namespace sonar::render
