// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The scene's ray structures (M6 steps 17l.2 and 17l.3), with SL_RENDER_RAY_SCENE on a device with ray queries: each
// rigid retained mesh's positions decoded once at its creation, a bottom level for each of its ranges a frame draws,
// built once; each skinned mesh's terms decoded once at its creation, its positions skinned on the GPU at each present
// by the transforms that present blended, from its terms' positions as its frame morphed them where it did, and a
// bottom level for each of its drawn ranges refit to them; and at each present a top level of the frame's draws of the
// world in views from the main camera, each placed as that present blends its transform (render/ray_place.hpp).
// RayScene holds the GPU's objects, which the GPU sink builds in its command buffers, and what ray receivers read of
// the cut-outs (render/ray_cutouts.hpp): each traced mesh's attributes and each texture's alpha mask in one buffer of
// words, and the present's cut-out draws' records in another.

#include "render/hit_records.hpp"
#include "render/ray_cutouts.hpp"
#include "render/ray_place.hpp"
#include "render/sink.hpp"

#include <gpu/device.hpp>

#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace sonar::render {

// The GPU's side: a ray-input buffer for each traced mesh, a bottom level for each of its ranges drawn, and the top
// level of the latest present that drew. Made by the GPU sink where the device has ray queries while it is wanted
// (GpuSink::rays_). Threads as the sink's mesh mirrors: mesh_created, mesh_destroyed and the textures' on the game
// thread, which destroys a mesh only once no frame the sink may still draw refers to it; the rest on the main thread.
class RayScene {
  public:
    // trace is the sink's tracing shader (rays_trace.comp), or null where the build made none: then trace() is
    // SL_ERROR_UNSUPPORTED. skin is its skinning shader (rays_skin.comp), or null: then skinned meshes are not traced.
    RayScene(gpu::Device& device, uint32_t max_meshes, uint32_t max_textures, const sl_shader_blob_set* trace,
             const sl_shader_blob_set* skin);
    ~RayScene();
    RayScene(const RayScene&) = delete;
    RayScene& operator=(const RayScene&) = delete;

    // False when out of memory at construction.
    bool ok() const { return !meshes_.empty(); }

    // A retained mesh made: a rigid one's positions, or a skinned one's terms (ray_skin), decoded into a new
    // ray-input buffer, which stage(id, buffer, bytes, size) copies to the GPU before the next command buffer the sink
    // records. A mesh rays do not see is left untraced; one whose buffer could not be made or staged too, logged.
    template <class Stage>
    void mesh_created(uint32_t id, const Mesh& mesh, const void* vertices, const void* indices,
                      const uint32_t* term_starts, const sl_mesh_term* terms, Stage&& stage) {
        Traced* t = slot(id);
        const RayKind kind = ray_kind(mesh);
        if (!t || kind == RayKind::none || (kind == RayKind::skinned && !skin_) ||
            (mesh.terms ? !term_starts || !terms : !vertices) || (mesh.index_format != SL_INDEX_NONE && !indices))
            return;
        Vector<uint8_t> bytes;
        RayPositions layout;
        RaySkin skin;
        const bool decoded = kind == RayKind::rigid
                                 ? ray_positions(mesh, vertices, indices, bytes, layout)
                                 : ray_skin(mesh, vertices, indices, term_starts, terms, bytes, skin);
        if (!decoded || !make_buffer(*t, bytes.size(), kind) ||
            !stage(id, t->buffer, bytes.data(), static_cast<uint32_t>(bytes.size()))) {
            missed(mesh);
            drop(*t);
            return;
        }
        t->kind = kind;
        t->layout = layout;
        t->skin = skin;
        t->id = id;
        put_attributes(*t, mesh, vertices, indices);
    }
    // A retained mesh destroyed: its buffer and bottom levels released at the next build, which leaves them out of the
    // top level, and freed once the GPU is done with them.
    void mesh_destroyed(uint32_t id);
    // Whether buffer is the ray-input buffer of mesh id, which mesh_created staged into. Game thread.
    bool stages_into(uint32_t id, const gpu::Buffer* buffer) const {
        const uint32_t i = handle_index(id);
        return id && i < meshes_.size() && meshes_[i].id == id && meshes_[i].buffer == buffer;
    }
    // How a mesh's ranges are traced, none when they are not, and its elements. Main thread.
    RayMesh traced(uint32_t id) const;

    // A traced mesh's attributes in the cut-outs' words (hit_attributes, then one vertex more for an index past its
    // vertices, then its indices): attributes hit_none where they are not; whether every vertex alpha is 255; and
    // which vertex colors and whether first coordinates it has. Main thread, for a mesh a present draws.
    struct CutoutMesh {
        uint32_t attributes = hit_none;
        uint32_t indices = hit_none; // hit_none: the vertices three by three
        bool solid = false;
        bool color0 = false, color1 = false, uv = false;
    };
    CutoutMesh cutout_mesh(uint32_t id) const;
    // A texture's alpha mask (cutout_mask) and its first word in the cut-outs' words, hit_none for none, and the
    // texture's size. Made at its creation from its data on the game thread, which destroys it only once no frame the
    // sink may still draw refers to it; read on the main thread for a texture a present draws.
    struct CutoutTexture {
        CutoutMask mask;
        uint32_t at = hit_none;
        uint32_t width = 0, height = 0;
        uint32_t id = 0; // its handle while made; 0: none
    };
    CutoutTexture cutout_texture(uint32_t id) const;
    void texture_created(uint32_t id, const Texture& texture, const void* data);
    // As texture_created, from the mask cutout_mask made of it (words: its cutout_mask_words), kept by the sink since
    // its creation, so that a scene made later holds the textures made before it.
    void texture_mask(uint32_t id, uint32_t width, uint32_t height, const CutoutMask& mask, const uint32_t* words);
    void texture_destroyed(uint32_t id);
    // After the draws are placed: the draws of RayCover::cutout moved first, each part in its order, and their count,
    // with as many records (cutout_records), which the sink fills by draw before build uploads them. Out of memory,
    // none is tested: each is unseen, and casts no shadow.
    uint32_t order_cutouts();
    Vector<CutoutRecord>& cutout_records() { return records_; }
    // The buffers ray receivers read after the scene of rays, the records then the words: those the latest build
    // recorded, made by the first; null before it.
    gpu::Buffer* records_buffer() const { return records_buffer_; }
    gpu::Buffer* words_buffer() const { return words_buffer_; }
    // For the proof: the words the cut-outs' attributes and masks hold.
    uint32_t cutout_words() const { return cutout_words_.load(std::memory_order_relaxed); }

    // The reflections' hit records (render/hit_records.hpp, M6 step 17m.1), while hits are wanted (want_hits): one for
    // each draw of the next build, by its place, which its instance's custom index names, filled by the sink after
    // order_cutouts. Build sets each skinned draw's positions, its place in skin_buffer(), and uploads them before the
    // structures' build; hits_built() then says whether it did. Not wanted, none are, and none is uploaded.
    void want_hits(bool on) { hits_wanted_ = on; }
    Vector<HitRecord>& hit_records() { return hits_; }
    bool hits_built() const { return hits_built_; }
    // The records' buffer the latest build uploaded, null before; the skinned positions' buffer, null before a skinned
    // draw is built. A pass recorded after build reads them, and the words' buffer.
    gpu::Buffer* hits_buffer() const { return hits_buffer_; }
    gpu::Buffer* skin_buffer() const { return skin_out_; }

    // The draws of the next build, placed at a present (place_ray_draws), and their transforms' handles.
    Vector<RayDraw>& draws() { return draws_; }
    Vector<uint32_t>& handles() { return handles_; }

    // Reflection-only 3-plane orthogonal crossed-quad proxies for dynamic emissive effects (Stage 3C).
    // Entered into the TLAS strictly with SL_RAY_MASK_BLENDED (excluded from shadow and occlusion masks)
    // referencing a single lazy static unit crossed-quad BLAS so secondary reflection rays never hit edge-on.
    struct EffectProxy {
        float transform[3][4];
        uint32_t draw = 0;
        HitRecord hit{};
    };
    Vector<EffectProxy>& effect_proxies() { return effect_proxies_; }

    // Records the builds of the draws' new bottom levels and of a top level over the draws in cmd, outside any pass,
    // after the copies that staged their meshes. The skinned draws' positions are skinned first by transforms, the
    // buffer of the present's transform_count transforms as the mesh shaders read them (copy_transforms), which cmd
    // has written by then; without it the skinned draws are left out. A skinned draw with a morph (RayDraw::morph)
    // takes its terms' positions from morphed, the buffer of its frame's morphs, which cmd has written by then too;
    // without it, or with none, they are as given. Their bottom levels are refit to them, and built afresh every so
    // many refits. A draw whose bottom level cannot be made is left out, logged once. Then submitted(cmd's
    // submission) once cmd is submitted or cancelled. False, with nothing recorded, when the top level could not be
    // made or the builds not recorded: nothing is traced until a build succeeds.
    bool build(gpu::CommandBuffer* cmd, gpu::Buffer* transforms = nullptr, uint32_t transform_count = 0,
               gpu::Buffer* morphed = nullptr);
    // After build: whether its command buffer was submitted. The levels it built count as built from here, the top
    // level the one traced; a cancelled build's are built again by the next.
    void submitted(bool ok);
    // Records the build of the top level of no instances in cmd, before any build, so that shader_ready() once cmd is
    // submitted (submitted(true)), and a pass recorded after the first build reads that build's top level. False, with
    // nothing recorded, where it was built or cannot be made: then the first build builds it.
    bool build_empty(gpu::CommandBuffer* cmd);

    // sl_render_trace_rays against the latest top level submitted, waiting for the GPU: SL_ERROR_NOT_FOUND before
    // one is.
    sl_result trace(const sl_ray* rays, uint32_t count, uint32_t mask, sl_ray_hit* hits);

    // For the proof: bottom levels made, of them the skinned draws', the bytes of the ray-input buffers, and the
    // instances of the top level traced.
    uint32_t bottom_count() const { return bottom_count_.load(std::memory_order_relaxed); }
    uint32_t skinned_count() const { return skinned_count_.load(std::memory_order_relaxed); }
    uint64_t input_bytes() const { return input_bytes_.load(std::memory_order_relaxed); }
    uint32_t instance_count() const {
        return top_valid_.load(std::memory_order_relaxed) ? static_cast<uint32_t>(built_.size() + built_proxies_.size())
                                                          : 0;
    }

    // The top level a pass recorded after build reads by ray queries: the one that build recorded, else the latest
    // submitted, else one of no instances, which the first build records; null before that build. A shader that
    // queries rays draws only once shader_ready(), from which on this is never null.
    gpu::AccelerationStructure* shader_top() const;
    bool shader_ready() const { return empty_ready_.load(std::memory_order_acquire); }

  private:
    struct Bottom {
        uint32_t first = 0, count = 0;
        gpu::AccelerationStructure* structure = nullptr;
        bool built = false;
        bool pending = false; // in the build recorded and not yet submitted
        bool failed = false;  // could not be made: its draws are left out
    };
    struct Traced {
        uint32_t id = 0; // its mesh's handle while traced; 0: none
        RayKind kind = RayKind::none;
        gpu::Buffer* buffer = nullptr;
        uint32_t bytes = 0;
        RayPositions layout; // rigid
        RaySkin skin;        // skinned
        Vector<Bottom> bottoms;
        CutoutMesh cutout;
        uint32_t cutout_words = 0; // from cutout.attributes
    };
    struct Pending {
        uint32_t slot, bottom;
    };
    // A skinned draw's bottom level, refit at each build that places a draw of its mesh's range, preferably the same
    // skeleton's (its first handle); released once no build has for a while. Keyed by handle alone, never reading its
    // mesh's Traced, which the game thread may be dropping.
    struct Skinned {
        uint32_t mesh = 0, first = 0, count = 0;
        uint32_t skeleton = 0; // the first handle of the draw it was last refit to
        gpu::AccelerationStructure* structure = nullptr;
        uint64_t used = 0;   // the serial of the last build that placed it
        uint32_t refits = 0; // since its last full build
        bool built = false;
        bool pending = false; // in the build recorded and not yet submitted
        bool full = false;    // pending as a full build, not a refit
    };
    // The skinned positions of a mesh by one list of handles and morph, which its draws of those share: from out_at,
    // in floats, in the skinned positions buffer, its vertex_count + 1 positions.
    struct SkinOutput {
        uint32_t mesh, handle_first, handle_count, out_at;
        RayMorph morph;
    };
    struct SkinDraw {
        uint32_t draw, output;
    };
    struct SkinPending {
        uint32_t skinned, out_at; // in skinned_; its positions' first float
    };

    Traced* slot(uint32_t id);
    bool make_empty(); // empty_, logged when it cannot be made
    bool make_buffer(Traced& t, size_t size, RayKind kind);
    // A traced mesh's attributes put in the cut-outs' words; left out where they cannot be. Game thread.
    void put_attributes(Traced& t, const Mesh& mesh, const void* vertices, const void* indices);
    // The cut-outs' records and the words written since the last upload, copied in cmd; false when they could not be.
    bool upload_cutouts(gpu::CommandBuffer* cmd);
    // The hit records, by the cycled transfer buffer kept for them; false, with nothing uploaded, when they could not
    // be.
    bool upload_hits(gpu::CommandBuffer* cmd);
    // Each draw of RayCover::cutout made unseen, without SL_RAY_MASK_CASTS_SHADOWS and SL_RAY_MASK_OCCLUDES, as none
    // of them is tested.
    void unsee_cutouts();
    // Its buffer and bottom levels released, or retired for the next build to release where retire.
    void drop(Traced& t, bool retire = false);
    bool release_retired(); // whether there were any
    void missed(const Mesh& mesh);
    // The bottom level of a traced mesh's range, made when it is new; null when it cannot be.
    Bottom* bottom(Traced& t, uint32_t first, uint32_t count, uint32_t& index);
    gpu::TriangleGeometry geometry(const Traced& t, uint32_t first, uint32_t count) const;
    gpu::TriangleGeometry skinned_geometry(const Traced& t, uint32_t first, uint32_t count, uint32_t out_at) const;
    // The skinned draws' positions skinned into skin_out_ in cmd; false, with the skinned draws to be left out, when
    // they could not be.
    bool skin(gpu::CommandBuffer* cmd, gpu::Buffer* transforms, uint32_t transform_count, gpu::Buffer* morphed);
    // A skinned draw's bottom level for this build; null when it cannot be made.
    Skinned* skinned(const RayDraw& r, const gpu::TriangleGeometry& g, uint32_t& index);
    // Releases the skinned bottom levels no build placed for a while.
    void sweep_skinned();
    // Builds or verifies the static unit 3-plane crossed-quad geometry/BLAS/attributes for effect reflection proxies.
    bool ensure_effect_quad(gpu::CommandBuffer* cmd);
    gpu::TriangleGeometry effect_quad_geometry() const;

    gpu::Device& device_;
    gpu::ComputePipeline* trace_ = nullptr;
    gpu::ComputePipeline* skin_ = nullptr;
    Vector<Traced> meshes_; // by handle index
    Vector<RayDraw> draws_;
    Vector<uint32_t> handles_; // the skinned draws' transforms' handles
    Vector<RayDraw> built_;    // the draws of the top level traced, by instance
    Vector<EffectProxy> effect_proxies_;
    Vector<EffectProxy> built_proxies_;
    gpu::Buffer* effect_quad_buffer_ = nullptr;
    gpu::TransferBuffer* effect_quad_transfer_ = nullptr;
    gpu::AccelerationStructure* effect_quad_blas_ = nullptr;
    uint32_t effect_quad_attr_ = hit_none;
    bool effect_quad_built_ = false;
    bool effect_quad_pending_ = false;
    Vector<gpu::AccelerationInstance> instances_;
    Vector<gpu::AccelerationBuild> builds_;
    Vector<gpu::TriangleGeometry> geometries_;
    Vector<Pending> pending_; // the bottom levels the last build recorded
    Vector<Skinned> skinned_;
    Vector<SkinPending> skinned_pending_; // the skinned bottom levels the last build recorded
    Vector<SkinOutput> outputs_;
    Vector<SkinDraw> skin_draws_;
    uint64_t serial_ = 0;                  // builds so far
    gpu::Buffer* skin_out_ = nullptr;      // the skinned positions
    uint32_t skin_out_capacity_ = 0;       // in bytes
    gpu::Buffer* handle_buffer_ = nullptr; // handles_ on the GPU
    gpu::TransferBuffer* handle_transfer_ = nullptr;
    uint32_t handle_capacity_ = 0; // in bytes
    bool skin_logged_ = false;
    gpu::AccelerationStructure* top_ = nullptr;
    uint32_t top_capacity_ = 0;
    bool top_pending_ = false;
    std::atomic<bool> top_valid_{false};
    gpu::AccelerationStructure* empty_ = nullptr; // a top level of no instances, for shader_top
    bool empty_pending_ = false;
    std::atomic<bool> empty_ready_{false};
    std::mutex retire_mutex_; // guards retired_ between mesh_destroyed and build
    Vector<gpu::Buffer*> retired_buffers_;
    Vector<gpu::AccelerationStructure*> retired_structures_;
    // The cut-outs': the words and the textures' masks, guarded by cutout_mutex_ between the game thread's makes and
    // destroys and build's uploads; the records of the draws placed; their buffers on the GPU, grown to them.
    std::mutex cutout_mutex_;
    CutoutWords words_;
    Vector<CutoutTexture> textures_; // by handle index
    Vector<CutoutRecord> records_;
    Vector<RayDraw> ordered_; // order_cutouts' other draws
    gpu::Buffer* records_buffer_ = nullptr;
    gpu::Buffer* words_buffer_ = nullptr;
    gpu::TransferBuffer* records_transfer_ = nullptr; // the records, then the words written
    uint32_t records_capacity_ = 0, words_capacity_ = 0, records_transfer_capacity_ = 0; // in bytes
    bool words_whole_ = false; // the words buffer was made anew: every word is uploaded
    bool cutout_logged_ = false;
    std::atomic<uint32_t> cutout_words_{0};
    // The hit records, and their buffers, grown to them; main thread.
    Vector<HitRecord> hits_;
    gpu::Buffer* hits_buffer_ = nullptr;
    gpu::TransferBuffer* hits_transfer_ = nullptr;
    uint32_t hits_capacity_ = 0, hits_transfer_capacity_ = 0; // in bytes
    bool hits_wanted_ = false;
    bool hits_built_ = false;
    bool hits_logged_ = false;
    bool missed_logged_ = false;
    bool bottom_logged_ = false;
    std::atomic<uint32_t> bottom_count_{0};
    std::atomic<uint32_t> skinned_count_{0};
    std::atomic<uint64_t> input_bytes_{0};
};

} // namespace sonar::render
