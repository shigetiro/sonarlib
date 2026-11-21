// The overlay's output (include/sonar/ui.h): what a GPU renderer draws, independent of RmlUi's headers and of the
// render module's sink. A renderer implements ui::Renderer and is attached with ui_set_renderer (ui/ui.hpp).
//
// Geometry. Each frame the overlay hands over one vertex array, one 16-bit index array and a list of commands.
// A command draws index_count indices from first_index, each added to vertex_offset, as triangles with the
// texture `texture`, scissored to `clip` (x0, y0, x1, y1 in viewport units, relative to display_pos; multiply by
// framebuffer_scale for pixels). Vertex positions are viewport units, y down, with display_pos at the top left
// corner; uv is normalized; color is RGBA8 (red in the low byte) premultiplied by alpha, as the textures are: blend
// with one and one minus source alpha.
//
// Textures. The overlay owns its textures' pixels; the renderer keeps GPU copies, by id. texture_update creates a
// texture the first time it sees an id and otherwise rewrites the rectangle given; texture_destroy forgets one.
// RmlUi's glyphs are such textures, rasterized from the faces built into the library as new glyphs are needed, so
// one changes (a texture_update with a higher generation) or a new one is made, and RmlUi's releases destroy them.
// Nothing is read from files. Both calls may come while the GPU still reads the texture for a submitted frame: a GPU
// renderer defers the release, and orders the upload after those reads.
#pragma once

#include <cstddef>
#include <cstdint>

namespace sonar::ui {

struct UiVertex {
    float x, y;
    float u, v;
    uint32_t color;
};

struct UiCommand {
    float clip[4];
    uint64_t texture; // a UiTexture id
    uint32_t first_index;
    uint32_t index_count;
    uint32_t vertex_offset;
};

struct UiDrawData {
    const UiVertex* vertices = nullptr;
    uint32_t vertex_count = 0;
    const uint16_t* indices = nullptr;
    uint32_t index_count = 0;
    const UiCommand* commands = nullptr;
    uint32_t command_count = 0;
    float display_pos[2] = {0, 0};
    float display_size[2] = {0, 0};
    float framebuffer_scale[2] = {1, 1};
};

struct UiTexture {
    uint64_t id;                       // never 0
    uint32_t generation;               // 1 when created, one more for each later update
    uint32_t width, height;            // the whole texture
    const uint8_t* rgba8;              // the whole texture, rows top first, width * 4 bytes each
    uint32_t x, y, update_w, update_h; // the rectangle that changed; the whole texture when created
};

// Called on the main thread from sl_ui_frame, and from sl_ui_shutdown or ui_set_renderer for texture_destroy.
// Pointers are valid during the call only.
class Renderer {
  public:
    virtual void texture_update(const UiTexture& texture) = 0;
    virtual void texture_destroy(uint64_t id) = 0;
    // Once per sl_ui_frame; empty while the overlay is hidden.
    virtual void draw(const UiDrawData& data) = 0;

  protected:
    ~Renderer() = default;
};

} // namespace sonar::ui
