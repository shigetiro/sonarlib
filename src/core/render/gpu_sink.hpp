// The GPU sink (rendering.md, GPU sink): checks and hashes frames as the null sink does, mirrors meshes into device
// buffers, and draws each presented frame into the main target, a texture of a fixed size. Windows show that
// texture: the sink hands it to the window system, whose swapchains letterbox it.
//
// Drawing. Each present clears the main target to black and its depth to far, then takes the views in their
// order: a view sets its viewport and scissor, clears what its flags ask inside them, and draws its draws in
// recording order. A draw uses its first transform, blended, or none, or for a mesh with joints each vertex's
// joint's, and its material's blend, cull and depth state. Pipelines are made on first use and kept, keyed by the
// state they bake; the keys go to the pipeline list at shutdown, and the next init makes the pipelines it names on
// worker threads before the first frame.
//
// Threads. Resource calls and submitted() run on the game thread, present() and read_pixels() on the main thread.
// The mesh and material tables are written on the game thread and read by present(): a mesh is written before the
// submit of any frame that draws it, which hands the frame over through the renderer's lock, and destroyed only
// after no frame the presenter holds refers to it. The game thread inserts into the pipeline table, which present()
// reads; the slot's comment says how.
#pragma once

#include "render/sink.hpp"

#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// Creates the GPU sink for sl_render_init, with every capacity allocated now. SL_ERROR_UNSUPPORTED when the build
// has no GPU sink or the backend finds no GPU; SL_ERROR_OUT_OF_MEMORY. Main thread.
sl_result create_gpu_sink(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials,
                          uint32_t max_textures, bool hash, RenderSink** out);

} // namespace sonar::render
