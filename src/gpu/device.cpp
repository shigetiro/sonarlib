// SPDX-License-Identifier: GPL-3.0-or-later
// The device's checks, shared by every backend, and the synchronous readbacks.
#include "backend.hpp"

#include <sonar/log.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstring>

namespace sonar::gpu {
namespace {

constexpr const char* log_module = "gpu";

bool reject(const char* call, const char* debug_name, const char* reason) {
    SL_ERROR(log_module, "%s%s%s: %s", call, debug_name ? " " : "", debug_name ? debug_name : "", reason);
    return false;
}

// reject() for the calls that return an object.
std::nullptr_t refuse(const char* call, const char* debug_name, const char* reason) {
    reject(call, debug_name, reason);
    return nullptr;
}

template <class E>
bool valid(E value, E last) {
    return static_cast<uint32_t>(value) <= static_cast<uint32_t>(last);
}

bool valid_samples(uint32_t samples) { return samples == 1 || samples == 2 || samples == 4 || samples == 8; }

bool color_format(Format format) {
    const FormatInfo info = format_info(format);
    return info.block_bytes && !info.depth;
}

uint32_t extent(uint32_t size, uint32_t level) { return level < 32 ? std::max<uint32_t>(1u, size >> level) : 1u; }

// Layers of a texture as a region addresses them: 1 for a 3D texture, whose planes are its depth.
uint32_t layers(const TextureDesc& desc) { return desc.type == TextureType::tex3d ? 1 : desc.depth_or_layers; }

// The bytes a texture transfer spans: whole block rows apart by row_texels, whole layers apart by layer_rows, with
// the last row only as wide as the region.
uint64_t transfer_span(Format format, const TextureRegion& region, uint32_t row_texels, uint32_t layer_rows) {
    const FormatInfo info = format_info(format);
    const uint64_t row = format_bytes(format, row_texels, 1);
    const uint64_t layer = row * ((uint64_t{layer_rows} + info.block_size - 1) / info.block_size);
    const uint64_t rows = (uint64_t{region.height} + info.block_size - 1) / info.block_size;
    return (region.depth - 1) * layer + (rows - 1) * row + format_bytes(format, region.width, 1);
}

// The shader_* bit of a blob format.
uint32_t shader_format_bit(sl_shader_blob_format format) {
    switch (format) {
    case SL_SHADER_BLOB_SPIRV: return shader_spirv;
    case SL_SHADER_BLOB_DXIL: return shader_dxil;
    case SL_SHADER_BLOB_MSL: return shader_msl;
    case SL_SHADER_BLOB_GLSL: return shader_glsl;
    case SL_SHADER_BLOB_ESSL: return shader_essl;
    default: return 0;
    }
}

// A geometry's shape: its offsets, stride and counts. Null when sound.
const char* geometry_fault(const TriangleGeometry& g) {
    if (g.vertex_offset % 4 != 0 || g.vertex_stride < 12 || g.vertex_stride % 4 != 0)
        return "misaligned positions";
    if (!valid(g.index_size, IndexSize::u32))
        return "bad index size";
    if (g.indices && g.index_offset % (g.index_size == IndexSize::u16 ? 2 : 4) != 0)
        return "misaligned indices";
    if (g.triangle_count == 0 || g.vertex_count < 3)
        return "no triangles";
    if (!g.indices && uint64_t{g.triangle_count} * 3 > g.vertex_count)
        return "more triangles than positions";
    return nullptr;
}

} // namespace

// ---- Resources ------------------------------------------------------------------------------------------------------

Buffer* Device::create_buffer(const BufferDesc& desc) {
    constexpr uint32_t known = buffer_vertex | buffer_index | buffer_indirect | buffer_graphics_storage |
                               buffer_compute_read | buffer_compute_write | buffer_ray_input;
    if (desc.usage == 0 || (desc.usage & ~known))
        return refuse("create_buffer", desc.debug_name, "bad usage");
    if ((desc.usage & buffer_ray_input) && !caps_.ray_queries)
        return refuse("create_buffer", desc.debug_name, "the device has no ray queries");
    if ((desc.usage & (buffer_compute_read | buffer_compute_write)) && !caps_.compute)
        return refuse("create_buffer", desc.debug_name, "the device has no compute");
    if (desc.size == 0)
        return refuse("create_buffer", desc.debug_name, "zero size");
    return counted(do_create_buffer(desc));
}

TransferBuffer* Device::create_transfer_buffer(const TransferBufferDesc& desc) {
    if (!valid(desc.usage, TransferUsage::download))
        return refuse("create_transfer_buffer", desc.debug_name, "bad usage");
    if (desc.size == 0)
        return refuse("create_transfer_buffer", desc.debug_name, "zero size");
    return counted(do_create_transfer_buffer(desc));
}

Texture* Device::create_texture(const TextureDesc& in) {
    constexpr const char* call = "create_texture";
    TextureDesc desc = in;
    desc.depth_or_layers = std::max<uint32_t>(desc.depth_or_layers, 1u);
    desc.mip_levels = std::max<uint32_t>(desc.mip_levels, 1u);
    desc.samples = std::max<uint32_t>(desc.samples, 1u);
    const FormatInfo info = format_info(desc.format);
    constexpr uint32_t known = texture_sampler | texture_color_target | texture_depth_target;
    if (!valid(desc.type, TextureType::tex3d))
        return refuse(call, desc.debug_name, "bad type");
    if (desc.format == Format::invalid || !info.block_bytes)
        return refuse(call, desc.debug_name, "bad format");
    if (desc.usage == 0 || (desc.usage & ~known))
        return refuse(call, desc.debug_name, "bad usage");
    if ((desc.usage & texture_color_target) && (desc.usage & texture_depth_target))
        return refuse(call, desc.debug_name, "both a color and a depth target");
    if ((desc.usage & texture_depth_target) && !info.depth)
        return refuse(call, desc.debug_name, "a depth target needs a depth format");
    if ((desc.usage & texture_color_target) && (info.depth || info.block_size != 1))
        return refuse(call, desc.debug_name, "a color target needs an uncompressed color format");
    if (info.depth && !(desc.usage & texture_depth_target))
        return refuse(call, desc.debug_name, "a depth format needs depth target usage");
    if (desc.width == 0 || desc.height == 0)
        return refuse(call, desc.debug_name, "zero size");
    if (desc.type == TextureType::tex2d && desc.depth_or_layers != 1)
        return refuse(call, desc.debug_name, "a 2D texture has one layer");
    if (desc.type == TextureType::cube && (desc.depth_or_layers != 6 || desc.width != desc.height))
        return refuse(call, desc.debug_name, "a cube has 6 square layers");
    if (info.depth && desc.depth_or_layers > 255)
        return refuse(call, desc.debug_name, "a depth target has at most 255 layers");
    if (desc.type == TextureType::tex3d && (info.depth || info.block_size != 1))
        return refuse(call, desc.debug_name, "a 3D texture needs an uncompressed color format");
    const uint32_t largest =
        std::max({desc.width, desc.height, desc.type == TextureType::tex3d ? desc.depth_or_layers : 1u});
    if (desc.mip_levels > static_cast<uint32_t>(std::bit_width(largest)))
        return refuse(call, desc.debug_name, "more mip levels than the size has");
    if (!valid_samples(desc.samples))
        return refuse(call, desc.debug_name, "bad sample count");
    if (desc.samples > 1 && (desc.type != TextureType::tex2d || desc.mip_levels != 1 ||
                             !(desc.usage & (texture_color_target | texture_depth_target))))
        return refuse(call, desc.debug_name, "multisampling needs a 2D target with one level");
    if (!supports_format(desc.format, desc.type, desc.usage))
        return refuse(call, desc.debug_name, "the device does not support the format for this usage");
    return counted(do_create_texture(desc));
}

Sampler* Device::create_sampler(const SamplerDesc& desc) {
    constexpr const char* call = "create_sampler";
    if (!valid(desc.min_filter, Filter::linear) || !valid(desc.mag_filter, Filter::linear) ||
        !valid(desc.mipmap_mode, MipmapMode::linear) || !valid(desc.address_u, AddressMode::clamp_to_edge) ||
        !valid(desc.address_v, AddressMode::clamp_to_edge) || !valid(desc.address_w, AddressMode::clamp_to_edge) ||
        !valid(desc.compare_op, CompareOp::always))
        return refuse(call, desc.debug_name, "bad enum");
    if (!(desc.min_lod >= 0) || !(desc.max_lod >= 0) || (desc.max_lod != 0 && desc.max_lod < desc.min_lod))
        return refuse(call, desc.debug_name, "bad LOD range");
    if (!(desc.max_anisotropy >= 0 && desc.max_anisotropy <= 16))
        return refuse(call, desc.debug_name, "max_anisotropy outside 0 to 16");
    if (!(desc.lod_bias >= -16 && desc.lod_bias <= 16))
        return refuse(call, desc.debug_name, "lod_bias outside -16 to 16");
    return counted(do_create_sampler(desc));
}

Shader* Device::create_shader(const ShaderDesc& desc) {
    constexpr const char* call = "create_shader";
    if (!valid(desc.stage, ShaderStage::fragment))
        return refuse(call, desc.debug_name, "bad stage");
    const bool takes = (desc.format & caps_.shader_formats) != 0 || (caps_.shader_cross && desc.format == shader_spirv);
    if (!std::has_single_bit(desc.format) || !takes)
        return refuse(call, desc.debug_name, "a shader format the device does not take");
    if (!desc.code || desc.code_size == 0)
        return refuse(call, desc.debug_name, "no code");
    if (desc.uniform_buffers > max_uniform_slots || desc.samplers > max_sampler_bindings ||
        desc.acceleration_structures > max_acceleration_bindings)
        return refuse(call, desc.debug_name, "too many bindings");
    if (desc.acceleration_structures && (desc.stage != ShaderStage::fragment || !caps_.ray_queries))
        return refuse(call, desc.debug_name, "acceleration structures need ray queries and a fragment shader");
    return counted(do_create_shader(desc));
}

GraphicsPipeline* Device::create_pipeline(const GraphicsPipelineDesc& desc) {
    constexpr const char* call = "create_pipeline";
    const char* name = desc.debug_name;
    if (!desc.vertex || shader_stage(desc.vertex) != ShaderStage::vertex)
        return refuse(call, name, "no vertex shader");
    if (!desc.fragment || shader_stage(desc.fragment) != ShaderStage::fragment)
        return refuse(call, name, "no fragment shader");
    const VertexLayout& layout = desc.vertex_layout;
    if (layout.buffer_count > max_vertex_buffers || layout.attribute_count > max_vertex_attributes)
        return refuse(call, name, "too many vertex buffers or attributes");
    for (uint32_t i = 0; i < layout.attribute_count; ++i) {
        const VertexAttribute& a = layout.attributes[i];
        if (a.buffer >= layout.buffer_count || a.format == VertexFormat::invalid ||
            !valid(a.format, VertexFormat::ubyte4) || a.location >= max_vertex_attributes)
            return refuse(call, name, "bad vertex attribute");
    }
    const RasterizerState& r = desc.rasterizer;
    if (!valid(desc.primitive, Primitive::point_list) || !valid(r.fill, FillMode::line) ||
        !valid(r.cull, CullMode::back) || !valid(r.front_face, FrontFace::clockwise))
        return refuse(call, name, "bad enum");
    if (r.depth_clamp && !caps_.depth_clamp)
        return refuse(call, name, "the device has no depth clamp");
    if (!valid_samples(std::max<uint32_t>(desc.samples, 1u)))
        return refuse(call, name, "bad sample count");
    const DepthStencilState& ds = desc.depth_stencil;
    const StencilFace* faces[] = {&ds.front, &ds.back};
    if (!valid(ds.depth_compare, CompareOp::always))
        return refuse(call, name, "bad enum");
    for (const StencilFace* f : faces)
        if (!valid(f->fail, StencilOp::decrement_wrap) || !valid(f->pass, StencilOp::decrement_wrap) ||
            !valid(f->depth_fail, StencilOp::decrement_wrap) || !valid(f->compare, CompareOp::always))
            return refuse(call, name, "bad enum");
    if (desc.color_target_count > max_color_targets)
        return refuse(call, name, "too many color targets");
    if (desc.color_target_count == 0 && desc.depth_format == Format::invalid)
        return refuse(call, name, "no targets");
    for (uint32_t i = 0; i < desc.color_target_count; ++i) {
        const ColorTarget& t = desc.color_targets[i];
        if (!color_format(t.format) || format_info(t.format).block_size != 1)
            return refuse(call, name, "a color target needs an uncompressed color format");
        if (!valid(t.src_color, BlendFactor::src_alpha_saturate) ||
            !valid(t.dst_color, BlendFactor::src_alpha_saturate) || !valid(t.color_op, BlendOp::max) ||
            !valid(t.src_alpha, BlendFactor::src_alpha_saturate) ||
            !valid(t.dst_alpha, BlendFactor::src_alpha_saturate) || !valid(t.alpha_op, BlendOp::max) ||
            t.write_mask > (write_r | write_g | write_b | write_a | write_none))
            return refuse(call, name, "bad blend state");
    }
    if (desc.depth_format != Format::invalid && !format_info(desc.depth_format).depth)
        return refuse(call, name, "depth_format is not a depth format");
    if ((ds.depth_test || ds.stencil_test) && desc.depth_format == Format::invalid)
        return refuse(call, name, "depth or stencil test without a depth target");
    if (ds.stencil_test && !format_info(desc.depth_format).stencil)
        return refuse(call, name, "stencil test without a stencil format");
    return counted_pipeline(do_create_pipeline(desc));
}

ComputePipeline* Device::create_compute_pipeline(const ComputePipelineDesc& desc) {
    constexpr const char* call = "create_compute_pipeline";
    const char* name = desc.debug_name;
    if (!caps_.compute)
        return refuse(call, name, "the device has no compute");
    const bool takes = (desc.format & caps_.shader_formats) != 0 || (caps_.shader_cross && desc.format == shader_spirv);
    if (!std::has_single_bit(desc.format) || !takes)
        return refuse(call, name, "a shader format the device does not take");
    if (!desc.code || desc.code_size == 0)
        return refuse(call, name, "no code");
    if (desc.uniform_buffers > max_uniform_slots || desc.samplers > max_sampler_bindings ||
        desc.write_storage_buffers > max_compute_write_buffers ||
        desc.acceleration_structures > max_acceleration_bindings)
        return refuse(call, name, "too many bindings");
    if (desc.acceleration_structures && !caps_.ray_queries)
        return refuse(call, name, "the device has no ray queries");
    if (desc.threads_x == 0 || desc.threads_y == 0 || desc.threads_z == 0)
        return refuse(call, name, "no threads");
    return counted_pipeline(do_create_compute_pipeline(desc));
}

void Device::release(Buffer* buffer) {
    if (!buffer)
        return;
    do_release(buffer);
    count_released();
}

void Device::release(TransferBuffer* transfer) {
    if (!transfer)
        return;
    do_release(transfer);
    count_released();
}

void Device::release(Texture* texture) {
    if (!texture)
        return;
    if (is_swapchain(texture)) {
        SL_WARN(log_module, "release: a swapchain texture belongs to its window");
        return;
    }
    do_release(texture);
    count_released();
}

void Device::release(Sampler* sampler) {
    if (!sampler)
        return;
    do_release(sampler);
    count_released();
}

void Device::release(Shader* shader) {
    if (!shader)
        return;
    do_release(shader);
    count_released();
}

void Device::release(GraphicsPipeline* pipeline) {
    if (!pipeline)
        return;
    do_release(pipeline);
    count_released();
}

void Device::release(ComputePipeline* pipeline) {
    if (!pipeline)
        return;
    do_release(pipeline);
    count_released();
}

AccelerationStructure* Device::create_acceleration_structure(const AccelerationStructureDesc& desc) {
    constexpr const char* call = "create_acceleration_structure";
    const char* name = desc.debug_name;
    if (!caps_.ray_queries)
        return refuse(call, name, "the device has no ray queries");
    if (!valid(desc.level, AccelerationLevel::top) || (desc.flags & ~(accel_allow_refit | accel_fast_build)))
        return refuse(call, name, "bad level or flags");
    if (desc.level == AccelerationLevel::bottom) {
        if (!desc.geometries || desc.geometry_count == 0 || desc.geometry_count > max_acceleration_geometries)
            return refuse(call, name, "a bottom level needs 1 to max_acceleration_geometries geometries");
        for (uint32_t i = 0; i < desc.geometry_count; ++i)
            if (const char* fault = geometry_fault(desc.geometries[i]))
                return refuse(call, name, fault);
    } else if (desc.max_instances == 0) {
        return refuse(call, name, "a top level needs max_instances");
    }
    return counted(do_create_acceleration_structure(desc));
}

void Device::release(AccelerationStructure* structure) {
    if (!structure)
        return;
    do_release(structure);
    count_released();
}

bool Device::build_acceleration_structures(CommandBuffer* cmd, const AccelerationBuild* builds, uint32_t count) {
    constexpr const char* call = "build_acceleration_structures";
    if (!caps_.ray_queries)
        return reject(call, nullptr, "the device has no ray queries");
    if (!cmd || (count && !builds))
        return reject(call, nullptr, "no command buffer or builds");
    for (uint32_t b = 0; b < count; ++b) {
        const AccelerationBuild& build = builds[b];
        if (!build.structure)
            return reject(call, nullptr, "a build needs a structure");
        if (build.instance_count && !build.instances)
            return reject(call, nullptr, "no instances");
        for (uint32_t i = 0; i < build.instance_count; ++i)
            if (!build.instances[i].bottom)
                return reject(call, nullptr, "an instance needs a bottom level");
        if (build.geometry_count > max_acceleration_geometries || (build.geometry_count && !build.geometries))
            return reject(call, nullptr, "bad geometries");
        for (uint32_t g = 0; g < build.geometry_count; ++g) {
            const TriangleGeometry& geometry = build.geometries[g];
            if (const char* fault = geometry_fault(geometry))
                return reject(call, nullptr, fault);
            if (!geometry.vertices || !(buffer_desc(geometry.vertices).usage & buffer_ray_input) ||
                (geometry.indices && !(buffer_desc(geometry.indices).usage & buffer_ray_input)))
                return reject(call, nullptr, "inputs need buffers made with buffer_ray_input");
            const uint64_t positions =
                geometry.vertex_offset + (uint64_t{geometry.vertex_count} - 1) * geometry.vertex_stride + 12;
            if (positions > buffer_desc(geometry.vertices).size)
                return reject(call, nullptr, "positions past their buffer");
            if (geometry.indices && geometry.index_offset + uint64_t{geometry.triangle_count} * 3 *
                                                                (geometry.index_size == IndexSize::u16 ? 2 : 4) >
                                        buffer_desc(geometry.indices).size)
                return reject(call, nullptr, "indices past their buffer");
        }
    }
    return count == 0 || do_build_acceleration_structures(cmd, builds, count);
}

void Device::release(Fence* fence) {
    if (!fence)
        return;
    do_release(fence);
    count_released();
}

// ---- Passes ---------------------------------------------------------------------------------------------------------

RenderPass* Device::begin_render_pass(CommandBuffer* cmd, const RenderPassDesc& desc) {
    constexpr const char* call = "begin_render_pass";
    if (!cmd)
        return refuse(call, nullptr, "no command buffer");
    if (desc.color_count > max_color_targets)
        return refuse(call, nullptr, "too many color targets");
    if (desc.color_count == 0 && !desc.depth.texture)
        return refuse(call, nullptr, "no attachments");
    uint32_t width = 0, height = 0, samples = 0;
    // Every attachment has the same size and sample count.
    auto same = [&](uint32_t w, uint32_t h, uint32_t s) {
        if (samples == 0) {
            width = w, height = h, samples = s;
            return true;
        }
        return w == width && h == height && s == samples;
    };
    for (uint32_t i = 0; i < desc.color_count; ++i) {
        const ColorAttachment& a = desc.color[i];
        if (!a.texture)
            return refuse(call, nullptr, "a color attachment without a texture");
        const TextureDesc& t = texture_desc(a.texture);
        if (!(t.usage & texture_color_target))
            return refuse(call, nullptr, "a color attachment without color target usage");
        const uint32_t planes = t.type == TextureType::tex3d ? extent(t.depth_or_layers, a.mip_level) : layers(t);
        if (a.mip_level >= t.mip_levels || a.layer >= planes)
            return refuse(call, nullptr, "a color attachment's level or layer is outside its texture");
        if (!valid(a.load, LoadOp::dont_care) || !valid(a.store, StoreOp::resolve_and_store))
            return refuse(call, nullptr, "bad load or store op");
        if (a.cycle && a.load == LoadOp::load)
            return refuse(call, nullptr, "cycling a color attachment that loads");
        const bool resolves = a.store == StoreOp::resolve || a.store == StoreOp::resolve_and_store;
        if (a.cycle_resolve && !resolves)
            return refuse(call, nullptr, "cycling a resolve texture without a resolve");
        if (resolves) {
            if (!a.resolve || t.samples == 1)
                return refuse(call, nullptr, "a resolve needs a multisampled texture and a resolve texture");
            const TextureDesc& r = texture_desc(a.resolve);
            if (r.samples != 1 || r.format != t.format || !(r.usage & texture_color_target) || r.width != t.width ||
                r.height != t.height || r.type != TextureType::tex2d)
                return refuse(call, nullptr, "the resolve texture does not match");
        }
        if (!same(extent(t.width, a.mip_level), extent(t.height, a.mip_level), t.samples))
            return refuse(call, nullptr, "attachments differ in size or samples");
    }
    if (const DepthAttachment& d = desc.depth; d.texture) {
        const TextureDesc& t = texture_desc(d.texture);
        if (!(t.usage & texture_depth_target))
            return refuse(call, nullptr, "the depth attachment has no depth target usage");
        if (!valid(d.load, LoadOp::dont_care) || !valid(d.store, StoreOp::dont_care) ||
            !valid(d.stencil_load, LoadOp::dont_care) || !valid(d.stencil_store, StoreOp::dont_care))
            return refuse(call, nullptr, "bad load or store op");
        if (!(d.clear_depth >= 0 && d.clear_depth <= 1))
            return refuse(call, nullptr, "clear_depth outside 0 to 1");
        if (d.layer >= layers(t))
            return refuse(call, nullptr, "the depth attachment's layer is outside its texture");
        if (!same(t.width, t.height, t.samples))
            return refuse(call, nullptr, "attachments differ in size or samples");
    }
    return do_begin_render_pass(cmd, desc);
}

ComputePass* Device::begin_compute_pass(CommandBuffer* cmd, const WriteBufferBinding* buffers, uint32_t count) {
    constexpr const char* call = "begin_compute_pass";
    if (!caps_.compute)
        return refuse(call, nullptr, "the device has no compute");
    if (count > max_compute_write_buffers || (count && !buffers))
        return refuse(call, nullptr, "bad write buffers");
    for (uint32_t i = 0; i < count; ++i)
        if (!buffers[i].buffer || !(buffer_desc(buffers[i].buffer).usage & buffer_compute_write))
            return refuse(call, nullptr, "a write buffer needs buffer_compute_write");
    return do_begin_compute_pass(cmd, buffers, count);
}

// A region of a texture, with depth 0 read as 1, inside its level and layer, on block boundaries.
static bool check_region(const Device& device, const char* call, const TextureRegion& in, TextureRegion& out) {
    if (!in.texture)
        return reject(call, nullptr, "no texture");
    out = in;
    out.depth = std::max<uint32_t>(in.depth, 1u);
    const TextureDesc& t = device.texture_desc(in.texture);
    if (in.mip_level >= t.mip_levels)
        return reject(call, nullptr, "mip level outside the texture");
    if (t.samples != 1)
        return reject(call, nullptr, "a multisampled texture");
    const uint32_t w = extent(t.width, in.mip_level), h = extent(t.height, in.mip_level);
    if (t.type == TextureType::tex3d) {
        if (in.layer != 0 || uint64_t{in.z} + out.depth > extent(t.depth_or_layers, in.mip_level))
            return reject(call, nullptr, "region outside the texture's depth");
    } else if (in.z != 0 || out.depth != 1 || in.layer >= layers(t)) {
        return reject(call, nullptr, "layer outside the texture");
    }
    if (in.width == 0 || in.height == 0)
        return reject(call, nullptr, "empty region");
    if (uint64_t{in.x} + in.width > w || uint64_t{in.y} + in.height > h)
        return reject(call, nullptr, "region outside the texture");
    const uint32_t block = format_info(t.format).block_size;
    if (block > 1 && (in.x % block || in.y % block || (in.width % block && in.x + in.width != w) ||
                      (in.height % block && in.y + in.height != h)))
        return reject(call, nullptr, "region off the format's blocks");
    return true;
}

static bool check_buffer(const Device& device, const char* call, const BufferRegion& region) {
    if (!region.buffer)
        return reject(call, nullptr, "no buffer");
    if (region.size == 0 || uint64_t{region.offset} + region.size > device.buffer_desc(region.buffer).size)
        return reject(call, nullptr, "region outside the buffer");
    return true;
}

static bool check_transfer(const Device& device, const char* call, TransferBuffer* transfer, TransferUsage usage,
                           uint64_t offset, uint64_t size) {
    if (!transfer)
        return reject(call, nullptr, "no transfer buffer");
    const TransferBufferDesc& desc = device.transfer_desc(transfer);
    if (desc.usage != usage)
        return reject(call, nullptr,
                      usage == TransferUsage::upload ? "not an upload transfer buffer"
                                                     : "not a download transfer buffer");
    if (offset + size > desc.size)
        return reject(call, nullptr, "region outside the transfer buffer");
    return true;
}

// A texture transfer's region and its data in the transfer buffer. Depth and stencil formats move only by copies
// and passes: their texel layouts in transfer buffers differ between drivers.
static bool check_texture_transfer(const Device& device, const char* call, const TextureRegion& region,
                                   const TextureTransfer& in, TransferUsage usage, TextureRegion& resolved,
                                   TextureTransfer& out) {
    if (!check_region(device, call, region, resolved))
        return false;
    const Format format = device.texture_desc(region.texture).format;
    if (format_info(format).depth)
        return reject(call, nullptr, "depth formats are not transferred");
    out = in;
    out.row_texels = in.row_texels ? in.row_texels : resolved.width;
    out.layer_rows = in.layer_rows ? in.layer_rows : resolved.height;
    if (out.row_texels < resolved.width || out.layer_rows < resolved.height)
        return reject(call, nullptr, "rows shorter than the region");
    return check_transfer(device, call, in.transfer, usage, in.offset,
                          transfer_span(format, resolved, out.row_texels, out.layer_rows));
}

bool Device::blit(CommandBuffer* cmd, const BlitDesc& desc) {
    constexpr const char* call = "blit";
    if (!cmd)
        return reject(call, nullptr, "no command buffer");
    BlitDesc resolved = desc;
    if (!check_region(*this, call, desc.source, resolved.source) ||
        !check_region(*this, call, desc.destination, resolved.destination))
        return false;
    if (resolved.source.depth != 1 || resolved.destination.depth != 1)
        return reject(call, nullptr, "a blit covers one plane");
    const TextureDesc& s = texture_desc(desc.source.texture);
    const TextureDesc& d = texture_desc(desc.destination.texture);
    if (!(s.usage & texture_sampler) || !color_format(s.format))
        return reject(call, nullptr, "the source needs sampler usage and a color format");
    if (format_info(s.format).block_size != 1 && !caps_.blit_compressed)
        return reject(call, nullptr, "this device's blit takes no block-compressed source");
    if (!(d.usage & texture_color_target))
        return reject(call, nullptr, "the destination needs color target usage");
    if (!valid(desc.filter, Filter::linear) || !valid(desc.load, LoadOp::dont_care))
        return reject(call, nullptr, "bad enum");
    do_blit(cmd, resolved);
    return true;
}

bool Device::generate_mipmaps(CommandBuffer* cmd, Texture* texture) {
    constexpr const char* call = "generate_mipmaps";
    if (!cmd || !texture)
        return reject(call, nullptr, "no command buffer or texture");
    const TextureDesc& t = texture_desc(texture);
    if (t.type != TextureType::tex2d || t.mip_levels < 2 || t.samples > 1)
        return reject(call, t.debug_name, "a 2D texture of one sample and more than one level");
    if ((t.usage & (texture_sampler | texture_color_target)) != (texture_sampler | texture_color_target) ||
        !color_format(t.format) || format_info(t.format).block_size != 1)
        return reject(call, t.debug_name, "it needs sampler and color target usage and an uncompressed color format");
    for (uint32_t level = 1; level < t.mip_levels; ++level) {
        BlitDesc desc{};
        desc.source = {texture, level - 1, 0, 0, 0, 0, extent(t.width, level - 1), extent(t.height, level - 1), 1};
        desc.destination = {texture, level, 0, 0, 0, 0, extent(t.width, level), extent(t.height, level), 1};
        desc.filter = Filter::linear;
        desc.load = LoadOp::dont_care;
        do_blit(cmd, desc);
    }
    return true;
}

bool Device::upload(CopyPass* pass, const TextureTransfer& source, const TextureRegion& destination, bool cycle) {
    TextureRegion region;
    TextureTransfer transfer;
    if (!pass)
        return reject("upload", nullptr, "no copy pass");
    if (!check_texture_transfer(*this, "upload", destination, source, TransferUsage::upload, region, transfer))
        return false;
    do_upload(pass, transfer, region, cycle);
    return true;
}

bool Device::upload(CopyPass* pass, TransferBuffer* source, uint32_t source_offset, const BufferRegion& destination,
                    bool cycle) {
    if (!pass)
        return reject("upload", nullptr, "no copy pass");
    if (!check_buffer(*this, "upload", destination) ||
        !check_transfer(*this, "upload", source, TransferUsage::upload, source_offset, destination.size))
        return false;
    do_upload(pass, source, source_offset, destination, cycle);
    return true;
}

bool Device::copy(CopyPass* pass, const TextureRegion& source, const TextureLocation& destination, bool cycle) {
    constexpr const char* call = "copy";
    if (!pass)
        return reject(call, nullptr, "no copy pass");
    TextureRegion from, to;
    if (!check_region(*this, call, source, from))
        return false;
    const TextureRegion target = {destination.texture, destination.mip_level, destination.layer,
                                  destination.x,       destination.y,         destination.z,
                                  from.width,          from.height,           from.depth};
    if (!check_region(*this, call, target, to))
        return false;
    const FormatInfo a = format_info(texture_desc(source.texture).format);
    const FormatInfo b = format_info(texture_desc(destination.texture).format);
    if (a.block_bytes != b.block_bytes || a.block_size != b.block_size || a.depth != b.depth ||
        ((a.depth || b.depth) && texture_desc(source.texture).format != texture_desc(destination.texture).format))
        return reject(call, nullptr, "formats of different texel sizes");
    if (source.texture == destination.texture && source.mip_level == destination.mip_level &&
        source.layer == destination.layer)
        return reject(call, nullptr, "a copy within one level and layer");
    do_copy(pass, from, destination, cycle);
    return true;
}

bool Device::copy(CopyPass* pass, const BufferRegion& source, Buffer* destination, uint32_t destination_offset,
                  bool cycle) {
    constexpr const char* call = "copy";
    if (!pass)
        return reject(call, nullptr, "no copy pass");
    if (!check_buffer(*this, call, source) ||
        !check_buffer(*this, call, BufferRegion{destination, destination_offset, source.size}))
        return false;
    if (source.buffer == destination && source.offset < uint64_t{destination_offset} + source.size &&
        destination_offset < uint64_t{source.offset} + source.size)
        return reject(call, nullptr, "overlapping regions");
    do_copy(pass, source, destination, destination_offset, cycle);
    return true;
}

bool Device::download(CopyPass* pass, const TextureRegion& source, const TextureTransfer& destination) {
    TextureRegion region;
    TextureTransfer transfer;
    if (!pass)
        return reject("download", nullptr, "no copy pass");
    if (!check_texture_transfer(*this, "download", source, destination, TransferUsage::download, region, transfer))
        return false;
    do_download(pass, region, transfer);
    return true;
}

bool Device::download(CopyPass* pass, const BufferRegion& source, TransferBuffer* destination,
                      uint32_t destination_offset) {
    if (!pass)
        return reject("download", nullptr, "no copy pass");
    if (!check_buffer(*this, "download", source) ||
        !check_transfer(*this, "download", destination, TransferUsage::download, destination_offset, source.size))
        return false;
    do_download(pass, source, destination, destination_offset);
    return true;
}

// ---- Creation and readback ------------------------------------------------------------------------------------------

Shader* create_shader(Device& device, const sl_shader_blob_set& set) {
    if (set.stage == SL_SHADER_BLOB_COMPUTE)
        return refuse("create_shader", set.name, "a compute shader is a compute pipeline");
    const sl_shader_blob* chosen = nullptr;
    uint32_t chosen_format = 0;
    const sl_shader_blob* spirv_fallback = nullptr;
    for (uint32_t i = 0; i < set.blob_count; ++i) {
        const sl_shader_blob& blob = set.blobs[i];
        const uint32_t format = shader_format_bit(blob.format);
        if ((format & device.caps().shader_formats) != 0) {
            chosen = &blob;
            chosen_format = format;
            break;
        }
        if (format == shader_spirv && device.caps().shader_cross)
            spirv_fallback = &blob;
    }
    if (!chosen && spirv_fallback) {
        chosen = spirv_fallback;
        chosen_format = shader_spirv;
    }
    if (!chosen)
        return refuse("create_shader", set.name, "no blob in a format the device takes");
    ShaderDesc desc{};
    desc.stage = set.stage == SL_SHADER_BLOB_VERTEX ? ShaderStage::vertex : ShaderStage::fragment;
    desc.format = chosen_format;
    desc.code = chosen->data;
    desc.code_size = chosen->size;
    desc.entry = chosen->entry_point;
    desc.samplers = set.resources.samplers;
    desc.storage_textures = set.resources.storage_textures;
    desc.storage_buffers = set.resources.storage_buffers;
    desc.uniform_buffers = set.resources.uniform_buffers;
    desc.acceleration_structures = set.resources.acceleration_structures;
    desc.debug_name = set.name;
    return device.create_shader(desc);
}

ComputePipeline* create_compute_pipeline(Device& device, const sl_shader_blob_set& set) {
    if (set.stage != SL_SHADER_BLOB_COMPUTE)
        return refuse("create_compute_pipeline", set.name, "not a compute shader");
    const sl_shader_blob* chosen = nullptr;
    uint32_t chosen_format = 0;
    const sl_shader_blob* spirv_fallback = nullptr;
    for (uint32_t i = 0; i < set.blob_count; ++i) {
        const sl_shader_blob& blob = set.blobs[i];
        const uint32_t format = shader_format_bit(blob.format);
        if ((format & device.caps().shader_formats) != 0) {
            chosen = &blob;
            chosen_format = format;
            break;
        }
        if (format == shader_spirv && device.caps().shader_cross)
            spirv_fallback = &blob;
    }
    if (!chosen && spirv_fallback) {
        chosen = spirv_fallback;
        chosen_format = shader_spirv;
    }
    if (!chosen)
        return refuse("create_compute_pipeline", set.name, "no blob in a format the device takes");
    const sl_shader_blob_resources& r = set.resources;
    ComputePipelineDesc desc{};
    desc.format = chosen_format;
    desc.code = chosen->data;
    desc.code_size = chosen->size;
    desc.entry = chosen->entry_point;
    desc.samplers = r.samplers;
    desc.storage_textures = r.storage_textures;
    desc.storage_buffers = r.storage_buffers;
    desc.write_storage_textures = r.write_storage_textures;
    desc.write_storage_buffers = r.write_storage_buffers;
    desc.uniform_buffers = r.uniform_buffers;
    desc.acceleration_structures = r.acceleration_structures;
    desc.threads_x = r.threads[0];
    desc.threads_y = r.threads[1];
    desc.threads_z = r.threads[2];
    desc.debug_name = set.name;
    return device.create_compute_pipeline(desc);
}

sl_result create_device(const DeviceDesc& desc, Device** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if ((desc.shader_formats & ~shader_all) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    switch (desc.backend) {
    case Backend::any: {
        const sl_result r = create_sdlgpu_device(desc, out);
        if (r == SL_OK)
            return SL_OK;
#if SONAR_WITH_GL
        SL_WARN(log_module, "primary GPU backend unavailable (%d); falling back to OpenGL", static_cast<int>(r));
        DeviceDesc gl_desc = desc;
        gl_desc.driver = nullptr;
        return create_gl_device(gl_desc, out);
#else
        return r;
#endif
    }
    case Backend::sdlgpu: return create_sdlgpu_device(desc, out);
    case Backend::gl:
#if SONAR_WITH_GL
        return create_gl_device(desc, out);
#else
        SL_ERROR(log_module, "the gl backend is not built");
        return SL_ERROR_UNSUPPORTED;
#endif
    }
    return SL_ERROR_INVALID_ARGUMENT;
}

bool has_gl_backend() {
#if SONAR_WITH_GL
    return true;
#else
    return false;
#endif
}

namespace {

// Downloads through a transfer buffer of size bytes, waits on a fence, and hands the mapped bytes to read.
template <class Record, class Read>
sl_result read_back(Device& device, uint32_t size, Record record, Read read) {
    TransferBuffer* transfer = device.create_transfer_buffer({TransferUsage::download, size, "readback"});
    if (!transfer)
        return SL_ERROR_OUT_OF_MEMORY;
    CommandBuffer* cmd = device.acquire_command_buffer();
    if (!cmd) {
        device.release(transfer);
        return SL_ERROR_IO;
    }
    CopyPass* pass = device.begin_copy_pass(cmd);
    const bool recorded = pass && record(pass, transfer);
    if (pass)
        device.end_copy_pass(pass);
    if (!recorded) {
        device.cancel(cmd);
        device.release(transfer);
        return pass ? SL_ERROR_INVALID_ARGUMENT : SL_ERROR_IO;
    }
    Fence* fence = device.submit_with_fence(cmd);
    sl_result result = SL_ERROR_IO;
    if (fence && device.wait(fence))
        if (const void* data = device.map(transfer, false)) {
            read(static_cast<const uint8_t*>(data));
            device.unmap(transfer);
            result = SL_OK;
        }
    device.release(fence);
    device.release(transfer);
    return result;
}

} // namespace

sl_result read_texture(Device& device, const TextureRegion& region, void* out, uint32_t out_row_bytes) {
    if (!out || !region.texture)
        return SL_ERROR_INVALID_ARGUMENT;
    const Format format = device.texture_desc(region.texture).format;
    const FormatInfo info = format_info(format);
    const uint32_t depth = std::max<uint32_t>(region.depth, 1u);
    const uint32_t row_bytes = format_bytes(format, region.width, 1);
    const uint64_t rows =
        uint64_t{(region.height + info.block_size - 1u) / std::max<uint32_t>(info.block_size, 1)} * depth;
    if (row_bytes == 0 || rows == 0 || uint64_t{row_bytes} * rows > UINT32_MAX)
        return SL_ERROR_INVALID_ARGUMENT;
    if (out_row_bytes == 0)
        out_row_bytes = row_bytes;
    if (out_row_bytes < row_bytes)
        return SL_ERROR_INVALID_ARGUMENT;
    return read_back(
        device, static_cast<uint32_t>(uint64_t{row_bytes} * rows),
        [&](CopyPass* pass, TransferBuffer* transfer) {
            return device.download(pass, region, TextureTransfer{transfer, 0, 0, 0});
        },
        [&](const uint8_t* data) {
            auto* dst = static_cast<uint8_t*>(out);
            for (uint64_t row = 0; row < rows; ++row)
                std::memcpy(dst + row * out_row_bytes, data + row * row_bytes, row_bytes);
        });
}

sl_result read_buffer(Device& device, const BufferRegion& region, void* out) {
    if (!out || !region.buffer || region.size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    return read_back(
        device, region.size,
        [&](CopyPass* pass, TransferBuffer* transfer) { return device.download(pass, region, transfer, 0); },
        [&](const uint8_t* data) { std::memcpy(out, data, region.size); });
}

} // namespace sonar::gpu
