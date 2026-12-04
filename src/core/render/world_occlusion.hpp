// SPDX-License-Identifier: GPL-3.0-or-later
// The still world's baked ambient occlusion (sonar.video.ambient_occlusion): each vertex's openness under the world's
// triangles around it, baked on a worker of its own once a scene is seen and kept on disk by its content, which the
// GPU sink's rigid draws of the still world read by their vertex's index (material_lowering.hpp,
// ShaderVariant::occlusion) and multiply their ambient light by.
//
// Placements. The game thread walks each classed frame's draws (submit). A still draw of the world (SL_DRAW_STATIC,
// the world's class, a view lights_view takes) is a placement, keyed by its first transform's id, its mesh and its
// range, and found again by that key in the frames after. A placement takes part as a receiver, the sink's draws of it
// reading the occlusion (occlusion_receives), and as an occluder, its triangles stopping rays (occlusion_solid, and
// DrawClass::occludes without DrawClass::layer), or stopping them where its alpha test passes (occlusion_cut, as its
// CutFn finds it at its capture: its texture's alpha at the hit's coordinates times its vertices' and its constant, by
// the test rays shadow by, ray_cutouts.hpp). Once settle_submits submits have passed since its first sight, the
// vertices its range names, the lowest to the highest (its span), and its triangles are copied from the mesh, under a
// budget of elements a submit, and its parts turn on, each staying on. A cut-out's alpha is taken as at its capture. A
// placement whose transform moves from where it was first seen (its translation by more than a tenth of a meter, or of
// a unit without one, or its other parts by more than a hundredth) leaves for good, its occlusion fading out: a door, a
// platform or a turning prop occludes nothing; most move before they settle and never take part.
//
// Groups. The placements seen together are one world: a frame's placements join the group it shows most of (a few of
// another's, a model two worlds share, join none), and groups a frame shows enough of become one. The current group,
// the one seen last, is baked; its placements stay while their meshes do, seen or not, so that what was seen of the
// world stays in it whatever the view. Another group's placement unseen for unseen_limit submits, or one whose mesh is
// released, is dropped.
//
// Bakes. Once the current group changed (a part turned on, an occluder left, groups met or another became current)
// and nothing changed for quiet_submits submits, every placement due captured, the worker takes the group's
// placements: it turns each new one's vertices into the world, decides the side each triangle shows (its vertices'
// normals, or for one without them the side the group's meshes' normals face with their winding by most of their area
// at its first bake, flipped for a mirrored transform or a cull of the front), and finds each receiver's record. A
// receiver's key is the hash of the bake's settings, its triangles in the world and the sides they show; its
// neighbors are the occluders whose boxes come within the bake's reach of its own. A record (records_a_key a key, the
// newest first) holds the values baked with the neighbors it names; it fits a receiver whose neighbors are all among
// them and none of whose others left (moved away, and not seen again). A receiver whose shown record fits is left; else
// the newest record that fits is read; else it is baked against one scene of the occluders (occlusion_bake.hpp), the
// one the game thread holds where the occluders are the same, and a record made. So a placement baked once reads its
// values wherever it is seen again, in this run or the next; it bakes again only for a neighbor it was baked without.
// Each group logs its first bake that baked or read any at info, the rest at debug.
//
// Settings. With the world's meter (sl_render_desc::world_meter), rays reach 1.5 m, 16 a point, 0.75 m apart, 32 a
// triangle at most, starting 2.5 cm off the surface; without it, a 64th of the first bake's largest box side, half
// that apart, a 60th off. They are fixed at the first bake after configure(), so that the keys stay.
//
// Words. Each baked placement holds a region of the words: one a vertex of its span, the vertex's openness in
// 65535ths in the low half and the openness shown before in the high half. Word 0 is open, 0xFFFFFFFF. A draw's word
// (submit's words) is its placement's region less the span's lowest vertex and the draw's base, wrapped to 24 bits,
// with its fade, 1 to 255, in the high 8 bits; 0 where it reads none. The fade rises over fade_ms once the draw's
// pipeline with the occlusion is made (ReadyFn), so a bake fades in, a new bake fades from the values shown, a moved
// placement fades back to open, and none pops. A region is freed free_delay submits after its last use, past the
// frames still drawn with it.
//
// Characters. A character near the cameras (sl_frame::contacts, an owner's draws) takes one openness a submit, which
// the sink multiplies its ambient light by (characters()): the last bake's occluders' (a scene of them is built at each
// bake where they changed, and kept), seen from its box's center by character_rays rays about +Y, the same at every
// submit, as a vertex's (openness_above). The value shown moves toward it by at most the whole of it over fade_ms, so
// that none pops; a contact the classes fade out (FrameContact::fade) takes as much less of it.
//
// Disk. <directory>/<sequence, 16 hex digits>.slao, a pack of the records a bake made (docs/file-formats.md): "SLAO",
// the format version, the entries', the neighbors' and the values' counts (u32 each), then each entry's key (u64),
// first neighbor, neighbor count, first value and value count (u32 each), then the neighbors' contents (u64 each), then
// the values (u16 each), then sl_hash_xxh3 of everything before it. Read once, at the first bake, into an index; a
// damaged pack or one of a later version is skipped, one of an earlier version removed. Written after a bake that baked
// any; the oldest packs are removed while all of them hold more than directory_limit. Without a folder the records are
// kept in memory. The values depend on nothing but the triangles, so they hold for any GPU, and deleting them costs
// only bakes. A goldens run's bakes (submit's wait) neither read them nor write them, and take each placement at its
// first sight.
//
// Threads: the game thread, but read() and version() on any thread; the bake on the object's own worker, which
// touches only what a job snapshot hands it.
#pragma once

#include "render/frame.hpp"
#include "render/occlusion_bake.hpp"
#include "render/ray_cutouts.hpp"
#include "render/ray_place.hpp"
#include "render/sink.hpp"

#include "fs/path.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/jobs.hpp>
#include <sonar/base/vector.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>

namespace sonar::render {

// A draw's part in the occlusion, as the sink finds it: it reads it (its pipeline can), its triangles stop rays, or
// they stop them where its alpha test passes, as CutFn finds at its capture.
constexpr uint32_t occlusion_receives = 1, occlusion_solid = 2, occlusion_cut = 4;

// A draw, as the sink gives it to submit: its parts, and the vertex its vertex index counts from (the draw's base
// vertex where the vertex index counts it, else 0).
struct OcclusionDraw {
    uint32_t flags;
    uint32_t base;
};

// A cut-out draw's part as an occluder, as the sink finds it at its capture (WorldOcclusion::CutFn): its cover
// (cutout_draw_cover): opaque or cutout_whole stop rays as a solid draw's, cutout by its record, any other none. For
// cutout, its record (cutout_draw_record), whose mask is 0 with mask's words or hit_none without, and the places of
// its mesh unused.
struct OcclusionCut {
    RayCover cover = RayCover::cutout_unseen;
    CutoutRecord record{};
    const uint32_t* mask = nullptr;
    uint32_t mask_words = 0;
};

struct ContactUniforms;

// Contacts (sl_frame::contacts): the characters near the cameras darken the ambient light of the still world's
// receivers near them as a sphere's occlusion does, each by the ellipsoid in its box, so that no two presents differ
// but by where the characters stand. At a point with normal n, a contact with center c and half sides h gives
// occ = max(0, cos) / d^2 in its unit sphere's space, where d is the distance to c over h and cos the angle between n
// and the way to c there, up to 1, faded out as d reaches 4; the ambient light keeps 1 - strength * occ of each.
constexpr float contact_strength = 0.8f;

// Places the current frame's contacts at a present, an owner's between its place in previous and in current by alpha
// (sl_resolved_frame::alpha): one in current alone fades in by alpha, one in previous alone fades out, and one that
// moved further than four times its largest half side between them is at its current place. Owner 0 is current's
// alone. previous null: as current holds them. False when out of memory.
bool place_contacts(const Frame& current, const Frame* previous, float alpha, Vector<FrameContact>& out);
// The block of a view of the world (eye from world view) with count contacts, at most max_contacts of them. A view
// whose eye from world cannot be inverted has count 0.
void contact_uniforms(const sl_mat34& view, const FrameContact* contacts, uint32_t count, ContactUniforms& out);

class WorldOcclusion {
  public:
    // Whether the pipeline that reads the occlusion is made for a draw, so that its fade may rise.
    using ReadyFn = bool (*)(void* user, uint32_t draw);
    // A cut-out draw's part as an occluder (occlusion_cut), asked once, at its capture; the words it points to are
    // copied.
    using CutFn = void (*)(void* user, uint32_t draw, OcclusionCut& out);
    // Hands the words, count of them, the version they are at and the clears before them.
    using ReadFn = void (*)(void* user, const uint32_t* words, uint32_t count, uint64_t version, uint64_t clears);

    WorldOcclusion() = default;
    ~WorldOcclusion();
    WorldOcclusion(const WorldOcclusion&) = delete;
    WorldOcclusion& operator=(const WorldOcclusion&) = delete;

    // Before the first submit: the folder its packs are kept in, none for null or empty, and the world's meter, 0 for
    // none.
    void configure(const char* directory, float meter);
    // Walks the frame's draws, adopts a bake done and starts one due, and writes each draw's word into words
    // (draw_count of them, draws as many). wait: a goldens run's, which captures without a budget, bakes on this
    // thread as soon as anything changed and shows the result at once. user: ready's and cut's; cut null: a cut-out
    // stops no ray.
    void submit(const Frame& frame, const Resources& resources, const OcclusionDraw* draws, bool wait, ReadyFn ready,
                CutFn cut, void* user, uint32_t* words);
    // Each of count contacts' openness under the world's occluders, into out in 65535ths, as the characters' header
    // above has it; 65535 for owner 0's, whose draws are not told apart. After submit, with its wait.
    void characters(const FrameContact* contacts, uint32_t count, bool wait, uint16_t* out);
    // Forgets every placement and region and waits for a bake running, keeping the settings and the records; the words
    // are word 0 alone.
    void clear();
    // Waits for a bake running and stops the worker; clear() follows.
    void stop();
    // Whether it holds a placement or a region.
    bool empty() const { return placements_.empty() && words_.size() <= 1; }
    // Changes whenever the words change. Any thread.
    uint64_t version() const { return version_.load(std::memory_order_acquire); }
    // Counts the clears, so that words a submit wrote can be told from the regions of another set. Any thread.
    uint64_t clears() const { return clears_.load(std::memory_order_acquire); }
    // Calls fn with the words under the lock that their changes take. Any thread.
    void read(ReadFn fn, void* user) const;

    // The receivers' values baked and read since configure(), for tests.
    uint64_t baked() const { return baked_; }
    uint64_t read_count() const { return read_; }

    // A submit's limits.
    static constexpr uint32_t capture_budget = 4096; // elements copied a submit, past the first placement's
    static constexpr uint32_t settle_submits = 45;   // from a placement's first sight to its capture
    static constexpr uint32_t quiet_submits = 15;
    static constexpr uint32_t group_least = 8;   // a group's placements a frame shows to count, or an 8th of them
    static constexpr uint32_t gone_limit = 4096; // the contents of the occluders that left, kept
    static constexpr uint32_t free_delay = 16;
    static constexpr uint32_t evict_every = 64;
    static constexpr uint32_t unseen_limit = 3600; // submits a placement is kept unseen
    static constexpr uint32_t span_limit = 1u << 20;
    static constexpr uint32_t region_limit = 1u << 24; // the words a place reaches
    static constexpr uint64_t fade_ms = 600;
    static constexpr uint64_t directory_limit = uint64_t{32} << 20;
    static constexpr uint32_t character_rays = 16;

    struct Shape;
    struct Mask;
    struct Placement;
    struct Job;

  private:
    struct DrawCache {
        uint64_t key;
        uint32_t placement; // UINT32_MAX: none
    };
    struct Range {
        uint32_t first, count;
    };
    struct DelayedFree {
        Range range;
        uint64_t submit;
    };
    struct Shown {
        uint64_t owner;
        float open;
    };
    struct GroupTally {
        uint32_t group, count;
    };

    uint32_t add(const Frame& frame, uint32_t draw, uint64_t key);
    bool capture(const Frame& frame, const Resources& resources, uint32_t draw, Placement& p, bool holes, CutFn cut,
                 void* user);
    void capture_cut(const Mesh& mesh, uint32_t lowest, const OcclusionCut& cut, Shape& s);
    Mask* keep_mask(const uint32_t* words, uint32_t count);
    void drop_shape(Shape* s);
    void start_job(bool wait);
    void adopt();
    uint32_t allocate(uint32_t count);
    void free_later(Range range);
    void free_due();
    void fade_out(Placement& p);
    void release_movers();
    void evict(const Frame& frame, const Resources& resources);
    void delete_shapes();

    Vector<Placement*> placements_;
    HashMap<uint64_t, uint32_t> index_; // key to placements_
    Vector<DrawCache> draw_cache_;      // by draw, the last submit's
    HashMap<uint64_t, Mask*> masks_;    // the cut-outs' masks, by their hash, shared by their shapes
    // The words, the first open; the free ranges by first; and those freed once the frames drawn with them are done.
    Vector<uint32_t> words_;
    Vector<Range> free_;
    Vector<DelayedFree> delayed_;
    mutable std::mutex mutex_; // the words' changes and read()
    std::atomic<uint64_t> version_{1};
    std::atomic<uint64_t> clears_{0};

    fs::PathBuf directory_;
    float meter_ = 0.0f;
    uint64_t submits_ = 0;
    uint64_t last_change_ = 0; // the submit that last changed the current group
    uint64_t last_ns_ = 0;
    bool changed_ = false;

    // The groups: the current one, the last made and the last logged; a submit's placements by group and those new to
    // any; and the contents of the occluders that left.
    uint32_t current_group_ = 0, groups_ = 0, logged_group_ = 0;
    Vector<GroupTally> tally_;
    Vector<uint32_t> fresh_;
    Vector<uint64_t> gone_;
    uint64_t baked_ = 0, read_ = 0;

    // The characters': the last bake's scene of the occluders and its reach, and by owner the openness shown.
    OcclusionScene scene_;
    float scene_radius_ = 0.0f;
    Vector<Shown> shown_, shown_next_;
    uint64_t characters_ns_ = 0;

    JobSystem worker_;
    JobGroup group_;
    Job* job_ = nullptr; // the bake's state, kept between bakes for its index and settings
    bool running_ = false;
    bool logged_ = false;
};

} // namespace sonar::render
