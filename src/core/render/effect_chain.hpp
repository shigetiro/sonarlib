// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's effects (render.h, sl_render_set_bloom): bloom, drawn into the main target once a present at its
// effect point, between the game's scene and its 2D, and the scene kept for the next present's screen-space
// reflections. The GPU sink makes one on its device; record_main_pass ends the main pass at the point, calls draw(),
// begins the pass again and calls composite().
//
// Bloom. The bright pass (effects_bright.frag) draws the scene's pixels into the first of 6 levels, half their size
// and at most 1280 pixels on the longer side, each level half the one before; each level is the one above it
// through a 9-tap tent (effects_tent.frag), and from the last up each level's tent is added to the one above it.
//
// The kept scene (17k.3), which the next present's screen-space reflections read: the scene's color, blitted to the
// first level's size, and its w (effects_kept_w.frag), 0 where nothing was drawn. The march through it
// (effects_reflect.frag, march()), at half the main target's size, for the reflective surfaces the GPU sink's surface
// pass drew; its shader and pipeline are made at its first call.
//
// The kept surroundings (17k.5, reflections.hpp, Surroundings), which the march reads where it leaves a share: two
// textures of their faces, rgba16_float, made at the first update (surround()) and released with the kept scene, each
// update drawn from the kept scene and the other (effects_surround.frag).
//
// The composite (effects_composite.frag) is drawn in the main pass over the scene's pixels: the bloom's first level,
// added to the color.
//
// Textures. Made at the first draw with an effect on, for the target's size at its ceiling, and again when it
// changes; below the ceiling the passes draw into their top-left part. Bloom turned off releases its own, the kept
// scene at release_history().
//
// Failures. Shaders, pipelines and textures the device cannot make leave the effect undrawn, logged once. Main
// thread.
#pragma once

#include "render/effects.hpp"
#include "render/reflections.hpp"
#include "render/sink.hpp"

#include <gpu/types.hpp>
#include <sonar/base/shader_blob.h>
#include <sonar/render.h>

#include <cstddef>
#include <cstdint>

namespace sonar::gpu {
class Device;
}

namespace sonar::render {

class EffectChain {
  public:
    // The fragment shaders, by Stage; with fullscreen.vert.
    static constexpr const char* fragment_names[] = {"effects_bright.frag", "effects_tent.frag", "effects_kept_w.frag",
                                                     "effects_composite.frag"};

    explicit EffectChain(gpu::Device& device) : device_(device) {}
    EffectChain(const EffectChain&) = delete;
    EffectChain& operator=(const EffectChain&) = delete;
    // Releases every object; the device must still exist.
    ~EffectChain();

    // Creates the shaders and samplers. False, logged, when the device cannot: draw() then draws nothing.
    bool init();

    // The main target the effects read, as the main pass leaves it at the point.
    struct Target {
        gpu::Texture* color;    // resolved
        gpu::Texture* depth;    // sampled, or its resolved color; null: no kept scene, logged once
        uint32_t width, height; // its size at its ceiling, which the textures are made for
    };
    // The scene view, as the sink drew it.
    struct Scene {
        gpu::Rect region;       // its pixels in the target
        gpu::Viewport viewport; // mapped
        sl_mat44 projection;    // widened for the display
    };
    // Records the passes before the composite in cmd, outside any pass, and keeps what the composite draws. False
    // when it draws nothing: bloom and the kept scene off or undrawable, or the scene's pixels empty.
    bool draw(gpu::CommandBuffer* cmd, const Effects& effects, const Target& target, const Scene& scene);
    // What draw() drew last.
    bool drew_bloom() const { return drawn_.bloom; }
    bool drew_history() const { return drawn_.history; }

    // The scene kept for the next present's reflections, as draw() left it when drew_history().
    struct History {
        gpu::Texture* color = nullptr; // rgba16_float, read linearly
        gpu::Texture* w = nullptr;     // r32_float, the scene's w, 0 where nothing was drawn; read by its texels
        float screen[4] = {};          // (sx, ox, sy, oy): u = x/w sx + ox and v = y/w sy + oy of the scene's clip
        float limit[4] = {};           // u and v low, then high, of the part drawn
    };
    const History& history() const { return history_; }
    // The clamped samplers the kept textures are read with.
    gpu::Sampler* linear_sampler() const { return linear_; }
    gpu::Sampler* point_sampler() const { return point_; }

    // The main pass's attachments, which the composite's pipeline is made for.
    struct Attachments {
        gpu::Format color = gpu::Format::invalid;
        gpu::Format motion = gpu::Format::invalid;      // invalid: none
        gpu::Format depth_color = gpu::Format::invalid; // invalid: none
        gpu::Format depth = gpu::Format::invalid;
        uint32_t samples = 1;
        bool operator==(const Attachments&) const = default;
    };
    // After a draw() that drew bloom, records the composite into pass, the main pass begun again on the target. False,
    // logged once, when its pipeline cannot be made, and when bloom was not drawn.
    bool composite(gpu::CommandBuffer* cmd, gpu::RenderPass* pass, const Attachments& attachments);
    // Releases bloom's textures: bloom is off.
    void release_textures();
    // Releases the kept scene's, and the surroundings': screen-space reflections are off.
    void release_history();
    // Records the surroundings' update (effects_surround.frag) in cmd, outside any pass, from the scene history() keeps
    // and the surroundings before it, which then stand in their place. False, logged once, when it cannot be drawn:
    // nothing kept, or their textures, shader, pipeline or pass cannot be made, the surroundings then as they were.
    bool surround(gpu::CommandBuffer* cmd, const SurroundUniforms& uniforms);
    // The surroundings the last update drew, which march() and march_rays() read; null where there are none.
    gpu::Texture* surroundings() const { return surround_[surround_at_]; }
    // Records the march (effects_reflect.frag) in cmd, outside any pass, into the top-left width x height of `into`,
    // rgba16_float, cleared to 0 first: for each texel the surface pass covered in depth, its surfaces' eye position
    // and face at that texel of eye and face, through the scene history() keeps, and the surroundings() where the
    // uniforms say they are kept. False, logged once, when it cannot be drawn: nothing kept, or its shader, pipeline
    // or pass cannot be made, `into` then not drawn.
    bool march(gpu::CommandBuffer* cmd, gpu::Texture* into, gpu::Texture* depth, gpu::Format depth_format,
               gpu::Texture* eye, gpu::Texture* face, uint32_t width, uint32_t height, const MarchUniforms& uniforms);
    // What the rays' reflections read besides the march's textures (M6 step 17m.1): the scene of rays' top level, the
    // draws' hit records, the traced meshes' attributes and the skinned positions (render/ray_scene.hpp; null: none,
    // a buffer of none bound in its place), and the textures' small copies (render/hit_textures.hpp).
    struct ReflectRays {
        gpu::AccelerationStructure* scene = nullptr;
        gpu::Buffer* records = nullptr;
        gpu::Buffer* attributes = nullptr;
        gpu::Buffer* skinned = nullptr;
        gpu::Texture* copies = nullptr;
    };
    // As march(), each texel's reflected ray traced through the scene of rays instead (effects_reflect_rays.frag,
    // ray_shader the ray shaders' set of it), its hit shaded by its draw's record and its miss read from the
    // surroundings where they saw its direction, else from the kept scene, with a share of 1. False, logged once, when
    // it cannot be drawn, `into` then not drawn.
    bool march_rays(gpu::CommandBuffer* cmd, const sl_shader_blob_set* ray_shader, gpu::Texture* into,
                    gpu::Texture* depth, gpu::Format depth_format, gpu::Texture* eye, gpu::Texture* face,
                    uint32_t width, uint32_t height, const ReflectRays& rays, const RayReflectUniforms& uniforms);

  private:
    enum Stage : uint32_t { stage_bright, stage_tent, stage_kept_w, stage_composite, stage_count };
    static constexpr uint32_t levels = 6;

    // One fullscreen draw into rect of `into`.
    struct Pass {
        gpu::Texture* into;
        gpu::Rect rect;
        bool add; // added to what it holds (the tent's way up), else drawn over it
        gpu::GraphicsPipeline* pipeline;
        const gpu::TextureSamplerBinding* textures;
        uint32_t texture_count;
        const void* uniforms;
        size_t uniform_size;
    };
    // What the composite draws, as draw() left it.
    struct Drawn {
        bool bloom = false, history = false;
        float strength = 0.0f;
        gpu::Rect region{};
        uint32_t level_width = 0, level_height = 0; // the first level's part drawn
    };

    gpu::GraphicsPipeline* pipeline(Stage stage, gpu::Format format, bool add);
    // The textures for a target of width x height, made or made again; false, logged, when they cannot be.
    bool bloom_textures(uint32_t width, uint32_t height);
    bool history_textures(uint32_t width, uint32_t height);
    bool record(gpu::CommandBuffer* cmd, const Pass& pass);
    void fail(const char* message, bool& logged);

    gpu::Device& device_;
    gpu::Shader* vertex_shader_ = nullptr;
    gpu::Shader* fragment_shaders_[stage_count] = {};
    gpu::Sampler* linear_ = nullptr; // clamped
    gpu::Sampler* point_ = nullptr;  // clamped
    bool ready_ = false;
    // The passes' pipelines: bright and tent into rgba16_float, the tent added too; the kept scene's w into
    // r32_float.
    gpu::GraphicsPipeline* bright_ = nullptr;
    gpu::GraphicsPipeline* tent_ = nullptr;
    gpu::GraphicsPipeline* tent_add_ = nullptr;
    gpu::GraphicsPipeline* kept_w_ = nullptr;
    gpu::GraphicsPipeline* composite_ = nullptr;
    Attachments composite_for_{};
    bool composite_failed_ = false; // for composite_for_
    // The textures, for a target of width_ x height_.
    gpu::Texture* bloom_[levels] = {};
    uint32_t bloom_width_ = 0, bloom_height_ = 0;
    History history_;
    uint32_t history_width_ = 0, history_height_ = 0;
    bool bloom_failed_ = false, history_failed_ = false; // logged, for their sizes
    Drawn drawn_;
    // The march's shader and its pipeline, for march_depth_'s depth.
    gpu::Shader* march_shader_ = nullptr;
    gpu::GraphicsPipeline* march_ = nullptr;
    gpu::Format march_depth_ = gpu::Format::invalid;
    bool march_failed_ = false; // for march_depth_
    // The rays' shader, pipeline (for rays_depth_'s depth), the copies' sampler, linear and repeated, and the buffer of
    // none.
    gpu::Shader* rays_shader_ = nullptr;
    gpu::GraphicsPipeline* rays_ = nullptr;
    gpu::Format rays_depth_ = gpu::Format::invalid;
    bool rays_failed_ = false; // for rays_depth_
    gpu::Sampler* repeat_ = nullptr;
    gpu::Buffer* none_ = nullptr;
    // The surroundings' two textures, the last update's at surround_at_, and their update's shader and pipeline.
    gpu::Texture* surround_[2] = {};
    uint32_t surround_at_ = 0;
    gpu::Shader* surround_shader_ = nullptr;
    gpu::GraphicsPipeline* surround_pipeline_ = nullptr;
    bool surround_failed_ = false;
    bool logged_ = false, depth_logged_ = false, composite_logged_ = false;
};

} // namespace sonar::render
