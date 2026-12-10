// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU layer's types: formats, usages, descriptors and capabilities, shaped like SDL_GPU so that the gl backend can
// emulate them. Private to core: nothing here names a backend's types, and nothing above core includes it.
//
// Objects. Every GPU object is an opaque pointer to a type no header defines: each backend casts it to its own.
// Objects are immutable once created, so any thread may use them; the render module's generational handles above
// this layer catch stale use and defer releases until no queued frame refers to them.
//
// Descriptors. A zeroed field means its documented default, as in the public API.
#pragma once

#include <cstddef>
#include <cstdint>

namespace sonar::gpu {

// ---- Objects --------------------------------------------------------------------------------------------------------

struct Buffer;
struct TransferBuffer;
struct Texture;
struct Sampler;
struct Shader;
struct GraphicsPipeline;
struct ComputePipeline;
struct CommandBuffer;
struct RenderPass;
struct CopyPass;
struct ComputePass;
struct Fence;
struct AccelerationStructure; // ray queries (Caps::ray_queries)

inline constexpr uint32_t max_color_targets = 4;
inline constexpr uint32_t max_vertex_buffers = 4;
inline constexpr uint32_t max_vertex_attributes = 16;
// Uniform slots per shader stage, as SDL_GPU has them.
inline constexpr uint32_t max_uniform_slots = 4;
inline constexpr uint32_t max_sampler_bindings = 16;
// Windows one device presents to at once.
inline constexpr uint32_t max_windows = 8;
// Storage buffers a compute pass writes.
inline constexpr uint32_t max_compute_write_buffers = 8;

// ---- Devices and capabilities ---------------------------------------------------------------------------------------

enum class Backend : uint8_t {
    any,    // sdlgpu where available, falling back to gl
    sdlgpu, // SDL_GPU: Vulkan, D3D12, Metal
    gl      // OpenGL 3.3 Core / GLES 3.0 backup backend
};

// What a pipeline cache's data belongs to (Device::pipeline_cache_id): data saved from one device is given only to a
// device of the same identity.
struct PipelineCacheId {
    uint32_t format; // pipeline_cache_* below: the backend whose driver wrote the data
    uint32_t vendor; // the GPU's vendor (a PCI vendor ID on Vulkan)
    uint32_t device; // the GPU's device ID
    uint32_t driver_version;
    uint8_t cache_uuid[16]; // the driver's identity for its cache data (pipelineCacheUUID on Vulkan)
};

// PipelineCacheId::format.
inline constexpr uint32_t pipeline_cache_none = 0;
inline constexpr uint32_t pipeline_cache_vulkan = 1;
inline constexpr uint32_t pipeline_cache_direct3d12 = 2;
inline constexpr uint32_t pipeline_cache_metal = 3;

// Shader formats, as bits.
inline constexpr uint32_t shader_spirv = 1;
inline constexpr uint32_t shader_dxil = 2;
inline constexpr uint32_t shader_msl = 4;
inline constexpr uint32_t shader_glsl = 8;
inline constexpr uint32_t shader_essl = 16;
inline constexpr uint32_t shader_all = shader_spirv | shader_dxil | shader_msl | shader_glsl | shader_essl;

struct DeviceDesc {
    Backend backend;
    // The shader formats the caller can supply; 0: every format. The device takes one of them.
    uint32_t shader_formats;
    // A driver by its backend name ("vulkan", "direct3d12", "metal"); null: the backend chooses.
    const char* driver;
    bool debug;            // the backend's validation, where installed
    bool prefer_low_power; // an integrated GPU over a discrete one
    // Ray queries (Caps::ray_queries), where the build (SONAR_SDL3_RAYS) and the GPU have them. Never fails the
    // device: one without them reports none. False: the device is made as without the option.
    bool rays;
    // A pipeline cache (Caps::pipeline_cache): the driver's compiled pipelines, which the caller saves
    // (Device::pipeline_cache_data) and gives back on a later run, so a pipeline made then is not compiled again.
    // Never fails the device: one without a cache reports none. False: the device is made as without the option.
    bool pipeline_cache;
    // Data the cache starts from, saved on an earlier run, read only while the device is made; null: an empty cache.
    // The backend checks it against the device before the driver sees it, and leaves out data of another device.
    const void* pipeline_cache_data;
    size_t pipeline_cache_size;
    // The identity the data was saved with; with it, data of another driver version is left out too. Null: the
    // backend's own checks only.
    const PipelineCacheId* pipeline_cache_id;
};

// The renderer's features a backend declares in Caps::render_features: SL_RENDER_FEATURE_* (sonar/render/device.h),
// whose values the GPU sink checks are these.
inline constexpr uint32_t feature_native_materials = 0x01;
inline constexpr uint32_t feature_added_lights = 0x02;
inline constexpr uint32_t feature_shadows = 0x04;
inline constexpr uint32_t feature_msaa = 0x08;
inline constexpr uint32_t feature_post = 0x10;
inline constexpr uint32_t feature_bloom = 0x20;
inline constexpr uint32_t feature_ambient_occlusion = 0x40;
inline constexpr uint32_t feature_dynamic_resolution = 0x80;
inline constexpr uint32_t feature_morph = 0x100;
inline constexpr uint32_t feature_rays = 0x200;

// What a device can do. A feature the backend lacks is reported here and never emulated silently, so callers
// choose the workaround.
struct Caps {
    Backend backend;
    char driver[16];         // "vulkan", "direct3d12", "metal"
    char device_name[96];    // the adapter, where the backend reports it
    uint32_t shader_formats; // shader_* bits the device takes
    bool logic_ops;          // blend logic operations
    bool geometry_shaders;
    bool timestamp_queries;
    bool sampler_lod_bias;  // false: the sampler ignores Sampler's lod_bias, so shaders apply it
    bool sample_msaa_depth; // sampling a multisampled depth texture
    bool depth_clamp;       // RasterizerState's depth_clamp
    bool texture_bc;        // BC1 to BC3 sampled 2D textures
    bool texture_bc7;       // BC7 sampled 2D textures
    bool texture_b5g6r5;    // b5g6r5_unorm sampled 2D textures
    bool blit_compressed;   // blit takes a block-compressed source, decoding it
    bool depth24_stencil8;  // d24_unorm_s8_uint depth targets
    bool compute;           // compute pipelines and passes
    // A thread may query fences (`signaled`) while another submits: the query takes no lock a submit takes.
    bool query_beside_submit;
    // An indexed draw's vertex index in a vertex shader counts its base vertex (Vulkan's vertexOffset, Metal's
    // baseVertex); false: it counts from 0 (D3D12's BaseVertexLocation). A non-indexed draw's counts its first vertex
    // either way.
    bool vertex_index_counts_base;
    // The renderer's features (feature_*) this backend was written to carry; a new backend declares 0 until each is
    // proven on it. The GPU sink keeps those whose parts it then makes.
    uint32_t render_features;
    // Acceleration structures, their builds and refits, and ray queries on them in compute and fragment shaders:
    // asked for by DeviceDesc::rays, on a build with SONAR_SDL3_RAYS, on Vulkan 1.2 with VK_KHR_ray_query.
    bool ray_queries;
    // The backend was built with ray queries (SONAR_SDL3_RAYS), so a device asked for them has them where its GPU
    // does: whether ray_queries can be true, whatever DeviceDesc::rays was.
    bool ray_queries_built;
    // A pipeline cache whose data the caller saves and gives back on a later run (Device::pipeline_cache_data): asked
    // for by DeviceDesc::pipeline_cache, on SDL built from source with sonarlib's patches (SONAR_SDL3_FIXES), on
    // Vulkan. Direct3D 12 and Metal have none yet, nor an installed SDL.
    bool pipeline_cache;
    // Runtime SPIR-V cross-compilation (SDL_shadercross): create_shader and create_compute_pipeline accept
    // shader_spirv even on Direct3D 12 or Metal, converting it to DXIL or MSL on the fly.
    bool shader_cross;
};

// ---- Formats --------------------------------------------------------------------------------------------------------

enum class Format : uint8_t {
    invalid,
    r8_unorm,
    rg8_unorm,
    rgba8_unorm,
    rgba8_srgb,
    bgra8_unorm,
    bgra8_srgb,
    b5g6r5_unorm,
    rgb10a2_unorm,
    r16_unorm,
    r16_float,
    r32_float,
    rg16_float,
    rgba16_float,
    rgba32_float,
    r32_uint,
    bc1_unorm,
    bc2_unorm,
    bc3_unorm,
    d16_unorm,
    d24_unorm,
    d32_float,
    d24_unorm_s8_uint,
    d32_float_s8_uint,
    bc7_unorm, // after the others, so the formats before it keep their numbers
    rg32_float,
    count
};

// Active HDR swapchain output encoding for a claimed window (Device::hdr_mode).
enum class HdrMode : uint8_t { none = 0, extended_linear = 1, hdr10_st2084 = 2 };

struct FormatInfo {
    uint8_t block_bytes; // bytes per texel, or per block for a compressed format; 0 for invalid
    uint8_t block_size;  // texels on a block's side: 1, or 4 for BC
    bool depth;
    bool stencil;
};

FormatInfo format_info(Format format);
// Bytes of a width x height region, rows tightly packed; 0 for invalid.
uint32_t format_bytes(Format format, uint32_t width, uint32_t height);

// ---- Buffers --------------------------------------------------------------------------------------------------------

// Buffer usage bits.
inline constexpr uint32_t buffer_vertex = 1;
inline constexpr uint32_t buffer_index = 2;
inline constexpr uint32_t buffer_indirect = 4;
inline constexpr uint32_t buffer_graphics_storage = 8; // read by vertex and fragment shaders
inline constexpr uint32_t buffer_compute_read = 16;    // read by compute shaders
inline constexpr uint32_t buffer_compute_write = 32;   // written by compute shaders
inline constexpr uint32_t buffer_ray_input = 64;       // read by acceleration structure builds (Caps::ray_queries)

// An indirect draw's arguments, as draw() and draw_indexed() take them.
struct IndirectDraw {
    uint32_t vertices, instances, first_vertex, first_instance;
};
struct IndexedIndirectDraw {
    uint32_t indices, instances, first_index;
    int32_t vertex_offset;
    uint32_t first_instance;
};

struct BufferDesc {
    uint32_t usage; // buffer_* bits; at least one
    uint32_t size;  // bytes; nonzero
    const char* debug_name;
};

enum class TransferUsage : uint8_t { upload, download };

struct TransferBufferDesc {
    TransferUsage usage;
    uint32_t size; // bytes; nonzero
    const char* debug_name;
};

// ---- Textures and samplers ------------------------------------------------------------------------------------------

// Texture usage bits.
inline constexpr uint32_t texture_sampler = 1;
inline constexpr uint32_t texture_color_target = 2;
inline constexpr uint32_t texture_depth_target = 4;

enum class TextureType : uint8_t { tex2d, tex2d_array, cube, tex3d };

struct TextureDesc {
    TextureType type;
    Format format;            // not invalid
    uint32_t usage;           // texture_* bits; at least one
    uint32_t width, height;   // nonzero
    uint32_t depth_or_layers; // 0: 1; 6 for a cube
    uint32_t mip_levels;      // 0: 1
    uint32_t samples;         // 0 or 1: single-sampled; else 2, 4 or 8, for a 2D target with one level
    const char* debug_name;
};

enum class Filter : uint8_t { nearest, linear };
enum class MipmapMode : uint8_t { nearest, linear };
enum class AddressMode : uint8_t { repeat, mirrored_repeat, clamp_to_edge };
enum class CompareOp : uint8_t { never, less, equal, less_equal, greater, not_equal, greater_equal, always };

struct SamplerDesc {
    Filter min_filter, mag_filter;
    MipmapMode mipmap_mode;
    AddressMode address_u, address_v, address_w;
    float lod_bias; // ignored where Caps::sampler_lod_bias is false
    float min_lod;
    float max_lod;        // 0: every level
    float max_anisotropy; // 0 or 1: off
    bool compare;         // a depth-comparison sampler, with compare_op
    CompareOp compare_op;
    const char* debug_name;
};

// ---- Shaders and pipelines ------------------------------------------------------------------------------------------

// compute: for push_uniforms; a compute shader is a ComputePipeline, not a Shader.
enum class ShaderStage : uint8_t { vertex, fragment, compute };

struct ShaderDesc {
    ShaderStage stage;
    uint32_t format; // one shader_* bit the device takes
    const void* code;
    size_t code_size;
    const char* entry; // null: "main"
    uint32_t samplers, storage_textures, storage_buffers, uniform_buffers;
    // A fragment shader's top levels, read by ray queries: bindings after its storage buffers (Caps::ray_queries).
    uint32_t acceleration_structures;
    const char* debug_name;
};

enum class VertexFormat : uint8_t {
    invalid,
    float1,
    float2,
    float3,
    float4,
    ubyte4_norm,
    byte4_norm,
    ushort2_norm,
    short2_norm,
    short4_norm,
    half2,
    half4,
    uint1,
    uint2,
    ubyte4
};

struct VertexBufferLayout {
    uint32_t stride;
    bool per_instance;
};

struct VertexAttribute {
    uint32_t location;
    uint32_t buffer; // index into VertexLayout::buffers
    VertexFormat format;
    uint32_t offset;
};

struct VertexLayout {
    VertexBufferLayout buffers[max_vertex_buffers];
    uint32_t buffer_count;
    VertexAttribute attributes[max_vertex_attributes];
    uint32_t attribute_count;
};

enum class Primitive : uint8_t { triangle_list, triangle_strip, line_list, line_strip, point_list };
enum class FillMode : uint8_t { fill, line };
enum class CullMode : uint8_t { none, front, back };
enum class FrontFace : uint8_t { counter_clockwise, clockwise };

struct RasterizerState {
    FillMode fill;
    CullMode cull;
    FrontFace front_face;
    bool depth_bias;
    float depth_bias_constant, depth_bias_clamp, depth_bias_slope;
    bool depth_clamp; // clamp depth instead of clipping it; needs Caps::depth_clamp
};

enum class StencilOp : uint8_t {
    keep,
    zero,
    replace,
    increment_clamp,
    decrement_clamp,
    invert,
    increment_wrap,
    decrement_wrap
};

struct StencilFace {
    StencilOp fail, pass, depth_fail;
    CompareOp compare;
};

struct DepthStencilState {
    bool depth_test;
    bool depth_write;
    CompareOp depth_compare;
    bool stencil_test;
    StencilFace front, back;
    uint8_t stencil_read_mask, stencil_write_mask;
};

enum class BlendFactor : uint8_t {
    zero,
    one,
    src_color,
    one_minus_src_color,
    dst_color,
    one_minus_dst_color,
    src_alpha,
    one_minus_src_alpha,
    dst_alpha,
    one_minus_dst_alpha,
    constant_color,
    one_minus_constant_color,
    src_alpha_saturate
};
enum class BlendOp : uint8_t { add, subtract, reverse_subtract, min, max };

// Color write mask bits; a zero mask writes every channel.
inline constexpr uint8_t write_r = 1;
inline constexpr uint8_t write_g = 2;
inline constexpr uint8_t write_b = 4;
inline constexpr uint8_t write_a = 8;
inline constexpr uint8_t write_none = 16; // writes no channel

struct ColorTarget {
    Format format;
    bool blend;
    BlendFactor src_color, dst_color;
    BlendOp color_op;
    BlendFactor src_alpha, dst_alpha;
    BlendOp alpha_op;
    uint8_t write_mask; // write_* bits; 0: every channel
};

struct GraphicsPipelineDesc {
    Shader* vertex;
    Shader* fragment;
    VertexLayout vertex_layout;
    Primitive primitive;
    RasterizerState rasterizer;
    uint32_t samples; // 0 or 1: single-sampled
    DepthStencilState depth_stencil;
    ColorTarget color_targets[max_color_targets];
    uint32_t color_target_count;
    Format depth_format; // invalid: no depth target
    const char* debug_name;
};

// A compute shader with its bindings, counted as SDL_GPUComputePipelineCreateInfo counts them.
struct ComputePipelineDesc {
    uint32_t format; // one shader_* bit the device takes
    const void* code;
    size_t code_size;
    const char* entry;                                    // null: "main"
    uint32_t samplers, storage_textures, storage_buffers; // read
    uint32_t write_storage_textures, write_storage_buffers;
    uint32_t uniform_buffers;
    // Top levels read by ray queries: bindings after the read storage buffers (Caps::ray_queries).
    uint32_t acceleration_structures;
    uint32_t threads_x, threads_y, threads_z; // a group's threads, as the shader declares them
    const char* debug_name;
};

// ---- Passes ---------------------------------------------------------------------------------------------------------

enum class LoadOp : uint8_t { load, clear, dont_care };
enum class StoreOp : uint8_t { store, dont_care, resolve, resolve_and_store };

struct Color {
    float r, g, b, a;
};

struct ColorAttachment {
    Texture* texture;
    uint32_t mip_level;
    uint32_t layer; // or depth plane
    LoadOp load;
    StoreOp store;
    Color clear;
    Texture* resolve; // with StoreOp::resolve or resolve_and_store
    bool cycle;       // discards the texture's contents when it is still in use (SDL_GPU cycling); needs LoadOp::clear
                      // or dont_care
    bool cycle_resolve; // the same for the resolve texture, which the resolve then writes whole
};

struct DepthAttachment {
    Texture* texture;
    LoadOp load;
    StoreOp store;
    LoadOp stencil_load;
    StoreOp stencil_store;
    float clear_depth;
    uint8_t clear_stencil;
    bool cycle;
    uint32_t layer; // of a 2D array texture: the layer drawn into; 0 for a 2D texture
};

struct RenderPassDesc {
    ColorAttachment color[max_color_targets];
    uint32_t color_count;
    DepthAttachment depth; // depth.texture null: none
};

struct Viewport {
    float x, y, width, height;
    float min_depth, max_depth;
};

struct Rect {
    int32_t x, y;
    int32_t width, height;
};

struct BufferBinding {
    Buffer* buffer;
    uint32_t offset;
};

// A storage buffer a compute pass writes. cycle: when the GPU still uses the buffer, write fresh memory instead of
// waiting; what the buffer held is then not there to read.
struct WriteBufferBinding {
    Buffer* buffer;
    bool cycle;
};

struct TextureSamplerBinding {
    Texture* texture;
    Sampler* sampler;
};

enum class IndexSize : uint8_t { u16, u32 };

// A region of one mip level and layer of a texture.
struct TextureRegion {
    Texture* texture;
    uint32_t mip_level;
    uint32_t layer;
    uint32_t x, y, z;
    uint32_t width, height, depth; // depth 0: 1
};

// A texel of one mip level and layer: where a copy lands.
struct TextureLocation {
    Texture* texture;
    uint32_t mip_level;
    uint32_t layer;
    uint32_t x, y, z;
};

// Texel data in a transfer buffer.
struct TextureTransfer {
    TransferBuffer* transfer;
    uint32_t offset;
    uint32_t row_texels; // 0: the region's width
    uint32_t layer_rows; // 0: the region's height
};

struct BufferRegion {
    Buffer* buffer;
    uint32_t offset;
    uint32_t size;
};

struct BlitDesc {
    TextureRegion source;      // depth unused
    TextureRegion destination; // depth unused
    Filter filter;
    LoadOp load; // of the destination: load, clear or dont_care
    Color clear;
    bool cycle;
};

// ---- Acceleration structures ----------------------------------------------------------------------------------------
//
// For ray queries (Caps::ray_queries, M6 17l): a bottom level holds triangles in their own space, a top level placed
// instances of bottom levels. Shaders read top levels, bound like storage buffers.

enum class AccelerationLevel : uint8_t { bottom, top };

// AccelerationStructureDesc flags.
inline constexpr uint32_t accel_allow_refit = 1; // may be refit after its first build (a little slower to trace)
inline constexpr uint32_t accel_fast_build = 2;  // build quickly rather than trace quickly: rebuilt every frame

// Top levels a stage binds; a bottom level's geometries.
inline constexpr uint32_t max_acceleration_bindings = 4;
inline constexpr uint32_t max_acceleration_geometries = 16;

// Triangles of three-float positions, indexed or not. At creation only the counts, whether there are indices, the
// index size and opaque matter; a build reads the buffers, made with buffer_ray_input.
struct TriangleGeometry {
    Buffer* vertices;
    uint32_t vertex_offset; // a multiple of 4
    uint32_t vertex_stride; // at least 12, a multiple of 4
    uint32_t vertex_count;  // one more than the largest index; without indices, at least three a triangle
    Buffer* indices;        // null: the positions are the triangles, three by three
    uint32_t index_offset;  // a multiple of the index size
    IndexSize index_size;
    bool opaque; // never offered to a query's loop as a candidate
    uint32_t triangle_count;
};

struct AccelerationStructureDesc {
    AccelerationLevel level;
    uint32_t flags; // accel_* bits
    // A bottom level: the largest geometries it will be built from, 1 to max_acceleration_geometries.
    const TriangleGeometry* geometries;
    uint32_t geometry_count;
    uint32_t max_instances; // a top level: the most instances it will hold; nonzero
    const char* debug_name;
};

// AccelerationInstance flags.
inline constexpr uint8_t instance_cull_disable = 1;    // both faces are hit
inline constexpr uint8_t instance_flip_facing = 2;     // clockwise faces are front faces
inline constexpr uint8_t instance_force_opaque = 4;    // its geometries are opaque
inline constexpr uint8_t instance_force_no_opaque = 8; // its geometries are candidates

struct AccelerationInstance {
    float transform[3][4]; // rows of a 3x4 matrix from the bottom level's space
    uint32_t id;           // 24 bits, read back by queries as the custom index
    uint8_t mask;          // hit only by queries whose cull mask shares a bit
    uint8_t flags;         // instance_* bits
    AccelerationStructure* bottom;
};

// One build: a bottom level from its geometries, or a top level from its instances. A refit keeps the counts of the
// structure's last build and moves its vertices or instances (accel_allow_refit).
struct AccelerationBuild {
    AccelerationStructure* structure;
    bool refit;
    const TriangleGeometry* geometries; // a bottom level: as many as at its creation, each within its creation's
    uint32_t geometry_count;
    const AccelerationInstance* instances; // a top level: at most its max_instances
    uint32_t instance_count;
};

// ---- Windows --------------------------------------------------------------------------------------------------------

// Present modes, as bits.
inline constexpr uint32_t present_vsync = 1;     // waits for the vertical blank
inline constexpr uint32_t present_mailbox = 2;   // replaces the queued image; never tears
inline constexpr uint32_t present_immediate = 4; // presents at once; may tear

} // namespace sonar::gpu
