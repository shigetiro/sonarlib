#include "render/gpu_sink.hpp"

#include "fs/path.hpp"
#include "gpu/device.hpp"
#include "render/null_sink.hpp"
#include "render/pipeline_list.hpp"
#include "runtime/window.hpp"
#if SONAR_WITH_UI
#include "render/ui_renderer.hpp"
#include "ui/ui.hpp"
#endif

#include <sonar/base/endian.h>
#include <sonar/base/handle_pool.hpp>
#include <sonar/base/jobs.hpp>
#include <sonar/base/log.h>
#include <sonar/base/math.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/fs.h>
#include <sonar/shaders/builtin_shaders.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace sonar::render {
namespace {

constexpr uint32_t default_width = 640;
constexpr uint32_t default_height = 480;
constexpr uint32_t max_size = 16384; // the main target's largest side, which every backend can make
constexpr gpu::Format color_format = gpu::Format::rgba8_unorm;
// Vulkan's guaranteed limits for a vertex binding's stride and an attribute's offset.
constexpr uint32_t max_stride = 2048;
constexpr uint32_t pipeline_slots = 1024; // a power of two
constexpr uint8_t no_color = 0xff;        // PipelineKey::color_format for a mesh without colors
// Pipelines are made on these many workers besides the calling thread: drivers compile in parallel, and more would
// take cores from the game.
constexpr unsigned max_pipeline_workers = 4;

// What a mesh pipeline bakes: the mesh's primitive and vertex layout, and the material's state.
struct PipelineKey {
    uint8_t primitive = 0;       // sl_primitive
    uint8_t position_format = 0; // sl_vertex_format
    uint8_t color_format = no_color;
    uint8_t blend = 0; // sl_blend
    uint8_t cull = 0;  // sl_cull; SL_CULL_NONE for lines and points, which have no faces
    uint8_t depth = 0; // SL_MATERIAL_NO_DEPTH_TEST and SL_MATERIAL_NO_DEPTH_WRITE
    uint16_t stride = 0;
    uint16_t position_offset = 0;
    uint16_t color_offset = 0;

    bool operator==(const PipelineKey&) const = default;
};
static_assert(sizeof(PipelineKey) == 12 && std::has_unique_object_representations_v<PipelineKey>);

uint32_t hash_key(const PipelineKey& key) {
    unsigned char bytes[sizeof key];
    std::memcpy(bytes, &key, sizeof key);
    uint32_t h = 2166136261u; // FNV-1a
    for (unsigned char b : bytes)
        h = (h ^ b) * 16777619u;
    return h;
}

// The pipeline list's records (render/pipeline_list.hpp): a key's fields in order, little-endian. Bump the version
// when a field changes meaning.
constexpr PipelineListHeader list_header{1, 12};

void encode_key(const PipelineKey& key, uint8_t* out) {
    out[0] = key.primitive;
    out[1] = key.position_format;
    out[2] = key.color_format;
    out[3] = key.blend;
    out[4] = key.cull;
    out[5] = key.depth;
    sl_store_le16(out + 6, key.stride);
    sl_store_le16(out + 8, key.position_offset);
    sl_store_le16(out + 10, key.color_offset);
}

// False for a key no mesh and material could make, which a damaged or foreign list may hold.
bool decode_key(const uint8_t* in, PipelineKey& key) {
    key.primitive = in[0];
    key.position_format = in[1];
    key.color_format = in[2];
    key.blend = in[3];
    key.cull = in[4];
    key.depth = in[5];
    key.stride = sl_load_le16(in + 6);
    key.position_offset = sl_load_le16(in + 8);
    key.color_offset = sl_load_le16(in + 10);
    const auto fits = [&key](uint8_t format, uint16_t offset) {
        const uint32_t size = vertex_format_size(format);
        return size != 0 && format != SL_VERTEX_UINT8X4 && uint32_t{offset} + size <= key.stride;
    };
    return key.primitive <= SL_PRIMITIVE_POINTS && key.blend <= SL_BLEND_MULTIPLY && key.cull <= SL_CULL_NONE &&
           (key.primitive == SL_PRIMITIVE_TRIANGLES || key.cull == SL_CULL_NONE) &&
           (key.depth & ~(SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE)) == 0 &&
           key.stride <= max_stride && fits(key.position_format, key.position_offset) &&
           (key.color_format == no_color ? key.color_offset == 0 : fits(key.color_format, key.color_offset));
}

// A slot of the pipeline table. The game thread alone inserts: it claims a slot by writing its key, makes the
// pipeline, then sets used with release. The main thread reads key and pipeline only after loading used with
// acquire. Slots are never removed, and every slot claimed during a submit is used before the submit hands its
// frame over, so a key the reader looks for has only used slots before it in its probe sequence.
struct PipelineSlot {
    PipelineKey key;
    gpu::GraphicsPipeline* pipeline = nullptr; // null when creating it failed: its draws are skipped
    bool claimed = false;                      // the inserting thread's alone
    std::atomic<bool> used{false};
};

// A mesh as the device holds it. vertices is null when the mesh cannot be drawn.
struct MeshMirror {
    uint32_t id = 0; // its handle; 0: none
    gpu::Buffer* vertices = nullptr;
    gpu::Buffer* indices = nullptr;
    gpu::IndexSize index_size = gpu::IndexSize::u16;
    uint32_t elements = 0; // Mesh::element_count()
    PipelineKey layout;    // the mesh's fields of its pipelines' key
};

struct MaterialMirror {
    uint32_t id = 0;
    uint8_t blend = 0, cull = 0, depth = 0;
    float alpha_cutoff = 0.0f;
};

// mesh.frag's uniform buffer.
struct DrawUniforms {
    float color[4];
    float alpha_cutoff;
    float pad[3];
};

enum ShaderId : uint32_t {
    vs_mesh,
    vs_mesh_color,
    vs_mesh_points,
    vs_mesh_color_points,
    vs_clear,
    fs_mesh,
    fs_solid_color,
    shader_count
};
constexpr const char* shader_names[shader_count] = {
    "mesh.vert",  "mesh_color.vert", "mesh_points.vert", "mesh_color_points.vert",
    "clear.vert", "mesh.frag",       "solid_color.frag"};
// The overlay's renderer's (render/ui_renderer.hpp), which the device must take too.
constexpr const char* ui_shader_names[] = {"ui.vert", "ui.frag"};

gpu::VertexFormat vertex_format(uint32_t format) {
    switch (format) {
    case SL_VERTEX_FLOAT1: return gpu::VertexFormat::float1;
    case SL_VERTEX_FLOAT2: return gpu::VertexFormat::float2;
    case SL_VERTEX_FLOAT3: return gpu::VertexFormat::float3;
    case SL_VERTEX_FLOAT4: return gpu::VertexFormat::float4;
    case SL_VERTEX_UNORM8X4: return gpu::VertexFormat::ubyte4_norm;
    case SL_VERTEX_UINT8X4: return gpu::VertexFormat::ubyte4;
    case SL_VERTEX_SNORM16X2: return gpu::VertexFormat::short2_norm;
    case SL_VERTEX_SNORM16X4: return gpu::VertexFormat::short4_norm;
    }
    return gpu::VertexFormat::invalid;
}

gpu::Primitive primitive(uint32_t p) {
    switch (p) {
    case SL_PRIMITIVE_LINES: return gpu::Primitive::line_list;
    case SL_PRIMITIVE_POINTS: return gpu::Primitive::point_list;
    default: return gpu::Primitive::triangle_list;
    }
}

gpu::CullMode cull_mode(uint32_t cull) {
    switch (cull) {
    case SL_CULL_BACK: return gpu::CullMode::back;
    case SL_CULL_FRONT: return gpu::CullMode::front;
    default: return gpu::CullMode::none;
    }
}

// The main target's alpha keeps coverage: ALPHA adds the fragment's, ADD and MULTIPLY leave it.
gpu::ColorTarget color_target(uint32_t blend) {
    using F = gpu::BlendFactor;
    gpu::ColorTarget t{};
    t.format = color_format;
    t.blend = blend != SL_BLEND_OPAQUE;
    t.src_alpha = F::zero;
    t.dst_alpha = F::one;
    switch (blend) {
    case SL_BLEND_ALPHA:
        t.src_color = F::src_alpha;
        t.dst_color = F::one_minus_src_alpha;
        t.src_alpha = F::one;
        t.dst_alpha = F::one_minus_src_alpha;
        break;
    case SL_BLEND_ADD:
        t.src_color = F::src_alpha;
        t.dst_color = F::one;
        break;
    case SL_BLEND_MULTIPLY:
        t.src_color = F::dst_color;
        t.dst_color = F::zero;
        break;
    default: break;
    }
    return t;
}

// The shader_* bits every built-in shader has a blob for.
uint32_t library_formats() {
    uint32_t formats = gpu::shader_all;
    auto take = [&formats](const char* name) {
        const sl_shader_blob_set* set = sl_shader_blob_library_find(&builtin_shaders, name);
        uint32_t has = 0;
        if (set && sl_shader_blob_set_find(set, SL_SHADER_BLOB_SPIRV))
            has |= gpu::shader_spirv;
        if (set && sl_shader_blob_set_find(set, SL_SHADER_BLOB_DXIL))
            has |= gpu::shader_dxil;
        if (set && sl_shader_blob_set_find(set, SL_SHADER_BLOB_MSL))
            has |= gpu::shader_msl;
        formats &= has;
    };
    for (const char* name : shader_names)
        take(name);
#if SONAR_WITH_UI
    for (const char* name : ui_shader_names)
        take(name);
#endif
    return formats;
}

gpu::Backend backend(uint32_t b) {
    switch (b) {
    case SL_GPU_BACKEND_SDLGPU: return gpu::Backend::sdlgpu;
    case SL_GPU_BACKEND_GL: return gpu::Backend::gl;
    default: return gpu::Backend::any;
    }
}

const sl_vertex_attribute* find_attribute(const Mesh& mesh, sl_vertex_semantic semantic) {
    for (uint32_t i = 0; i < mesh.attribute_count; ++i)
        if (mesh.attributes[i].semantic == semantic)
            return &mesh.attributes[i];
    return nullptr;
}

// Column by column, as the shaders' float4x4 reads it.
void store_columns(const Mat44& m, float (&out)[16]) {
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r)
            out[c * 4 + r] = m.m[r][c];
}

class GpuSink final : public RenderSink {
  public:
    explicit GpuSink(bool hash) : checks_(hash) {}
    ~GpuSink() override;

    sl_result init(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials);

    void destroy() override { mem_delete(this); }
    void mesh_created(uint32_t id, const Mesh& mesh, const void* vertices, const void* indices) override;
    void mesh_destroyed(uint32_t id) override;
    void material_created(uint32_t id, const Material& material) override;
    void material_destroyed(uint32_t id) override { materials_[handle_index(id)] = {}; }
    void submitted(Frame& frame, const Resources& resources) override;
    void present(const sl_resolved_frame& frame, const Frame& current) override;
    sl_result read_pixels(void* out, uint32_t row_bytes) override;
    void stats(sl_render_stats& out) const override {
        out.pipelines = made_.load(std::memory_order_relaxed);
        out.pipelines_warmed = warmed_.load(std::memory_order_relaxed);
    }

  private:
    // Clear pipelines, by what they write.
    enum ClearKind : uint32_t { clear_color, clear_depth, clear_both, clear_kinds };

    static PipelineKey draw_key(const MeshMirror& mesh, const MaterialMirror& material) {
        PipelineKey key = mesh.layout;
        key.blend = material.blend;
        key.cull = mesh.layout.primitive == SL_PRIMITIVE_TRIANGLES ? material.cull : uint8_t{SL_CULL_NONE};
        key.depth = material.depth;
        return key;
    }
    // Main thread: the key's pipeline, or null when it was never made or making it failed.
    gpu::GraphicsPipeline* find_pipeline(const PipelineKey& key) const;
    // Game thread: claims a slot for the key unless the table has it; make_claimed() makes what was claimed, on the
    // workers when there is more than one, and returns how many it made.
    void claim_pipeline(const PipelineKey& key);
    uint32_t make_claimed();
    gpu::GraphicsPipeline* create_pipeline(const PipelineKey& key) const;
    // Makes the pipelines the list at list_path_ names, at init.
    void warm_pipelines();
    // Writes the keys of every pipeline made to list_path_, when they differ from what warm_pipelines() read.
    void save_pipelines();
    gpu::GraphicsPipeline* create_clear_pipeline(ClearKind kind);
    // Fills new buffers with data, or zeros where data is null, and submits the copy. Game thread.
    bool upload(gpu::Buffer* vertices, uint32_t vertex_bytes, const void* vertex_data, gpu::Buffer* indices,
                uint32_t index_bytes, const void* index_data);
    // Clears the main target to black and far depth.
    bool clear_target();

    NullSink checks_;
    gpu::Device* device_ = nullptr;
    gpu::Texture* color_ = nullptr;
    gpu::Texture* depth_ = nullptr;
    gpu::Format depth_format_ = gpu::Format::invalid;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    gpu::Shader* shaders_[shader_count] = {};
    gpu::GraphicsPipeline* clear_pipelines_[clear_kinds] = {};
    Vector<MeshMirror> meshes_;        // by handle index
    Vector<MaterialMirror> materials_; // by handle index
    PipelineSlot pipelines_[pipeline_slots];
    Vector<uint32_t> claimed_; // slots claimed and not made yet; capacity pipeline_slots
    JobSystem jobs_;           // makes pipelines
    fs::PathBuf list_path_;    // the pipeline list; empty: none
    bool list_stale_ = false;  // the list lacks a pipeline made, or names one that failed or is invalid
    std::atomic<uint32_t> made_{0};
    std::atomic<uint32_t> warmed_{0};
    bool table_full_logged_ = false;     // game thread
    bool present_failed_logged_ = false; // main thread
#if SONAR_WITH_UI
    UiRenderer* ui_ = nullptr; // null when it could not be made: the overlay is not drawn
#endif
};

GpuSink::~GpuSink() {
    jobs_.stop();
    if (!device_)
        return;
    save_pipelines();
#if SONAR_WITH_UI
    // The overlay forgets the renderer, destroying its textures there, before the renderer goes.
    if (ui_)
        ui_set_default_renderer(nullptr);
#endif
    // The windows show color_ and the overlay: they go back to their surfaces before either is released.
    if (WindowSystem* windows = window_system())
        windows->drop_gpu_device(device_);
#if SONAR_WITH_UI
    mem_delete(ui_);
#endif
    for (MeshMirror& m : meshes_) {
        device_->release(m.vertices);
        device_->release(m.indices);
    }
    for (PipelineSlot& slot : pipelines_)
        if (slot.used.load(std::memory_order_acquire))
            device_->release(slot.pipeline);
    for (gpu::GraphicsPipeline* p : clear_pipelines_)
        device_->release(p);
    for (gpu::Shader* s : shaders_)
        device_->release(s);
    device_->release(color_);
    device_->release(depth_);
    device_->destroy();
}

sl_result GpuSink::init(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials) {
    width_ = desc.width ? desc.width : default_width;
    height_ = desc.height ? desc.height : default_height;
    if (width_ > max_size || height_ > max_size)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!meshes_.resize(max_meshes) || !materials_.resize(max_materials) || !claimed_.reserve(pipeline_slots))
        return SL_ERROR_OUT_OF_MEMORY;
    if (desc.pipeline_cache) {
        if (!list_path_.assign(desc.pipeline_cache))
            return SL_ERROR_INVALID_ARGUMENT;
    } else {
        char dir[fs::max_host_path];
        size_t size = 0;
        if (sl_fs_user_dir(SL_USER_DIR_CACHE, dir, sizeof dir, &size) == SL_OK &&
            !(list_path_.assign(dir, size) && list_path_.append_raw("/pipelines.slpc", 15)))
            (void)list_path_.assign(""); // too long: none
    }

    gpu::DeviceDesc device_desc{};
    device_desc.backend = backend(static_cast<uint32_t>(desc.backend));
    device_desc.shader_formats = library_formats();
    if (device_desc.shader_formats == 0) {
        SL_ERROR("render", "the GPU sink's shaders were built in no format a GPU backend takes");
        return SL_ERROR_UNSUPPORTED;
    }
    const sl_result result = gpu::create_device(device_desc, &device_);
    if (result != SL_OK)
        return result;

    for (uint32_t i = 0; i < shader_count; ++i) {
        const sl_shader_blob_set* set = sl_shader_blob_library_find(&builtin_shaders, shader_names[i]);
        shaders_[i] = set ? gpu::create_shader(*device_, *set) : nullptr;
        if (!shaders_[i]) {
            SL_ERROR("render", "the GPU sink cannot create shader %s", shader_names[i]);
            return SL_ERROR_UNSUPPORTED;
        }
    }
    for (gpu::Format f : {gpu::Format::d32_float, gpu::Format::d24_unorm, gpu::Format::d16_unorm})
        if (device_->supports_format(f, gpu::TextureType::tex2d, gpu::texture_depth_target)) {
            depth_format_ = f;
            break;
        }
    if (depth_format_ == gpu::Format::invalid) {
        SL_ERROR("render", "the GPU has no depth format the GPU sink can use");
        return SL_ERROR_UNSUPPORTED;
    }

    gpu::TextureDesc texture{};
    texture.type = gpu::TextureType::tex2d;
    texture.format = color_format;
    texture.usage = gpu::texture_color_target | gpu::texture_sampler;
    texture.width = width_;
    texture.height = height_;
    texture.debug_name = "main target";
    color_ = device_->create_texture(texture);
    texture.format = depth_format_;
    texture.usage = gpu::texture_depth_target;
    texture.debug_name = "main depth";
    depth_ = device_->create_texture(texture);
    if (!color_ || !depth_)
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t k = 0; k < clear_kinds; ++k)
        if (!(clear_pipelines_[k] = create_clear_pipeline(static_cast<ClearKind>(k))))
            return SL_ERROR_UNSUPPORTED;
    if (!clear_target())
        return SL_ERROR_IO;
    // Without workers, pipelines are made on the calling thread.
    (void)jobs_.start(std::min(JobSystem::default_worker_count(), max_pipeline_workers));
    warm_pipelines();

    SwapchainOverlay* overlay = nullptr;
#if SONAR_WITH_UI
    // Without it the game still runs; only the overlay is not drawn.
    ui_ = mem_new<UiRenderer>(*device_);
    if (ui_ && !ui_->init()) {
        mem_delete(ui_);
        ui_ = nullptr;
    }
    if (!ui_)
        SL_WARN("render", "the GPU sink has no renderer for the overlay: it is not drawn");
    overlay = ui_;
#endif
    if (WindowSystem* windows = window_system()) {
        windows->set_gpu_image(device_, color_, overlay);
        windows->attach_gpu_device(device_);
    }
#if SONAR_WITH_UI
    if (ui_)
        ui_set_default_renderer(ui_);
#endif
    return SL_OK;
}

// ---- Resources (game thread) ------------------------------------------------------------------------------------

void GpuSink::mesh_created(uint32_t id, const Mesh& mesh, const void* vertices, const void* indices) {
    MeshMirror& m = meshes_[handle_index(id)];
    m = {};
    m.id = id;
    const sl_vertex_attribute* position = find_attribute(mesh, SL_VERTEX_POSITION);
    const sl_vertex_attribute* color = find_attribute(mesh, SL_VERTEX_COLOR);
    if (color && color->format == SL_VERTEX_UINT8X4)
        color = nullptr; // integers cannot feed the shader's float color
    const uint64_t vertex_bytes = uint64_t{mesh.vertex_count} * mesh.vertex_stride;
    const uint32_t index_size = mesh.index_format == SL_INDEX_U32 ? 4 : 2;
    const uint64_t index_bytes = mesh.index_format == SL_INDEX_NONE ? 0 : uint64_t{mesh.index_count} * index_size;
    const char* problem = nullptr;
    if (!position || position->format == SL_VERTEX_UINT8X4)
        problem = "has no position the GPU sink can draw";
    else if (mesh.vertex_stride > max_stride)
        problem = "has a vertex stride above 2048 bytes";
    else if (vertex_bytes + index_bytes > UINT32_MAX - 8)
        problem = "is larger than 4 GiB";
    if (problem) {
        SL_WARN("render", "mesh \"%s\" %s: it is not drawn", mesh.name, problem);
        return;
    }

    // Copies and buffers work in multiples of 4 bytes.
    const auto round4 = [](uint64_t n) { return static_cast<uint32_t>((n + 3) & ~uint64_t{3}); };
    const char* name = mesh.name[0] ? mesh.name : "mesh";
    gpu::Buffer* vb = device_->create_buffer({gpu::buffer_vertex, round4(vertex_bytes), name});
    gpu::Buffer* ib = index_bytes ? device_->create_buffer({gpu::buffer_index, round4(index_bytes), name}) : nullptr;
    if (!vb || (index_bytes && !ib) ||
        !upload(vb, static_cast<uint32_t>(vertex_bytes), vertices, ib, static_cast<uint32_t>(index_bytes), indices)) {
        SL_WARN("render", "mesh \"%s\" could not be copied to the GPU: it is not drawn", mesh.name);
        device_->release(vb);
        device_->release(ib);
        return;
    }
    m.vertices = vb;
    m.indices = ib;
    m.index_size = index_size == 4 ? gpu::IndexSize::u32 : gpu::IndexSize::u16;
    m.elements = mesh.element_count();
    m.layout.primitive = static_cast<uint8_t>(mesh.primitive);
    m.layout.stride = static_cast<uint16_t>(mesh.vertex_stride);
    m.layout.position_format = static_cast<uint8_t>(position->format);
    m.layout.position_offset = static_cast<uint16_t>(position->offset);
    if (color) {
        m.layout.color_format = static_cast<uint8_t>(color->format);
        m.layout.color_offset = static_cast<uint16_t>(color->offset);
    }
}

void GpuSink::mesh_destroyed(uint32_t id) {
    MeshMirror& m = meshes_[handle_index(id)];
    device_->release(m.vertices);
    device_->release(m.indices);
    m = {};
}

void GpuSink::material_created(uint32_t id, const Material& material) {
    MaterialMirror& m = materials_[handle_index(id)];
    m.id = id;
    m.blend = static_cast<uint8_t>(material.blend);
    m.cull = static_cast<uint8_t>(material.cull);
    m.depth = static_cast<uint8_t>(material.flags & (SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE));
    m.alpha_cutoff = material.alpha_cutoff;
}

bool GpuSink::upload(gpu::Buffer* vertices, uint32_t vertex_bytes, const void* vertex_data, gpu::Buffer* indices,
                     uint32_t index_bytes, const void* index_data) {
    const uint32_t index_offset = (vertex_bytes + 3) & ~3u;
    const uint32_t total = index_offset + ((index_bytes + 3) & ~3u);
    gpu::TransferBuffer* transfer = device_->create_transfer_buffer({gpu::TransferUsage::upload, total, "mesh upload"});
    if (!transfer)
        return false;
    bool ok = false;
    if (auto* bytes = static_cast<uint8_t*>(device_->map(transfer, false))) {
        std::memset(bytes, 0, total);
        if (vertex_data)
            std::memcpy(bytes, vertex_data, vertex_bytes);
        if (index_data)
            std::memcpy(bytes + index_offset, index_data, index_bytes);
        device_->unmap(transfer);
        if (gpu::CommandBuffer* cmd = device_->acquire_command_buffer()) {
            gpu::CopyPass* pass = device_->begin_copy_pass(cmd);
            ok = pass != nullptr;
            if (pass) {
                ok = device_->upload(pass, transfer, 0, {vertices, 0, index_offset}, false) &&
                     (!indices ||
                      device_->upload(pass, transfer, index_offset, {indices, 0, total - index_offset}, false));
                device_->end_copy_pass(pass);
            }
            ok = device_->submit(cmd) && ok;
        }
    }
    device_->release(transfer); // freed once the copy finished
    return ok;
}

// ---- Pipelines ------------------------------------------------------------------------------------------------

gpu::GraphicsPipeline* GpuSink::find_pipeline(const PipelineKey& key) const {
    uint32_t i = hash_key(key);
    for (uint32_t probe = 0; probe < pipeline_slots; ++probe, ++i) {
        const PipelineSlot& slot = pipelines_[i & (pipeline_slots - 1)];
        if (!slot.used.load(std::memory_order_acquire))
            return nullptr;
        if (slot.key == key)
            return slot.pipeline;
    }
    return nullptr;
}

void GpuSink::claim_pipeline(const PipelineKey& key) {
    uint32_t i = hash_key(key);
    for (uint32_t probe = 0; probe < pipeline_slots; ++probe, ++i) {
        const uint32_t index = i & (pipeline_slots - 1);
        PipelineSlot& slot = pipelines_[index];
        if (!slot.claimed) {
            slot.key = key;
            slot.claimed = true;
            (void)claimed_.push_back(index); // reserved for every slot
            return;
        }
        if (slot.key == key)
            return;
    }
    if (!table_full_logged_) {
        table_full_logged_ = true;
        SL_WARN("render", "the GPU sink holds %u pipelines: draws needing another are skipped", pipeline_slots);
    }
}

uint32_t GpuSink::make_claimed() {
    const auto make = [this](size_t begin, size_t end) {
        for (size_t i = begin; i < end; ++i) {
            PipelineSlot& slot = pipelines_[claimed_[i]];
            slot.pipeline = create_pipeline(slot.key);
        }
    };
    if (claimed_.size() == 1)
        make(0, 1);
    else
        jobs_.parallel_for(claimed_.size(), 1, make);
    uint32_t made = 0;
    for (uint32_t index : claimed_) {
        made += pipelines_[index].pipeline != nullptr;
        pipelines_[index].used.store(true, std::memory_order_release);
    }
    claimed_.clear();
    made_.fetch_add(made, std::memory_order_relaxed);
    return made;
}

void GpuSink::warm_pipelines() {
    if (list_path_.empty())
        return;
    ByteBuffer records;
    const sl_result result = read_pipeline_list(list_path_.c_str(), list_header, pipeline_slots, records);
    if (result != SL_OK) {
        // A missing list is the first start; another is rewritten at shutdown.
        list_stale_ = result != SL_ERROR_NOT_FOUND;
        if (list_stale_)
            SL_INFO("render", "the pipeline list %s is damaged or of another version: it is rebuilt",
                    list_path_.c_str());
        return;
    }
    const uint32_t count = static_cast<uint32_t>(records.size() / list_header.record_size);
    for (uint32_t r = 0; r < count; ++r) {
        PipelineKey key;
        if (decode_key(records.data() + size_t{r} * list_header.record_size, key))
            claim_pipeline(key);
    }
    const uint32_t made = make_claimed();
    warmed_.store(made, std::memory_order_relaxed);
    list_stale_ = made != count;
    SL_INFO("render", "the GPU sink made %u pipelines from its list of %u", made, count);
}

void GpuSink::save_pipelines() {
    if (list_path_.empty() || !list_stale_)
        return;
    uint8_t records[pipeline_slots * 12];
    uint32_t count = 0;
    for (const PipelineSlot& slot : pipelines_)
        if (slot.claimed && slot.pipeline)
            encode_key(slot.key, records + size_t{count++} * list_header.record_size);
    const sl_result result = write_pipeline_list(list_path_.c_str(), list_header, records, count);
    if (result != SL_OK)
        SL_WARN("render", "the pipeline list %s could not be written (%s): the next start makes pipelines as they "
                "are needed", list_path_.c_str(), sl_result_string(result));
}

gpu::GraphicsPipeline* GpuSink::create_pipeline(const PipelineKey& key) const {
    const bool colored = key.color_format != no_color;
    const bool points = key.primitive == SL_PRIMITIVE_POINTS;
    gpu::GraphicsPipelineDesc d{};
    d.vertex =
        shaders_[points ? (colored ? vs_mesh_color_points : vs_mesh_points) : (colored ? vs_mesh_color : vs_mesh)];
    d.fragment = shaders_[fs_mesh];
    d.vertex_layout.buffers[0].stride = key.stride;
    d.vertex_layout.buffer_count = 1;
    d.vertex_layout.attributes[0] = {0, 0, vertex_format(key.position_format), key.position_offset};
    d.vertex_layout.attribute_count = 1;
    if (colored)
        d.vertex_layout.attributes[d.vertex_layout.attribute_count++] = {1, 0, vertex_format(key.color_format),
                                                                         key.color_offset};
    d.primitive = primitive(key.primitive);
    d.rasterizer.cull = cull_mode(key.cull);
    d.rasterizer.front_face = gpu::FrontFace::counter_clockwise;
    // Without its test a draw still writes depth unless told not to, so the test stays on and always passes.
    d.depth_stencil.depth_test = true;
    d.depth_stencil.depth_write = !(key.depth & SL_MATERIAL_NO_DEPTH_WRITE);
    d.depth_stencil.depth_compare =
        key.depth & SL_MATERIAL_NO_DEPTH_TEST ? gpu::CompareOp::always : gpu::CompareOp::less_equal;
    d.color_targets[0] = color_target(key.blend);
    d.color_target_count = 1;
    d.depth_format = depth_format_;
    d.debug_name = "mesh";
    gpu::GraphicsPipeline* pipeline = device_->create_pipeline(d);
    if (!pipeline)
        SL_WARN("render", "the GPU sink could not create a pipeline: its draws are skipped");
    return pipeline;
}

gpu::GraphicsPipeline* GpuSink::create_clear_pipeline(ClearKind kind) {
    gpu::GraphicsPipelineDesc d{};
    d.vertex = shaders_[vs_clear];
    d.fragment = shaders_[fs_solid_color];
    d.rasterizer.cull = gpu::CullMode::none;
    d.depth_stencil.depth_test = kind != clear_color;
    d.depth_stencil.depth_write = kind != clear_color;
    d.depth_stencil.depth_compare = gpu::CompareOp::always;
    d.color_targets[0] = color_target(SL_BLEND_OPAQUE);
    if (kind == clear_depth)
        d.color_targets[0].write_mask = gpu::write_none;
    d.color_target_count = 1;
    d.depth_format = depth_format_;
    d.debug_name = "view clear";
    return device_->create_pipeline(d);
}

// ---- Frames ---------------------------------------------------------------------------------------------------

void GpuSink::submitted(Frame& frame, const Resources& resources) {
    checks_.submitted(frame, resources);
    // Every pipeline the frame needs exists before the presenter can see it, the new ones made together. Draws in
    // a row mostly share one.
    PipelineKey last;
    bool have_last = false;
    for (uint32_t i = 0; i < frame.draw_count; ++i) {
        if (!frame.draw_ok[i])
            continue;
        const sl_draw_desc& d = frame.draws[i].desc;
        const MeshMirror& mesh = meshes_[handle_index(d.mesh.id)];
        if (!mesh.vertices)
            continue;
        const PipelineKey key = draw_key(mesh, materials_[handle_index(d.material.id)]);
        if (have_last && key == last)
            continue;
        claim_pipeline(key);
        last = key;
        have_last = true;
    }
    if (!claimed_.empty() && make_claimed() != 0)
        list_stale_ = true;
}

bool GpuSink::clear_target() {
    gpu::CommandBuffer* cmd = device_->acquire_command_buffer();
    if (!cmd)
        return false;
    gpu::RenderPassDesc pass{};
    pass.color[0].texture = color_;
    pass.color[0].load = gpu::LoadOp::clear;
    pass.color[0].store = gpu::StoreOp::store;
    pass.color[0].clear = {0.0f, 0.0f, 0.0f, 1.0f};
    pass.color_count = 1;
    pass.depth.texture = depth_;
    pass.depth.load = gpu::LoadOp::clear;
    pass.depth.store = gpu::StoreOp::store;
    pass.depth.stencil_load = gpu::LoadOp::dont_care;
    pass.depth.stencil_store = gpu::StoreOp::dont_care;
    pass.depth.clear_depth = 1.0f;
    gpu::RenderPass* rp = device_->begin_render_pass(cmd, pass);
    if (!rp) {
        device_->cancel(cmd);
        return false;
    }
    device_->end_render_pass(rp);
    return device_->submit(cmd);
}

void GpuSink::present(const sl_resolved_frame& frame, const Frame& current) {
    gpu::CommandBuffer* cmd = device_->acquire_command_buffer();
    gpu::RenderPass* pass = nullptr;
    if (cmd) {
        // Each present starts from black and far depth, so what it shows depends on the resolved frame alone.
        // Cycling lets the GPU keep reading the last frame while this one is drawn.
        gpu::RenderPassDesc desc{};
        desc.color[0] = {color_,  0,   0, gpu::LoadOp::clear, gpu::StoreOp::store, {0.0f, 0.0f, 0.0f, 1.0f},
                         nullptr, true};
        desc.color_count = 1;
        desc.depth = {depth_,
                      gpu::LoadOp::clear,
                      gpu::StoreOp::dont_care,
                      gpu::LoadOp::dont_care,
                      gpu::StoreOp::dont_care,
                      1.0f,
                      0,
                      true};
        pass = device_->begin_render_pass(cmd, desc);
        if (!pass)
            device_->cancel(cmd);
    }
    if (!pass) {
        if (!present_failed_logged_)
            SL_ERROR("render", "the GPU sink could not begin a frame: frames are not drawn");
        present_failed_logged_ = true;
        return;
    }

    const float full_w = static_cast<float>(width_), full_h = static_cast<float>(height_);
    for (uint32_t v = 0; v < frame.view_count; ++v) {
        const sl_view_desc& view = frame.views[v];
        const sl_viewport& in = view.viewport;
        if (view.target != SL_TARGET_MAIN ||
            !(std::isfinite(in.x) && std::isfinite(in.y) && std::isfinite(in.width) && std::isfinite(in.height) &&
              std::isfinite(in.min_depth) && std::isfinite(in.max_depth) && in.width >= 0.0f && in.height >= 0.0f))
            continue; // reported at submit
        gpu::Viewport vp{0.0f, 0.0f, full_w, full_h, 0.0f, 1.0f};
        if (in.width > 0.0f && in.height > 0.0f)
            vp = {in.x, in.y, in.width, in.height, 0.0f, 1.0f};
        if (in.min_depth != 0.0f || in.max_depth != 0.0f) {
            vp.min_depth = std::clamp(in.min_depth, 0.0f, 1.0f);
            vp.max_depth = std::clamp(in.max_depth, 0.0f, 1.0f);
        }
        gpu::Rect scissor{0, 0, static_cast<int32_t>(width_), static_cast<int32_t>(height_)};
        if (view.scissor.width > 0) {
            const int64_t x0 = std::clamp<int64_t>(view.scissor.x, 0, width_);
            const int64_t y0 = std::clamp<int64_t>(view.scissor.y, 0, height_);
            const int64_t x1 = std::clamp<int64_t>(int64_t{view.scissor.x} + view.scissor.width, x0, width_);
            const int64_t y1 = std::clamp<int64_t>(int64_t{view.scissor.y} + view.scissor.height, y0, height_);
            scissor = {static_cast<int32_t>(x0), static_cast<int32_t>(y0), static_cast<int32_t>(x1 - x0),
                       static_cast<int32_t>(y1 - y0)};
        }
        device_->set_scissor(pass, scissor);

        // The view's clear covers its viewport and scissor, at the clear depth itself: the viewport's depth range
        // does not apply to it.
        const uint32_t clears = view.flags & (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH);
        if (clears) {
            device_->bind_pipeline(pass, clear_pipelines_[clears == SL_VIEW_CLEAR_COLOR   ? clear_color
                                                          : clears == SL_VIEW_CLEAR_DEPTH ? clear_depth
                                                                                          : clear_both]);
            device_->set_viewport(pass, {vp.x, vp.y, vp.width, vp.height, 0.0f, 1.0f});
            const float depth = std::isnan(view.clear_depth) ? 1.0f : std::clamp(view.clear_depth, 0.0f, 1.0f);
            const float vs[4] = {depth, 0.0f, 0.0f, 0.0f};
            const float fs[4] = {view.clear_color.x, view.clear_color.y, view.clear_color.z, view.clear_color.w};
            device_->push_uniforms(cmd, gpu::ShaderStage::vertex, 0, vs, sizeof vs);
            device_->push_uniforms(cmd, gpu::ShaderStage::fragment, 0, fs, sizeof fs);
            device_->draw(pass, 3, 1, 0, 0);
        }
        device_->set_viewport(pass, vp);

        const Mat44 clip_from_world = Mat44(view.camera.projection) * Mat34(view.camera.view);
        gpu::GraphicsPipeline* bound = nullptr;
        const MeshMirror* bound_mesh = nullptr;
        for (uint32_t i = 0; i < frame.draw_count; ++i) {
            if (frame.draws[i].view.id != v + 1 || !current.draw_ok[i])
                continue;
            const sl_draw_desc& d = frame.draws[i].desc;
            const MeshMirror& mesh = meshes_[handle_index(d.mesh.id)];
            const MaterialMirror& material = materials_[handle_index(d.material.id)];
            if (!mesh.vertices)
                continue;
            gpu::GraphicsPipeline* pipeline = find_pipeline(draw_key(mesh, material));
            if (!pipeline)
                continue;
            if (pipeline != bound) {
                device_->bind_pipeline(pass, pipeline);
                bound = pipeline;
            }
            Mat34 world;
            if (d.xform_count && d.xforms[0].id && d.xforms[0].id <= frame.xform_count)
                world = frame.xforms[d.xforms[0].id - 1];
            float vs[16];
            store_columns(clip_from_world * world, vs);
            const DrawUniforms fs{{d.color.x, d.color.y, d.color.z, d.color.w}, material.alpha_cutoff, {}};
            device_->push_uniforms(cmd, gpu::ShaderStage::vertex, 0, vs, sizeof vs);
            device_->push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &fs, sizeof fs);
            if (&mesh != bound_mesh) {
                const gpu::BufferBinding binding{mesh.vertices, 0};
                device_->bind_vertex_buffers(pass, 0, &binding, 1);
                if (mesh.indices)
                    device_->bind_index_buffer(pass, {mesh.indices, 0}, mesh.index_size);
                bound_mesh = &mesh;
            }
            const uint32_t first = d.range.first;
            const uint32_t count = d.range.count ? d.range.count : mesh.elements - first; // checked at submit
            if (mesh.indices)
                device_->draw_indexed(pass, count, 1, first, 0, 0);
            else
                device_->draw(pass, count, 1, first, 0);
        }
    }
    device_->end_render_pass(pass);
    if (!device_->submit(cmd) && !present_failed_logged_) {
        SL_ERROR("render", "the GPU sink could not submit a frame");
        present_failed_logged_ = true;
    }
}

sl_result GpuSink::read_pixels(void* out, uint32_t row_bytes) {
    if (row_bytes != 0 && row_bytes < width_ * 4)
        return SL_ERROR_INVALID_ARGUMENT;
    gpu::TextureRegion region{};
    region.texture = color_;
    region.width = width_;
    region.height = height_;
    const sl_result result = gpu::read_texture(*device_, region, out, row_bytes);
    return result == SL_OK || result == SL_ERROR_INVALID_ARGUMENT ? result : SL_ERROR_IO;
}

} // namespace

sl_result create_gpu_sink(const sl_render_desc& desc, uint32_t max_meshes, uint32_t max_materials, bool hash,
                          RenderSink** out) {
    GpuSink* sink = mem_new<GpuSink>(hash);
    if (!sink)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result result = sink->init(desc, max_meshes, max_materials);
    if (result != SL_OK) {
        sink->destroy();
        return result;
    }
    *out = sink;
    return SL_OK;
}

} // namespace sonar::render
