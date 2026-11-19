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

struct Specialization;
struct ShaderVariant;

// The tests' hook into the native shaders (render/material_lowering.hpp; docs/steps/m6-16c.md, Proof), which no
// build of a port sets: told each record and variant a sink lowers, and asked which records draw natively, so a
// picture that differs from the general shader's is bisected to one record. A sink takes the hook set when it is
// made; set it before sl_render_init and clear it after sl_render_shutdown.
struct NativeHook {
    void* user = nullptr;
    // Whether a material of this record draws natively; false keeps it on the general shader. Game thread, as the
    // material is made. Null: every record does.
    bool (*native)(void* user, const Specialization& record) = nullptr;
    // A record and variant lowered, on a pipeline worker before the driver compiles them. Null: not told.
    void (*lowered)(void* user, const Specialization& record, const ShaderVariant& variant) = nullptr;
};
// Null clears it. Main thread.
void set_native_hook(const NativeHook* hook);

// The tests' hook into the blend between ticks (docs/steps/m6-16e.md, Proof), which no build of a port sets: it keeps
// a sink's blend on the CPU, and is told each present's records and transforms as the GPU drew them, so the two
// paths are compared byte for byte. A sink takes the hook set when it is made, as set_native_hook's.
struct BlendHook {
    bool cpu = false; // blend on the CPU though the device could on the GPU
    void* user = nullptr;
    // A present's records (its rows, table and commands), its transforms (96 bytes each: world then normal rows) and
    // with motion vectors its previous transforms (48 bytes each), read back after it was drawn, each null with size
    // 0 when it has none; for a window's 2D layer (layer true) the records alone, told at the next present. gpu: the
    // GPU blended them. Main thread. Null: not told, and nothing is read back.
    void (*presented)(void* user, bool layer, bool gpu, const void* records, size_t records_size,
                      const void* transforms, size_t transforms_size, const void* previous,
                      size_t previous_size) = nullptr;
};
// Null clears it. Main thread.
void set_blend_hook(const BlendHook* hook);

// The tests' switches for a present's passes (docs/steps/m6-16f.md, Proof), which no build of a port turns off: off,
// a present's main pass draws into the main target rather than straight into the bound window's image, and its first
// view's clear is drawn rather than done as the pass's load op, so the pictures are compared byte for byte. Both on
// by default. Read by each present. Main thread.
void set_pass_switches(bool straight, bool first_clear);
// The tests' switch for the added lights (docs/steps/m6-17i.md, Proof), which no build of a port turns on: on, each
// view's grid is one cell, so a light reaches every receiver within its reach wherever the bins would put it. Off by
// default. Read by each present. Main thread.
void set_light_grid_one_cell(bool on);
// What the presents' passes did since the library started, for the tests to see that a case ran the way it means
// to: the main passes drawn straight into a window's image, the first views' clears done as a pass's load op, and
// whether the main target is in B8G8R8A8, as the last present fitted it. Main thread.
struct PassCounts {
    uint64_t straight = 0;
    uint64_t load_clears = 0;
    bool bgra = false;
};
PassCounts pass_counts();

} // namespace sonar::render
