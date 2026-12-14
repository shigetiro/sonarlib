// SPDX-License-Identifier: GPL-3.0-or-later
// The render module (include/sonar/render.h): resources with deferred release, frame slots, recording,
// submission, and the presenter's interpolation.
//
// Frame slots. Five frames are allocated at init: one being recorded, the two latest submitted, and the two the
// presenter resolved last, whose data its result still points at. The two pairs overlap whenever the presenter is
// up to date. A slot is free when it is none of these, so sl_frame_begin always finds one and never waits for the
// presenter. A small mutex covers only the moves between these roles, never recording or resolving.
//
// Deferred release. A released resource records the serial of the last frame begun, which may still draw it. It
// is destroyed, and the sink told, once every frame in a slot is newer than that: at the next begin, submit or
// release on the game thread.
//
// Preparation. At submit the game thread runs the sink's checks and hash, then hands the frame to a worker, which
// decomposes its transforms, sorts its ids and orders its draws, then lets the sink work out what it can ahead of
// presenting (prepare). What it computes it keeps beside the inputs, and takes where the next frame's are the same
// (PrepareMemo). The presenter waits for both frames of
// its pair to be prepared, and the next recording into a slot for the slot's last frame, so neither ever reads a
// frame being prepared; the worker has almost always finished by then.
//
// Matching. The presenter matches the current frame's transforms with the previous frame's by merge-join once per
// pair of frames, decides which snap and why, and then blends at each present's alpha. Two snaps are decided for the
// pair as a whole: a history gap, from the simulation times the runtime's ticks stamp on each frame, and a camera cut
// detected per view. Draws match through their first transform, and those of instances with an id by the instance's
// id, model and section; those whose color or combiner parameters changed blend them too. Frame meshes match by id,
// as transforms do.
//
// The methods are the C API's functions without the sl_ prefix, with its arguments, results and thread rules.
// Nothing allocates after init(), except creating resources and, with SL_RENDER_CAPTURE_FRAMES, building each
// frame's capture at submit.
#pragma once

#include "render/classes.hpp"
#include "render/frame.hpp"
#include "render/sink.hpp"
#include "render/texture_pack.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/jobs.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/dev/render_capture.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <shared_mutex>

namespace sonar::render {

// A model (render.h, sl_model_create): copies of its desc's arrays. Each section's textures, joints and combiner
// parameters point into the vectors here, which never change after create.
struct Model {
    Vector<sl_mesh> meshes;
    Vector<sl_model_section> sections;
    Vector<sl_texture_binding> textures;
    Vector<uint32_t> joints;
    Vector<sl_combiner_params> combiner_params;
    uint32_t joint_count = 0;
    // Per section: the highest joint its range's vertices name, as Mesh::highest_joint counts them, or
    // DrawInstance::mesh_joints when its mesh kept none at the model's creation.
    Vector<uint32_t> highest_joints;
    char name[debug_name_max] = {};
    // Once released, as a mesh: frames up to last_serial were begun before the release.
    bool released = false;
    uint64_t last_serial = 0;
    uint64_t used_serial = 0;
};

// What the latest present showed: its resolved frame's serials, alpha and snap counts (sonar/dev/render.h,
// sl_resolved_frame), which a caller reads here instead of asking sl_render_present_resolved for them.
struct Presented {
    uint64_t serial = 0;
    uint64_t previous_serial = 0;
    float alpha = 0.0f;
    uint32_t snap_counts[SL_SNAP_CAUSE_COUNT] = {};
};

// What blending a matched view's two cameras depends on alone: their eyes (the views' inverses) decomposed, and
// their rotations' pair.
struct CameraPair {
    bool inverts = false; // both view matrices invert; when not, the present shows the current camera's view
    Vec3 translation[2], scale[2];
    SlerpPair rotation;
};

// How a matched transform with a motion phase (sl_xform_set_phase) moved from its previous frame, as it was judged:
// the change of translation, the vector part of the turn (sin of half its angle along its axis) and the change of
// scale. Kept for the next pair, which tells a loop that restarts from one that closes by it (Renderer::match).
struct MotionStep {
    Vec3 translation, rotation, scale;
    float frames = 0.0f; // the motion's frames it covered played forward, 0 to the period; 0 when the periods differ
    uint8_t valid = 0;   // the transform matched, with a phase
};

// What a preparation computed from its frame's records, kept beside their inputs for the next frame prepared
// (Renderer::prepare): where that frame's input is the same, bit for bit, the preparation takes the kept output
// instead of computing it. Each output is a function of its input alone, so the frame prepared is the same. Sized at
// init to the frame's capacities. One preparation holds it at a time; one that finds it held prepares in full.
struct PrepareMemo {
    // A sort's input and output, count elements each. Each sort's keys are unique, so its output is its input's.
    template <class T>
    struct Sort {
        Vector<T> in, out;
        uint32_t count = 0;
    };
    // A place in the draws' order before its runs are sorted: its draw, whether it is order-independent (bit 0) and
    // unseen (bit 1, sl_frame_unseen), and in a run of more than one, the draw's material and textures' hash and the
    // top half of its state's, which the sorts take.
    struct Place {
        uint32_t draw;
        uint32_t independent;
        uint64_t material;
        uint64_t state;
    };

    std::mutex lock;
    // Each transform's decomposition from the previous prepared frame, double-buffered so index shifts (e.g. a spawn
    // inserting transforms earlier in the frame) still hit sequentially by tracking the index shift, with a compact
    // open-addressing id -> prev_index table built lazily on the first shift.
    struct XformBank {
        uint32_t count = 0;
        Vector<uint64_t> id;
        Vector<sl_mat34> world;
        Vector<uint32_t> root;
        Vector<uint32_t> root_left;
        Vector<Trs> trs;
        Vector<sl_mat34> local_mat;
        Vector<Trs> local;
        Vector<uint8_t> has_local;

        [[nodiscard]] bool allocate(uint32_t xforms) {
            count = 0;
            return id.resize(xforms) && world.resize(xforms) && root.resize(xforms) && root_left.resize(xforms) &&
                   trs.resize(xforms) && local_mat.resize(xforms) && local.resize(xforms) && has_local.resize(xforms);
        }
        void swap(XformBank& o) noexcept {
            std::swap(count, o.count);
            id.swap(o.id);
            world.swap(o.world);
            root.swap(o.root);
            root_left.swap(o.root_left);
            trs.swap(o.trs);
            local_mat.swap(o.local_mat);
            local.swap(o.local);
            has_local.swap(o.has_local);
        }
    };
    XformBank prev_xforms, cur_xforms;
    // Per current transform: whether its world matched its matched previous transform's, and that previous index.
    Vector<uint8_t> world_same;
    Vector<uint32_t> matched_prev;
    // Compact id -> (prev_index + 1) table built lazily when a frame's transform order shifts from prev_xforms.
    Vector<uint32_t> prev_id_table;
    uint32_t prev_id_mask = 0;
    uint32_t prev_id_shift = 0;
    Sort<IdIndex> xform_ids;
    Sort<InstanceKey> instance_keys;
    Sort<IdIndex> mesh_ids;
    // The draws' order: the views' first places and each place's input, and the order sorted from them. draws is
    // none while no order is kept.
    uint32_t draws = UINT32_MAX;
    uint32_t views = 0;
    Vector<uint32_t> view_first;
    Vector<Place> places;
    Vector<uint32_t> order;
    // The frame being prepared's: each place's input, and the top half of each draw's state's hash in a run.
    Vector<Place> new_places;
    Vector<uint64_t> states;

    // At init: sized to the capacities, nothing kept.
    [[nodiscard]] bool allocate(const Capacities& caps);
};

// What a material's generators' coordinates reach, for a texture scroll's wrap (render.h,
// sl_draw_desc::texture_xforms). count is its generators', 0 without a combiner. slots[n] has bit k when texture slot
// k is sampled at generator n's coordinates: by a stage, an indirect lookup, or a stage or lookup at the coordinates
// of an emboss generator made from n's. matrix_last has bit n when n's texture matrix moves its coordinates by its
// translation where n has no post matrix: a matrix generator, not projected or normalized, of a source whose fourth
// component is 1, its coordinates offset by no dynamic indirect matrix nor added to another stage's; post_last has bit
// n when its post matrix does, which a normalized generator's also does.
struct TexgenUse {
    uint8_t slots[SL_COMBINER_MAX_TEXGENS] = {};
    uint8_t matrix_last = 0;
    uint8_t post_last = 0;
    uint8_t count = 0;
};
TexgenUse texgen_use(const Material& material);

// An (owner, key) pair's count of sl_owner_id calls in the frame whose stamp it holds.
struct PairCount {
    uint64_t pair;
    uint32_t count;
    uint32_t stamp;
};

// A retired owner (sl_owner_retire): its generation, never 0, and the low bits of the last frame's serial that began
// or retired it.
struct Retired {
    uint64_t owner;
    uint32_t generation;
    uint32_t seen;
};

class Renderer {
  public:
    Renderer() = default;
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer() { shutdown(); }

    sl_result init(const sl_render_desc& desc);
    void shutdown();

    // ---- Game thread ----
    sl_mesh mesh_create(const sl_mesh_desc& desc);
    void mesh_release(sl_mesh mesh);
    sl_material material_create(const sl_material_desc& desc);
    void material_release(sl_material material);
    sl_texture texture_create(const sl_texture_desc& desc);
    sl_result texture_update(sl_texture texture, const void* data);
    void texture_release(sl_texture texture);
    sl_model model_create(const sl_model_desc& desc);
    void model_release(sl_model model);

    Frame* frame_begin();
    sl_view frame_view(Frame* frame, const sl_view_desc& desc);
    sl_xform xform_set(Frame* frame, uint64_t id, const sl_mat34& world, uint32_t flags, sl_xform root = {0});
    sl_result xform_set_normal(Frame* frame, sl_xform xform, const sl_mat34& normal);
    sl_result xform_set_phase(Frame* frame, sl_xform xform, float phase, float period);
    sl_result draw(Frame* frame, sl_view view, const sl_draw_desc& desc);
    sl_result instance(Frame* frame, sl_view view, const sl_instance_desc& desc);
    sl_mesh frame_mesh(Frame* frame, uint64_t id, const sl_mesh_desc& desc);
    sl_mesh frame_particles(Frame* frame, uint64_t id, const sl_particle* particles, uint32_t count);
    sl_result copy(Frame* frame, const sl_copy_desc& desc);
    sl_light frame_light(Frame* frame, const sl_light_desc& desc);
    sl_result frame_scene_light(Frame* frame, sl_view view, const sl_scene_light_desc& desc);
    // keyed: sl_owner_begin_keyed, whose owner gives ids by owner_id only.
    void owner_begin(Frame* frame, uint64_t owner, bool keyed = false);
    void owner_end(Frame* frame);
    uint64_t owner_id(Frame* frame, uint64_t key);
    sl_result owner_retire(uint64_t owner);
    sl_result xform_snap(Frame* frame, uint64_t id);
    sl_result owner_snap(Frame* frame, uint64_t owner);
    sl_result camera_cut(Frame* frame, sl_view view);
    void snap_all(Frame* frame);
    sl_result forget(uint64_t owner);
    sl_result submit(Frame* frame);
    void label(Frame* frame, uint64_t label);
    void unseen(Frame* frame, bool unseen);
    uint32_t unseen_light(Frame* frame, bool light_only);
    sl_capture* capture_take();

    // ---- Main thread ----
    sl_result present(float alpha, sl_resolved_frame* out);
    // The latest present's; false before the first.
    bool presented(Presented& out) {
        std::lock_guard presenting(present_mutex_);
        out = last_presented_;
        return has_presented_;
    }
    sl_result read_pixels(void* out, size_t capacity, uint32_t row_bytes);
    sl_result read_motion(void* out, size_t capacity, uint32_t row_bytes) {
        return out ? sink_->read_motion(out, capacity, row_bytes) : SL_ERROR_INVALID_ARGUMENT;
    }
    sl_result wait_gpu(uint64_t* gpu_ns) {
        if (gpu_ns)
            *gpu_ns = 0;
        return sink_->wait_gpu(gpu_ns);
    }
    sl_result target_size(uint32_t* width, uint32_t* height) const;
    sl_result target_layout(sl_target_layout* out) const;
    float widening() const {
        const std::shared_lock lock(sink_mutex_);
        return sink_->widening();
    }
    // sl_render_get_reach: how far outside the view the light a thing of `radius` gives may still light it; and
    // sl_render_get_shadow_throw: where a thing's shadow may fall, in its radii. As the sink had them when the frame
    // recording now began. Any thread.
    float reach(float radius) const;
    float shadow_throw(float (&way)[3]) const;
    uint32_t features() const {
        const std::shared_lock lock(sink_mutex_);
        return sink_->features();
    }
    sl_render_texture_caps texture_caps() const {
        const std::shared_lock lock(sink_mutex_);
        return sink_->texture_caps();
    }
    RaysMissing rays_missing() const {
        const std::shared_lock lock(sink_mutex_);
        return sink_->rays_missing();
    }
    // Whether the sink is the GPU sink, whose features gate the video settings (render_mark_video_settings).
    bool on_gpu() const { return on_gpu_; }
    // Live backend switch on the main thread without rebooting: creates a new GPU sink on the requested backend/driver,
    // replays all live resources and active frame slots, swaps windows and UI over, and destroys the old sink.
    sl_result switch_backend(sl_gpu_backend backend, const char* driver = nullptr);
    const char* active_driver() const {
        const std::shared_lock lock(sink_mutex_);
        return sink_ ? sink_->backend_driver() : "";
    }
    sl_gpu_backend active_backend() const {
        const std::shared_lock lock(sink_mutex_);
        return sink_ ? sink_->active_backend() : SL_GPU_BACKEND_AUTO;
    }
    bool can_fallback_to_gl() const { return on_gpu_ && init_desc_.backend == SL_GPU_BACKEND_AUTO; }
    sl_result samples(uint32_t* samples) const;
    sl_result set_samples(uint32_t samples) {
        return valid_samples(samples) ? sink_->set_samples(samples) : SL_ERROR_INVALID_ARGUMENT;
    }
    sl_result set_specialized_shaders(bool on) { return sink_->set_specialized_shaders(on); }
    sl_result set_exact_materials(bool on) { return sink_->set_exact_materials(on); }
    sl_result set_smooth_text(bool on) { return sink_->set_smooth_text(on); }
    sl_result set_smooth_cutouts(bool on) { return sink_->set_smooth_cutouts(on); }
    sl_result trace_rays(const sl_ray* rays, uint32_t count, uint32_t mask, sl_ray_hit* hits) {
        return sink_->trace_rays(rays, count, mask, hits);
    }
    sl_result set_lighting(uint32_t flags) {
        return (flags & ~lighting_flags) != 0 ? SL_ERROR_INVALID_ARGUMENT : sink_->set_lighting(flags);
    }
    static constexpr uint32_t lighting_flags =
        SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED | SL_LIGHTING_MADE_NORMALS | SL_LIGHTING_IMPROVED_EFFECTS; // render.h
    sl_result set_shadows(uint32_t level) {
        return level > SL_SHADOWS_RAYS ? SL_ERROR_INVALID_ARGUMENT : sink_->set_shadows(level);
    }
    sl_result set_reflections(uint32_t mode) {
        return mode > SL_REFLECTIONS_RAYS ? SL_ERROR_INVALID_ARGUMENT : sink_->set_reflections(mode);
    }
    // sl_render_set_texture_packs; a present takes it, or the followed window's sonar.video.texture_packs, unless
    // goldens hold packs off (hold_texture_packs_off, any thread).
    sl_result set_texture_packs(bool on);
    void hold_texture_packs_off(bool hold) { packs_held_off_.store(hold, std::memory_order_relaxed); }
    // sl_render_set_smooth_motion; each pair's match takes it, or the followed window's sonar.video.smooth_motion.
    sl_result set_smooth_motion(bool on);
    void settle_texture_packs(); // render_settle_texture_packs
    uint64_t texture_pack_find(const char* const* names, uint32_t count) { return packs_.find(names, count); }
    uint32_t texture_pack_list(sl_texture_pack_info* out, uint32_t capacity) {
        return packs_.list_packs(out, capacity);
    }
    sl_result texture_pack_add(const char* path) { return packs_.add_pack(path); }
    sl_result texture_pack_remove(const char* name) { return packs_.remove_pack(name); }
    sl_result texture_pack_set_enabled(const char* name, bool enabled) {
        return packs_.set_pack_enabled(name, enabled);
    }
    sl_result texture_pack_move(const char* name, int32_t delta) { return packs_.move_pack(name, delta); }
    sl_result texture_pack_reload() { return packs_.reload_packs(); }
    void texture_set_pack(sl_texture texture, uint64_t pack); // sl_texture_set_pack
    // sl_texture_set_names: ignored while the scene's classes are not wanted.
    void texture_set_names(sl_texture texture, const char* const* names, uint32_t count);
    // sl_render_set_mipmaps, sl_render_set_anisotropy and sl_render_set_lod_bias; a present takes them, or the followed
    // window's sonar.video.mipmaps, anisotropy and lod_bias, all three off while goldens hold them off
    // (hold_texture_detail_off, any thread). Main thread.
    sl_result set_mipmaps(bool on);
    sl_result set_anisotropy(uint32_t samples);
    sl_result set_lod_bias(float levels);
    void hold_texture_detail_off(bool hold) { detail_held_off_.store(hold, std::memory_order_relaxed); }
    void take_display_texture_detail(); // render_take_display_texture_detail
    // sl_render_set_bloom, sl_render_set_ambient_occlusion and sl_render_set_effects_tuning; a present takes them, or
    // the followed window's sonar.video.bloom and ambient_occlusion with the tuning asked, both off while goldens hold
    // them off (hold_effects_off, any thread). Main thread.
    sl_result set_bloom(sl_bloom bloom);
    sl_result set_ambient_occlusion(bool on);
    sl_result set_bounce_lighting(bool on);
    sl_result set_vibrancy(bool on);
    sl_result set_effect_params(const sl_effect_params* params);
    sl_result set_effects_tuning(const sl_effects_tuning* tuning);
    void hold_effects_off(bool hold) { effects_held_off_.store(hold, std::memory_order_relaxed); }
    void take_display_effects(); // render_take_display_effects
    void follow_display();       // render_follow_display
    sl_result set_shader_wait(bool on) {
        const std::shared_lock lock(sink_mutex_);
        return sink_->set_shader_wait(on);
    }
    sl_result save_pipelines() {
        const std::shared_lock lock(sink_mutex_);
        return sink_->save_pipelines_now();
    }
    sl_result set_scale(uint32_t scale) { return sink_->set_scale(scale); }
    sl_result set_draw_scale(uint32_t sixteenths) { return sink_->set_draw_scale(sixteenths); }
    sl_result set_dynamic_resolution(uint64_t target_ns) { return sink_->set_dynamic_resolution(target_ns); }
    void hold_whole_scale(bool hold) {
        const std::shared_lock lock(sink_mutex_);
        sink_->hold_whole_scale(hold);
    }
    void hold_exact_materials(bool hold) { sink_->hold_exact_materials(hold); }
    void hold_lighting_off(bool hold) { sink_->hold_lighting_off(hold); }
    sl_result set_aspect(uint32_t width, uint32_t height) { return sink_->set_aspect(width, height); }
    sl_result set_ui_scale(uint32_t percent) { return sink_->set_ui_scale(percent); }
    sl_result set_post(const sl_post_desc* post) {
        if (post && !valid_post(*post))
            return SL_ERROR_INVALID_ARGUMENT;
        return sink_->set_post(post ? *post : sl_post_desc{});
    }

    // ---- Any thread ----
    // A tick began at sim_ns of simulation time: frames submitted from now on are stamped with it. With latch, as in
    // deterministic mode, the presenter's pair moves up to the two latest frames, and the older of them counts as in
    // use until the next latch, so when a released resource goes, and which handle the next create gets, never
    // depends on when presents ran. Any thread; with latch, while the game records nothing.
    void tick(uint64_t sim_ns, bool latch);
    // The tick, by its simulation time, the next present's alpha is in, when that is not the latest tick begun (a
    // window presenting late); UINT64_MAX: the latest. Any thread.
    void show_tick(uint64_t sim_ns) { shown_tick_ns_.store(sim_ns, std::memory_order_release); }
    uint64_t frame_hash() const { return last_hash_.load(std::memory_order_relaxed); }
    void stats(sl_render_stats& out) const;
    // For tests: the preparation's memo's lock, which a test holds to have frames prepared as by a preparation that
    // finds the memo held.
    std::mutex& memo_lock() { return memo_.lock; }

  private:
    static constexpr uint32_t slot_count = frame_slots;
    static constexpr uint32_t none = UINT32_MAX;

    enum class Kind : uint8_t { mesh, material, texture, model };
    struct Pending {
        uint32_t id;
        Kind kind;
    };

    // The frame being recorded, when `frame` is it; counts a refused call otherwise.
    bool recording(const Frame* frame);
    // Whether a draw kept for the light alone may give it: the kit says so, or its material glows (material_glows_).
    bool may_give_light(const sl_draw_desc& desc) const;
    // Copies a checked draw that fits into the frame being recorded, from the instance `from`. With a joint map, the
    // draw's transform n is desc.xforms[joint_map[n]]. With weights_stored, its morph weights are in the frame's
    // already, as an instance's.
    void store_draw(Frame* frame, sl_view view, const sl_draw_desc& desc, const uint32_t* joint_map,
                    const DrawInstance& from, bool weights_stored);
    // Copies a checked frame mesh into the frame being recorded, with its id: the handle, or the zero handle counted
    // as an overflow.
    sl_mesh store_frame_mesh(Frame* frame, uint64_t id, const sl_mesh_desc& desc);
    // The per-frame limits a recording call can find full. The first call refused at each is named in the log, with
    // the sl_render_desc field that sets it: a port then knows which to raise without measuring.
    enum class Limit : uint8_t {
        views,
        xforms,
        draws,
        xform_refs,
        texture_refs,
        light_refs,
        morph_weights,
        lights,
        frame_meshes,
        frame_mesh_bytes,
        copies,
        snaps,
        owners,
        ordinals,
        retired,
        scene_lights,
        owner_spans,
        count
    };
    void count_overflow(Limit limit);
    // Makes room in the frame's reference lists for a draw's or an instance's transforms (refs), texture bindings,
    // lights and morph weights. The lists start at sl_render_desc's sizes and grow, at twice, when a frame needs more:
    // how many a draw names is the content's, which a port cannot know ahead. False, counted as an overflow, only when
    // a list would pass 2^30 entries or memory runs out.
    bool make_room(Frame& frame, uint64_t refs, uint64_t textures, uint64_t lights, uint64_t weights);
    void count_problem() { problems_.fetch_add(1, std::memory_order_relaxed); }
    // The plain owner whose ids the frame's id-0 transforms, frame meshes and instances take now: none outside every
    // plain owner, and past max_owner_depth, where the owner is not kept.
    OwnerEntry* id_owner(Frame& frame) const {
        const uint32_t depth = frame.owner_depth;
        const uint32_t plain = depth && depth <= caps_.owner_depth ? frame.owners[depth - 1].plain : 0;
        return plain ? &frame.owners[plain - 1] : nullptr;
    }
    // The owner's value its ids are made of: itself until it is retired (sl_owner_retire), then one of its generation.
    // With seen, its retirement is kept through the next frame (retired_).
    uint64_t owner_now(uint64_t owner, bool seen);
    // The retired owner's entry in retired_, or the empty slot where it would go.
    Retired& retired_slot(uint64_t owner);
    // Drops the retired owners no frame began since the frame before the one being recorded.
    void compact_retired();
    // Submission's derived data: decomposed transforms, joints relative to their roots, sorted ids, each
    // transform's own snap cause, the transforms that place a draw and the drawing order. Counts and logs ids set more
    // than once as the frame's problems. On a worker, or on a thread waiting for it; never on two threads for one
    // frame.
    void prepare(Frame& frame);
    static void prepare_job(void* preparation);
    // Waits for the slot's preparation, counting a wait that was needed in waits and wait_ns.
    void wait_prepared(uint32_t slot, std::atomic<uint64_t>& waits, std::atomic<uint64_t>& wait_ns);
    // Destroys released resources no frame in a slot can still use.
    void collect();
    // While the target follows a window, its sonar.video.mipmaps, anisotropy and lod_bias decide (present()).
    bool detail_follows() const;
    // At each present, after the packs: the detail asked for, or the followed window's, to the sink and the packs.
    void apply_texture_detail();
    // At each present, after the detail: the effects asked for, or the followed window's, to the sink.
    void apply_effects();
    uint64_t oldest_in_use(); // the oldest serial in a slot or latched; UINT64_MAX when none
    // Presenter: matches the pair's transforms, views and draws. prev may be null.
    void match(const Frame* prev, const Frame& cur);
    // While matching, with smooth motion on: pairs the marked 2D frame meshes (SL_DRAW_SMOOTH_2D) the id join left
    // unmatched, by place (resolve.cpp).
    void pair_by_place(const Frame& prev, const Frame& cur);
    // While matching, for a transform with a motion phase: its step, and whether its loop restarted at this pair.
    void judge_phase(const Frame& prev, const Frame& cur, uint32_t i, uint32_t p, const Trs& a, const Trs& b);
    // For a restart judge_phase found, played forward at its step before's rate: its parts in restarts_[i] and true,
    // or false to hold it.
    bool split_restart(uint32_t i, const Trs& a, const Trs& b, const MotionStep& before, float was, float is,
                       float period);
    // After matching: finds the views where most transforms jumped and snaps everything they use as AUTO_CUT.
    void detect_cuts(const Frame& cur);
    bool cut_detected(uint32_t view) const;
    // After detect_cuts, with wrap candidates: the shifts that blend their scrolls the short way (wrap_shifts_).
    void wrap_scrolls(const Frame& prev, const Frame& cur);
    // A matched transform's previous matrix, moved by its wrap shift where it has one: what its blend starts from,
    // the same picture, which the GPU sink's inputs hold too.
    sl_mat34 shifted(const sl_mat34& before, uint32_t xform) const;
    // With the render channel at debug: each unexplained snap of the pair, by its frame, cause, id and view.
    void log_unexplained(const Frame& cur) const;
    // After blending: each transform's and view's previous shown value against what the last present showed,
    // then remembers this present's. Without cpu, the transforms were not blended: it keeps only the sink's pairing.
    // Returns whether the last present showed the same current frame.
    bool track_motion(const Frame& cur, bool cpu);
    // The frame holds a copy the sink took, and no present or unpresented draw has run its copies yet.
    bool copies_pending(const Frame& frame) const;
    // Draws the slot's frame unpresented, at alpha 1 from its own record, so its copies run before a later frame binds
    // their targets. Waits for its preparation, counted with the presents'. Holding present_mutex_.
    void draw_unpresented(uint32_t slot);

    bool initialized_ = false;
    Capacities caps_;
    float snap_distance_ = 0.0f;
    // Init configuration kept so switch_backend() can construct a replacement GpuSink with identical capacities.
    sl_render_desc init_desc_{};
    sl_post_desc init_post_{};
    String init_pipeline_cache_;
    bool init_has_pipeline_cache_ = false;
    uint32_t max_meshes_ = 0;
    uint32_t max_materials_ = 0;
    uint32_t max_textures_ = 0;
    bool hash_ = false;
    // Guards live backend replacement (exclusive on main thread in switch_backend, shared on game/any-thread sink
    // calls). Lock order: sink_mutex_ -> present_mutex_ -> mutex_.
    mutable std::shared_mutex sink_mutex_;
    RenderSink* sink_ = nullptr;
    Resources resources_;
    HandlePool<Model, resource_pool_block> models_; // game thread
    Frame frames_[slot_count];

    // Game thread.
    Frame* recording_ = nullptr;
    uint64_t serial_ = 0; // the last frame begun
    Vector<uint64_t> forgets_;
    uint32_t forget_count_ = 0;
    // sl_owner_id's counts: each (owner, key) pair's calls in the frame being recorded, by open addressing on the
    // pair; an entry of an earlier frame's stamp is empty. pair_used_ entries of at most pair_limit_, half the table.
    Vector<PairCount> pair_counts_;
    uint32_t pair_stamp_ = 0;
    uint32_t pair_used_ = 0;
    uint32_t pair_limit_ = 0;
    uint32_t pair_shift_ = 64; // 64 - log2 of the table's size
    // The retired owners (sl_owner_retire), by open addressing on the owner; generation 0 is an empty slot. An owner
    // neither begun nor retired since the frame before the one being recorded is dropped when room is needed: nothing
    // drawn before it can pair with a frame after it, so it takes its own value again. retired_spare_ is the table
    // compact_retired() rebuilds into. At most retired_limit_, half the table.
    Vector<Retired> retired_;
    Vector<Retired> retired_spare_;
    uint32_t retired_count_ = 0;
    uint32_t retired_limit_ = 0;
    uint32_t retired_shift_ = 64;
    Vector<Pending> pending_;
    uint32_t pending_count_ = 0;
    bool capture_frames_ = false;   // SL_RENDER_CAPTURE_FRAMES
    bool on_gpu_ = false;           // SL_RENDER_SINK_GPU
    sl_capture* capture_ = nullptr; // the last frame's, until taken or the next submit

    // Slot roles, under mutex_. latest_[1] is the newest submitted frame, held_ the presenter's pair. latched_ is
    // the older serial of the pair the last latch took, UINT64_MAX before one; presents only move past it. A
    // present holds present_mutex_ throughout, so a latch never moves the pair it is showing.
    std::mutex present_mutex_;
    std::mutex mutex_;
    uint64_t latched_ = UINT64_MAX;
    uint32_t recording_slot_ = none;
    uint32_t latest_[2] = {none, none};
    uint32_t held_[2] = {none, none};

    // Main thread: the pair last matched, and the presenter's output.
    uint64_t matched_[2] = {0, 0}; // serials of (prev, cur); {0, 0}: nothing matched yet
    Vector<uint32_t> xform_match_; // per current transform: the previous frame's, or none
    Vector<uint8_t> xform_cause_;
    Vector<uint8_t> xform_relative_; // per current transform: matched as a joint, so it blends relative to its root
    // Per current transform: its looping motion restarted at this pair (judge_phase), so its presents between the
    // ticks hold the current pose instead of blending back across the loop (1), or show its parts (2) while
    // smooth_motion_ is on: its restarts_ entry, and restart_list_ names it, restart_count_ of them.
    Vector<uint8_t> xform_hold_;
    Vector<Restart> restarts_;
    Vector<uint32_t> restart_list_;
    uint32_t restart_count_ = 0;
    // sl_render_set_smooth_motion's, or the followed window's sonar.video.smooth_motion, as the pair's match read it.
    bool smooth_motion_asked_ = false;
    bool smooth_motion_ = false;
    // smooth_motion_ as the latest present's match took it, for submit(), which marks the frame with it (Frame::
    // smooth_2d): written by the present, read by the game thread.
    std::atomic<bool> smooth_shown_{false};
    // Each phased transform's step at the last two pairs matched, by the index of its current transform in the frame
    // whose serial is beside it; 0 for none.
    Vector<MotionStep> steps_[2];
    uint64_t step_serials_[2] = {0, 0};
    uint32_t steps_new_ = 0;    // the one this match writes
    uint32_t steps_old_ = none; // the one with the previous frame's steps; none for none
    Vector<uint32_t> view_match_;
    // Per matched view, its cameras' pair, made at the pair's first present between 0 and 1, so a pair presented only
    // at 0 or 1, as with interpolation off, makes none.
    Vector<CameraPair> camera_pairs_;
    bool cameras_paired_ = false; // camera_pairs_ holds the pair matched_ names
    // Texture scrolls that wrap (render.h, sl_draw_desc::texture_xforms): the matched SL_XFORM_LERP transforms whose
    // translation moved half a repeat or more, and per transform their wraps while wrap_scrolls reads the draws, 0
    // otherwise; then the pair's shifts (sink.hpp, Pairing).
    Vector<uint32_t> wrap_candidates_;
    uint32_t wrap_candidate_count_ = 0;
    Vector<uint8_t> xform_wrap_;
    Vector<WrapShift> wrap_shifts_;
    uint32_t wrap_shift_count_ = 0;
    // Per material by handle index, from its creation on the game thread, read for the materials of the frames the
    // presenter holds, as the sinks' mirrors are.
    Vector<TexgenUse> texgen_uses_;
    // Per material by handle index, from its creation on the game thread: 1 when its draws may give light (glows).
    Vector<uint8_t> material_glows_;
    Vector<uint32_t> view_candidates_; // per view, for cut detection: uses of transforms its previous frame had
    Vector<uint32_t> view_jumps_;      // and of those that turned or moved too far
    uint32_t snap_counts_[SL_SNAP_CAUSE_COUNT] = {};
    Vector<sl_mat34> out_xforms_;
    Vector<sl_mat34> out_normals_; // each transform's normal matrix, blended, when the current frame sets one
    Vector<sl_view_desc> out_views_;
    // Draws whose color or combiner parameters blend, matched for the pair, and what the present shows for them:
    // a copy of the current frame's draws, each blended draw's parameters in out_params_ at its own index.
    Vector<uint32_t> draw_match_; // per blended draw: the previous frame's draw it blends from
    Vector<uint32_t> blended_draws_;
    uint32_t blended_count_ = 0;
    Vector<uint8_t> draw_blends_; // per current draw: 1 when blended
    Vector<sl_resolved_draw> out_draws_;
    Vector<sl_combiner_params> out_params_;
    // Per current frame mesh: the previous frame's it matched, or none; its snap cause; and the previous frame's
    // description when matched, zeroed when not.
    Vector<uint32_t> mesh_match_;
    Vector<uint8_t> mesh_cause_;
    Vector<sl_mesh_desc> previous_meshes_;
    // The previous vertices match() makes, each mesh's at the place its data has in the current frame's mesh_data:
    // a matched particle set's records, each the previous frame's record of the particle or its own when it does not
    // blend, and a regrouped 2D mesh's vertices (resolve.cpp, regroup()).
    Vector<uint8_t> previous_made_;
    // pair_by_place()'s work: each frame mesh's only draw, by frame; its candidates in both frames with their
    // families; and which previous frame meshes a current one matched.
    struct Placed {
        uint64_t family; // resolve.cpp, place_family()
        uint32_t mesh;
    };
    Vector<uint32_t> place_draws_, prev_place_draws_;
    Vector<Placed> placed_, prev_placed_;
    Vector<uint8_t> prev_taken_;
    // What the last present showed, for motion vectors: transforms with a unique id, sorted by id, and the views.
    struct ShownXform {
        uint64_t id;
        uint32_t index; // in its frame
        sl_mat34 world; // valid while shown_worlds_
    };
    struct ShownView {
        uint64_t id;   // 0: matched by place
        uint64_t kind; // view_kind, which a view matched by place shares
        sl_camera camera;
    };
    uint64_t shown_serial_ = 0; // the current frame's serial at the last present; 0: nothing shown yet
    Vector<ShownXform> shown_xforms_;
    uint32_t shown_xform_count_ = 0;
    Vector<ShownView> shown_views_;
    uint32_t shown_view_count_ = 0;
    // The last present blended its transforms on the CPU, so shown_xforms_' worlds are what it showed. A present
    // whose sink blends on the GPU (RenderSink::blends) and which fills no out blends none: out_xforms_ then holds the
    // current frame's world matrices, once a frame (filled_serial_), and a later present that blends on the CPU
    // finds no history for its transforms.
    bool shown_worlds_ = false;
    uint64_t filled_serial_ = 0;
    // The sink's pairing (sink.hpp, Pairing): per current transform, the last present's transform it continues after
    // a new pair, and within the pair; the latter once a pair.
    Vector<uint32_t> xform_cross_;
    Vector<uint32_t> xform_same_;
    Presented last_presented_;
    bool has_presented_ = false;
    // The presenter's motion output: per transform and per view, what the last present showed and whether that
    // is the same object's history.
    Vector<sl_mat34> previous_xforms_;
    Vector<uint8_t> xform_history_;
    Vector<sl_camera> previous_cameras_;
    Vector<uint8_t> view_history_;
    // A frame drawn unpresented, resolved from its own record alone: its transforms and normal matrices, its views'
    // cameras as their previous ones, and zeros for its snaps, histories and previous frame meshes. Holding
    // present_mutex_; the presenter's arrays above are left as the last present left them.
    Vector<sl_mat34> alone_xforms_;
    Vector<sl_mat34> alone_normals_;
    Vector<sl_camera> alone_cameras_;
    Vector<uint8_t> alone_zeros_;                // as many as the most transforms, views or frame meshes
    Vector<sl_mesh_desc> alone_previous_meshes_; // all of no vertices

    // A slot's preparation, which its last submit queued.
    struct Preparation {
        Renderer* renderer = nullptr;
        Frame* frame = nullptr;
        JobGroup done;
    };
    Preparation preparations_[slot_count];
    PrepareMemo memo_;
    bool memo_enabled_ = false;
    JobSystem jobs_; // one worker, which prepares frames; after preparations_, so it stops before they go
    // reach()'s, for any thread: the sink's (RenderSink::reach) as the frame recording now began.
    std::atomic<bool> reach_lights_{false};
    std::atomic<float> reach_share_{0.0f};
    std::atomic<float> reach_way_[3] = {};
    TexturePacks packs_;
    Classes classes_;          // the scene's, while wanted; game thread
    bool packs_asked_ = false; // sl_render_set_texture_packs's; main thread
    std::atomic<bool> packs_held_off_{false};
    TextureDetail detail_asked_;   // sl_render_set_mipmaps, anisotropy and lod_bias's; main thread
    TextureDetail detail_applied_; // as the sink and the packs last had it; main thread
    std::atomic<bool> detail_held_off_{false};
    Effects effects_asked_;   // sl_render_set_bloom, ambient_occlusion and effects_tuning's; main thread
    Effects effects_applied_; // as the sink last had them; main thread
    std::atomic<bool> effects_held_off_{false};

    // Any thread.
    std::atomic<uint64_t> tick_sim_ns_{UINT64_MAX};
    std::atomic<uint64_t> shown_tick_ns_{UINT64_MAX}; // show_tick's, for the next present alone
    std::atomic<uint64_t> presents_held_{0};
    std::atomic<uint64_t> submit_sim_ns_{UINT64_MAX}; // the latest frame's tick
    std::atomic<uint64_t> last_hash_{0};
    std::atomic<uint64_t> submitted_{0};
    std::atomic<uint64_t> presented_{0};
    std::atomic<uint64_t> invalid_{0};
    std::atomic<uint64_t> problems_{0};
    std::atomic<uint64_t> overflows_{0};
    std::atomic<uint32_t> overflows_named_{0}; // a bit per Limit named in the log
    std::atomic<uint32_t> meshes_{0};
    std::atomic<uint32_t> materials_{0};
    std::atomic<uint32_t> textures_{0};
    std::atomic<uint32_t> live_models_{0};
    std::atomic<uint32_t> pending_releases_{0};
    std::atomic<uint32_t> duplicate_logs_{0}; // frames whose repeated ids were logged
    std::atomic<uint64_t> prepare_ns_{0};
    std::atomic<uint64_t> present_waits_{0};
    std::atomic<uint64_t> present_wait_ns_{0};
    std::atomic<uint64_t> begin_waits_{0};
    std::atomic<uint64_t> begin_wait_ns_{0};
    // The newest frame whose copies have run, at a present that showed it or drawn unpresented: frames up to it
    // are never drawn unpresented. Written holding present_mutex_; the game thread reads it without, for a submit
    // that need not lock.
    std::atomic<uint64_t> copied_serial_{0};
    std::atomic<uint64_t> drawn_unpresented_{0};
};

} // namespace sonar::render

namespace sonar {

// The library's renderer, for sl_shutdown: shuts it down before the window system.
void render_shutdown();
// Marks each registered sonar.video.* setting that needs an SL_RENDER_FEATURE_* bit the running sink lacks
// unavailable, and every other one available: all while stopped and on the null sink. sl_render_init and
// render_shutdown call it, and the window system after it registers the settings. Main thread.
void render_mark_video_settings();
// The goldens library's: holds the GPU sink at the whole render scale from the next present while `hold`: a followed
// window's target at the whole scale, not at the window's box, and the draw scale at its ceiling, whatever dynamic
// resolution or a fixed draw scale asks. Nothing while stopped. Any thread.
void render_hold_whole_scale(bool hold);
// The overlay's HUD: while wanted, the GPU sink times its presents with its GPU clock, as it does while dynamic
// resolution has a target, and render_gpu_frame_ns gives the latest timed present's GPU time. Kept across the
// renderer's restarts. Any thread.
void render_want_gpu_time(bool want);
bool render_gpu_time_wanted();
// The latest timed present's GPU time while the sink's GPU clock runs, for whatever reason; 0 while it does not. The
// GPU sink sets it. Any thread.
uint64_t render_gpu_frame_ns();
void render_set_gpu_frame_ns(uint64_t ns);
// The goldens library's: holds the GPU sink's native shaders at GX's exact steps while `hold`, whatever
// sonar.video.exact_materials or sl_render_set_exact_materials asks: goldens are of the Exact tier. Nothing while
// stopped. Main thread.
void render_hold_exact_materials(bool hold);
// The goldens library's: holds the GPU sink's lighting and shadows off while `hold` (sl_render_set_lighting's flags 0,
// SL_SHADOWS_OFF), whatever sonar.video.pixel_lighting, sonar.video.shadows or their calls ask, but for a run with a
// display, which releases it. Nothing while stopped. Main thread.
void render_hold_lighting_off(bool hold);
// Goldens hold texture packs off while they run, whatever sl_render_set_texture_packs or a window asks.
void render_hold_texture_packs_off(bool hold);
// Goldens hold generated mipmaps, anisotropy and the LOD bias off while they run, whatever the three calls or a
// window ask.
void render_hold_texture_detail_off(bool hold);
// Goldens' display (sl_goldens_display): asks for the bound window's sonar.video.mipmaps, anisotropy and lod_bias, as
// its bind read them, and applies them now, so the textures the game uses get their levels before the first capture,
// the first present. Nothing while stopped. Main thread.
void render_take_display_texture_detail();
// Goldens hold bloom and ambient occlusion off while they run, whatever their calls or a window ask.
void render_hold_effects_off(bool hold);
// Goldens' display (sl_goldens_display): asks for the bound window's sonar.video.bloom and ambient_occlusion, as its
// bind read them, from the next present. Nothing while stopped. Main thread.
void render_take_display_effects();
// Goldens' display (sl_goldens_display), once its frame has begun: makes the main target the display's, at its size,
// samples and video settings, now, as a player's window has them from its first frame, so the game's frames are
// submitted and their pipelines claimed under them. Nothing while stopped. Main thread.
void render_follow_display();
// Goldens' capture, before its present, while the game thread waits: with packs in use or generated mipmaps on, the
// replacements loaded and the levels staged so far are drawn from that present on, the captured frame's too
// (Sink::settle_replacements). A player's window presents every frame, each drawing those its frame was prepared
// with. Nothing while stopped. Main thread.
void render_settle_texture_packs();
// The runtime's tick boundary: stamps the frames submitted from now on with the tick's simulation time, which the
// history-gap snap compares, and in deterministic mode latches the frames in use (Renderer::tick). Any thread.
void render_tick_boundary(uint64_t sim_ns, bool latch = false);
// A window presenting late (sl_window_alpha with sonar.video.present_delay): the tick, by its simulation time, the
// next sl_render_present's alpha is in (Renderer::show_tick). Nothing while stopped. Any thread.
void render_show_tick(uint64_t sim_ns);
// What the latest sl_render_present showed (render::Presented); false before the first and while stopped. Main
// thread.
bool render_presented(render::Presented& out);
// Switches the active GPU backend live without rebooting (main thread). `driver` may name an explicit SDL_GPU driver
// ("vulkan", "direct3d12", "metal") or be null.
sl_result render_switch_backend(sl_gpu_backend backend, const char* driver = nullptr);
// Active GPU driver name ("vulkan", "direct3d12", "metal", "opengl", "opengles") or "" while stopped / on null sink.
const char* render_active_driver();
// Active GPU backend enum, or SL_GPU_BACKEND_AUTO while stopped / on null sink.
sl_gpu_backend render_active_backend();
// Whether the active GPU renderer was started in automatic backend mode and may auto-fall back to OpenGL if the
// primary backend fails to claim a window.
bool render_can_fallback_to_gl();

} // namespace sonar
