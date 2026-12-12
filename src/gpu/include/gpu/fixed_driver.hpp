// SPDX-License-Identifier: GPL-3.0-or-later
// Thin fixed-function hardware driver interface for legacy console targets (Dreamcast native KOS PowerVR2 PvrDriver,
// GameCube/Wii opengx, PSP pspgl, 3DS picaGL, PS2 ps2gl, PS Vita vitaGL, and desktop OpenGL 1.2 compatibility
// contexts).
//
// Lives in sonar::gpu so sonar_core never includes SDL3, GL, or console SDK headers directly. Zero FBOs, zero
// shaders, zero UBO/SSBOs: draws directly to the hardware backbuffer using 32-byte aligned Store-Queue-friendly
// vertex arrays, native triangle strips, hardware alpha-test/blend/fog/lighting/AA, and 16-bit/VQ textures.
#pragma once

#include <gpu/types.hpp>

#include <sonar/base/config.h>
#include <sonar/result.h>

#include <cstddef>
#include <cstdint>

namespace sonar::gpu {

#if defined(SL_PLATFORM_DREAMCAST)
// Compact 24-byte vertex layout on Dreamcast (single-unit PowerVR2 never uses a second UV pair), saving 25% of vertex
// RAM across all loaded stage/character meshes and scratch buffers.
struct FixedVertex {
    float x, y, z;
    float u, v;
    uint32_t color; // RGBA8, red in the low byte
};
static_assert(sizeof(FixedVertex) == 24);
#else
// 32-byte aligned vertex layout matching fixed-function hardware bursts and cache lines.
struct alignas(32) FixedVertex {
    float x, y, z;
    float u, v;
    uint32_t color; // RGBA8, red in the low byte
    float u1, v1;
};
static_assert(sizeof(FixedVertex) == 32);
#endif

enum class FixedTexFormat : uint8_t {
    rgba8 = 0,
    rgb565 = 1,
    rgba4444 = 2,
    rgb5a1 = 3,
    r8 = 4,
    rg8 = 5,
    pvr_rgb565_vq = 6,
    pvr_argb4444_vq = 7,
    pvr_argb1555_vq = 8,
};

enum class FixedTexEnv : uint8_t {
    replace = 0,
    modulate = 1,
    decal = 2,
    add = 3,
};

struct FixedRasterState {
    CullMode cull = CullMode::back;
    FrontFace front_face = FrontFace::counter_clockwise;
    bool depth_test = true;
    bool depth_write = true;
    CompareOp depth_compare = CompareOp::less_equal;
    bool blend = false;
    BlendFactor src_color = BlendFactor::src_alpha;
    BlendFactor dst_color = BlendFactor::one_minus_src_alpha;
    BlendFactor src_alpha = BlendFactor::one;
    BlendFactor dst_alpha = BlendFactor::one_minus_src_alpha;
    BlendOp color_op = BlendOp::add;
    BlendOp alpha_op = BlendOp::add;
    bool alpha_test = false;
    CompareOp alpha_compare = CompareOp::greater_equal;
    float alpha_ref = 0.0f;
    uint8_t color_mask = 0x0Fu; // bits: 0=R, 1=G, 2=B, 3=A
    bool multisample = false;
    float depth_offset = 0.0f;
};

struct FixedFogState {
    bool enabled = false;
    bool exp2 = false;
    bool exp = false;
    float start = 0.0f;
    float end = 1.0f;
    float density = 0.0f;
    float color[4] = {};
};

struct FixedLight {
    bool enabled = false;
    bool positional = false;
    float position[4] = {0.0f, 0.0f, 1.0f, 0.0f};
    float diffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float ambient[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float constant_att = 1.0f;
    float linear_att = 0.0f;
    float quad_att = 0.0f;
};

enum class FixedColorMaterial : uint8_t {
    ambient_and_diffuse = 0, // vertex color drives GL_AMBIENT_AND_DIFFUSE
    emission = 1,            // vertex color drives GL_EMISSION; material_diffuse sets GL_AMBIENT_AND_DIFFUSE
    none = 2,                // GL_COLOR_MATERIAL off; material_diffuse sets GL_AMBIENT_AND_DIFFUSE
};

struct FixedLightingState {
    bool enabled = false;
    bool normalize = true;
    FixedColorMaterial color_material = FixedColorMaterial::ambient_and_diffuse;
    float ambient[4] = {0.2f, 0.2f, 0.2f, 1.0f};
    float material_diffuse[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    uint32_t light_count = 0;
    FixedLight lights[8] = {};
};

struct FixedSamplerState {
    AddressMode wrap_u = AddressMode::repeat;
    AddressMode wrap_v = AddressMode::repeat;
    Filter min_filter = Filter::linear;
    Filter mag_filter = Filter::linear;
    bool mipmaps = false;
};

struct FixedCaps {
    char driver[16] = {};
    char device_name[96] = {};
    uint32_t width = 640;
    uint32_t height = 480;
    uint32_t max_samples = 1; // > 1 enables SL_RENDER_FEATURE_MSAA (e.g. DC 2x FSAA, GC AA, Vita 4x MSAA)
    uint32_t max_texture_units = 1;
    uint32_t min_texture_size = 1; // hardware minimum texture width/height (e.g. 8 on PowerVR2)
    uint32_t max_texture_size = 1024;
    uint32_t max_texture_texels = 0;    // 0 = unlimited; soft texel cap on low-VRAM targets (e.g. 131072 = 512x256)
    bool prefer_16bit_textures = false; // auto-pack RGBA8 -> RGB565/RGB5A1/RGBA4444 on 8 MB VRAM targets
    bool compact_scratch = false;       // trim transient upload scratch buffers on RAM-constrained consoles
    bool has_scissor = true;
    bool has_fog = true;
    bool has_tex_env_combine = false;
    bool has_texture_matrix = false; // driver applies GL_TEXTURE matrix during draw calls
    bool has_native_strips = true;
    bool has_pvr_vq = false;
    bool has_vsync = true;
    bool has_split_translucent_list = false; // hardware separates OP/PT/TR lists (e.g. PowerVR2 TA)
    bool has_framebuffer_copy = false;       // driver implements read_framebuffer_rect() for sl_frame_copy
    bool software_lighting = false;          // evaluate diffuse lighting in FixedSink instead of GL_LIGHTING
};

struct FixedDriverDesc {
    uint32_t width = 640;
    uint32_t height = 480;
    uint32_t samples = 1;
    void* native_window = nullptr; // desktop SDL_Window* when running GL 1.2 on PC; null on consoles
};

// Abstract fixed-function backend implemented by PvrDriver (Dreamcast KOS PowerVR2), Gl1Driver (opengx, pspgl,
// picaGL, ps2gl, vitaGL, desktop GL1), and test drivers. Main thread only.
class FixedDriver {
  public:
    virtual ~FixedDriver() = default;
    virtual void destroy() = 0;

    virtual const FixedCaps& caps() const = 0;

    // Frame lifecycle. begin_frame binds the backbuffer context; end_frame finishes scene submission before overlay;
    // swap_buffers flips the display (e.g. glKosSwapBuffers / SDL_GL_SwapWindow).
    virtual bool begin_frame() = 0;
    virtual void end_frame() = 0;
    virtual bool swap_buffers() = 0;
    virtual bool set_vsync(bool enabled) {
        (void)enabled;
        return true;
    }
    virtual bool set_samples(uint32_t samples) {
        (void)samples;
        return false;
    }
    virtual uint32_t active_samples() const { return 1; }

    // Window attachment for desktop GL1 compatibility contexts (no-op on single-display consoles).
    virtual bool attach_window(void* native_window, uint32_t width, uint32_t height) {
        (void)native_window;
        (void)width;
        (void)height;
        return true;
    }
    virtual void detach_window() {}
    virtual bool window_size(uint32_t& width, uint32_t& height) const {
        width = caps().width;
        height = caps().height;
        return true;
    }

    // Render state.
    virtual void set_viewport(int32_t x, int32_t y, int32_t width, int32_t height) = 0;
    virtual void set_scissor(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height) = 0;
    virtual void clear(bool color, const float rgba[4], bool depth, float depth_value) = 0;
    virtual void set_projection(const float matrix[16]) = 0;                  // column-major
    virtual void set_modelview(const float matrix[16]) = 0;                   // column-major
    virtual void set_texture_matrix(const float matrix[16]) { (void)matrix; } // column-major, unit 0
    virtual void set_raster_state(const FixedRasterState& state) = 0;
    virtual void set_fog(const FixedFogState& fog) = 0;
    virtual void set_lighting(const FixedLightingState& lighting) = 0;
    virtual bool supports_constant_color() const { return false; }
    virtual void set_constant_color(bool enabled, uint32_t rgba8) {
        (void)enabled;
        (void)rgba8;
    }
    virtual bool supports_vertex_tint() const { return false; }
    virtual void set_vertex_tint(uint32_t rgba8) { (void)rgba8; }

    // Textures (handle 0 means untextured).
    virtual uint32_t create_texture(uint32_t width, uint32_t height, FixedTexFormat format, uint32_t mip_count,
                                    const void* data, size_t data_bytes, const FixedSamplerState& sampler) = 0;
    virtual void update_texture(uint32_t handle, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                                FixedTexFormat format, const void* data) = 0;
    virtual void destroy_texture(uint32_t handle) = 0;
    virtual void bind_texture(uint32_t unit, uint32_t handle, const FixedSamplerState* sampler, FixedTexEnv env) = 0;

    // Geometry submission (client-side arrays; normals optional, stride 12 bytes).
    virtual void draw_arrays(Primitive primitive, const FixedVertex* vertices, const float* normals,
                             uint32_t vertex_count) = 0;
    virtual void draw_indexed_u16(Primitive primitive, const FixedVertex* vertices, const float* normals,
                                  uint32_t vertex_count, const uint16_t* indices, uint32_t index_count) = 0;
    virtual void draw_indexed_u32(Primitive primitive, const FixedVertex* vertices, const float* normals,
                                  uint32_t vertex_count, const uint32_t* indices, uint32_t index_count) = 0;

    // Optional state-cache telemetry.
    virtual uint64_t state_changes_avoided() const { return 0; }
    virtual uint64_t state_changes_issued() const { return 0; }

    // Optional RGBA8 top-down backbuffer readback (used by headless goldens and tests on desktop GL1).
    virtual bool read_pixels(void* out_rgba, uint32_t width, uint32_t height, uint32_t row_bytes) {
        (void)out_rgba;
        (void)width;
        (void)height;
        (void)row_bytes;
        return false;
    }

    // Optional top-down RGBA8 backbuffer sub-rect readback (x, y from top-left) for sl_frame_copy.
    virtual bool read_framebuffer_rect(int32_t x, int32_t y, uint32_t width, uint32_t height, void* out_rgba) {
        (void)x;
        (void)y;
        (void)width;
        (void)height;
        (void)out_rgba;
        return false;
    }
};

// Creates the native Sega Dreamcast KOS PowerVR2 fixed-function driver (returns SL_ERROR_UNSUPPORTED on other targets).
sl_result create_pvr_driver(const FixedDriverDesc& desc, FixedDriver** out);

// Whether this build has the native KOS PowerVR2 fixed-function driver.
bool has_pvr_driver();

// Creates the built-in OpenGL 1.2 fixed-function driver (opengx on GC/Wii, pspgl on PSP, picaGL on 3DS, ps2gl on PS2,
// vitaGL on Vita, or SDL3 OpenGL compatibility context on desktop).
// Returns SL_ERROR_UNSUPPORTED when no GL 1.x driver is available in this build.
sl_result create_gl1_driver(const FixedDriverDesc& desc, FixedDriver** out);

// Whether this build has a runtime GL 1.x fixed-function driver.
bool has_gl1_driver();

// Whether this build has any runtime fixed-function driver (PvrDriver or Gl1Driver).
inline bool has_fixed_driver() { return has_pvr_driver() || has_gl1_driver(); }

} // namespace sonar::gpu
