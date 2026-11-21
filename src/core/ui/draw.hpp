// The overlay's output (include/sonar/ui.h): what a GPU renderer draws, independent of RmlUi's headers and of the
// render module's sink. A renderer implements ui::Renderer and is attached with ui_set_renderer (ui/ui.hpp).
//
// Geometry. Each frame the overlay hands over one vertex array, one 16-bit index array and a stream of commands, in
// RmlUi's order (docs/steps/ui-4.md). A draw command draws index_count indices from first_index, each added to
// vertex_offset, as triangles with the texture `texture`, or the gradient `gradient`, scissored to `clip` (x0, y0, x1,
// y1 in viewport units, relative to display_pos; multiply by framebuffer_scale for pixels). Vertex positions are
// viewport units, y down, with display_pos at the top left corner; uv is normalized, or a gradient's position in
// RmlUi's pixels; color is RGBA8 (red in the low byte) premultiplied by alpha, as the textures are: blend with one
// and one minus source alpha.
//
// Effects (ui-4). A command may also write the clip mask, push, composite or pop a layer, or save the top layer as
// the mask image; a draw may be moved by a transform and tested against the clip mask. Layers are numbered by the
// stack's depth, 0 the base: what the overlay is drawn over. A stream with draws alone, as the overlay's with its
// effects off, is drawn straight over the base, as before ui-4. A box's shadow is a span of its own, baked once into
// a texture (UiBake) and then drawn as any texture is.
//
// Textures. The overlay owns its textures' pixels; the renderer keeps GPU copies, by id. texture_update creates a
// texture the first time it sees an id and otherwise rewrites the rectangle given; texture_destroy forgets one.
// RmlUi's glyphs are such textures, rasterized from the faces built into the library as new glyphs are needed, so
// one changes (a texture_update with a higher generation) or a new one is made, and RmlUi's releases destroy them.
// A baked texture has no pixels here: the renderer draws them from its bake. Nothing is read from files. These calls
// may come while the GPU still reads the texture for a submitted frame: a GPU renderer defers the release, and
// orders the upload after those reads.
#pragma once

#include <cstddef>
#include <cstdint>

namespace sonar::ui {

struct UiVertex {
    float x, y;
    float u, v;
    uint32_t color;
};

enum class UiOp : uint8_t {
    draw,       // the geometry into the top layer
    clip_mask,  // the geometry into the clip mask, by mask_op; nothing into the layer
    push_layer, // a new top layer, cleared to transparent
    composite,  // layer source into layer destination through the filters, by blend, within clip
    pop_layer,  // the top layer is done
    save_mask,  // the top layer becomes the mask image a mask filter multiplies by
};

enum class UiMaskOp : uint8_t {
    set,         // the mask is the geometry alone
    set_inverse, // the mask is all but the geometry
    intersect,   // the mask is what it was and the geometry
};

enum class UiBlend : uint8_t {
    blend,   // premultiplied over
    replace, // the destination takes the source's pixels
};

struct UiCommand {
    float clip[4];
    uint64_t texture; // draw: a UiTexture id; 0 with a gradient
    uint32_t first_index;
    uint32_t index_count;
    uint32_t vertex_offset;
    uint32_t vertex_count; // the vertices the command's indices reach, from vertex_offset
    UiOp op = UiOp::draw;
    UiMaskOp mask_op = UiMaskOp::set;            // clip_mask
    UiBlend blend = UiBlend::blend;              // composite
    bool masked = false;                         // draw, composite: drawn only where the clip mask is
    uint32_t transform = 0;                      // draw, clip_mask: 1 + its index in the transforms; 0 none
    uint32_t gradient = 0;                       // draw: 1 + its index in the gradients; 0 the texture
    uint32_t source = 0, destination = 0;        // composite: layers, 0 the base
    uint32_t first_filter = 0, filter_count = 0; // composite: in the filters, in order
};

// A 4x4 matrix, column-major, of viewport units to viewport units.
struct UiTransform {
    float m[16];
};

enum class UiFilterKind : uint8_t {
    opacity,      // value
    blur,         // sigma, in viewport units
    drop_shadow,  // sigma and offset in viewport units, color
    color_matrix, // matrix, row-major, of premultiplied colors
    mask,         // multiplies by the mask image's alpha
};

struct UiFilter {
    UiFilterKind kind = UiFilterKind::opacity;
    float value = 1;
    float sigma = 0;
    float offset[2] = {};
    float color[4] = {}; // premultiplied
    float matrix[16] = {};
};

constexpr uint32_t max_gradient_stops = 16;
// The largest baked span drawn, a side in pixels.
constexpr uint32_t max_bake_side = 4096;

enum class UiGradientKind : uint8_t {
    linear,
    radial,
    conic,
    repeating_linear,
    repeating_radial,
    repeating_conic,
};

// As RmlUi's GL3 renderer has them: p and v in the geometry's uv, which a gradient's mesh has in RmlUi's pixels.
struct UiGradient {
    UiGradientKind kind = UiGradientKind::linear;
    uint32_t stop_count = 0;
    float p[2] = {}, v[2] = {};
    float positions[max_gradient_stops] = {};
    float colors[max_gradient_stops][4] = {}; // premultiplied
};

// Operations with their geometry and tables.
struct UiStream {
    const UiVertex* vertices = nullptr;
    uint32_t vertex_count = 0;
    const uint16_t* indices = nullptr;
    uint32_t index_count = 0;
    const UiCommand* commands = nullptr;
    uint32_t command_count = 0;
    const UiTransform* transforms = nullptr;
    uint32_t transform_count = 0;
    const UiFilter* filters = nullptr;
    uint32_t filter_count = 0;
    const UiGradient* gradients = nullptr;
    uint32_t gradient_count = 0;
};

// A texture drawn once from a span of its own: width x height pixels, at scale pixels a viewport unit, its top left
// corner at origin in viewport units. Its span pushes its first layer and composites into none below it.
struct UiBake {
    uint64_t texture; // a texture id, then drawn as any texture is
    uint32_t width, height;
    float origin[2];
    float scale;
    UiStream stream;
};

struct UiDrawData : UiStream {
    const UiBake* bakes = nullptr; // drawn before the stream, which may draw their textures
    uint32_t bake_count = 0;
    bool reads_base = false; // a composite's source is the base layer
    bool same = false;       // the last draw's data again, unchanged, with no bakes: its geometry need not be sent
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
