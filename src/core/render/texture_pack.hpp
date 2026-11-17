// Dolphin's texture packs (rendering.md, Texture replacement): the index of the packs of the game's ID in
// user:textures, the loads of their files off the game's thread, the cache of loaded replacements, and their
// delivery to the sink at each frame submit.
//
// Threads: set() and set_levels() on the main thread; find(), texture_made(), texture_released(), follow_packs() and
// deliver() on the game thread; the index and the loads on the packs' own jobs, started when packs first turn on;
// generation and stats on any thread. With packs off, a submit costs one check of what waits and two atomic loads, and
// a release one check.
#pragma once

#include "render/sink.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/jobs.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include <atomic>
#include <cstdint>
#include <mutex>

namespace sonar::render {

// The game's ID packs are found by (sl_init_desc.game_id), copied; NULL clears it. False, clearing it, for an ID that
// is not 1 to 15 ASCII letters and digits, which name a folder. sl_init and sl_shutdown, outside sl_render_init and
// sl_render_shutdown.
bool texture_pack_set_game_id(const char* id);

// sl_texture_pack_generation: 0 while no pack is in use. Any thread.
uint32_t texture_pack_generation();

// A pack entry's parts: the generation of the packs it is of, in its top 32 bits; the GX format its name ends in,
// 0 to 14, or 255, in the next 8; and its file's index + 1 in the low 24.
inline uint32_t texture_pack_entry_generation(uint64_t entry) { return static_cast<uint32_t>(entry >> 32); }

class TexturePacks {
  public:
    static constexpr uint64_t cache_bytes = uint64_t{256} << 20; // loaded replacements kept
    static constexpr uint64_t frame_bytes = uint64_t{8} << 20;   // delivered at one submit, past the first
    static constexpr uint32_t max_side = 16384;                  // the largest texture a device must take
    static constexpr uint32_t max_files = (1u << 24) - 2;        // an index's files

    TexturePacks() = default;
    TexturePacks(const TexturePacks&) = delete;
    TexturePacks& operator=(const TexturePacks&) = delete;
    ~TexturePacks() { shutdown(); }

    // sl_render_init, with the sink replacements go to. Starts nothing.
    void init(RenderSink& sink) { sink_ = &sink; }
    // sl_render_shutdown, with the game's thread done: packs off, every job finished, everything freed, the
    // summary logged.
    void shutdown();

    // Main thread: sl_render_set_texture_packs. On, a job indexes the packs and then makes the generation nonzero;
    // off, the index goes and the generation reads 0 at once.
    void set(bool on);
    bool on() const { return on_; }
    // Main thread, at each present: sonar.video.mipmaps (17b). On, a replacement of one level is given the rest on
    // its load's worker (texture_levels.hpp). A change while a pack is in use changes the generation, so every
    // texture is looked up again and its replacement loaded again, with or without levels.
    void set_levels(bool on);

    // Game thread: sl_texture_pack_find.
    uint64_t find(const char* const* names, uint32_t count);
    // A texture made while a pack is in use, copy targets not counted.
    void count_made() { made_.fetch_add(1, std::memory_order_relaxed); }
    // A texture given an entry of the packs in use, at its make or since (sl_texture_set_pack): its replacement's
    // load is asked for, unless it is loaded or refused already, and it waits for it.
    void texture_made(uint32_t id, const Texture& texture, uint64_t serial);
    // A texture released: a replacement it waits for is dropped.
    void texture_released(uint32_t id) {
        if (!waiting_.empty())
            drop(id);
    }
    // At a submit, before its frame is prepared: follows a change of the packs in use, so that frame draws no
    // replacement of packs no longer in use.
    void follow_packs() {
        if (const uint32_t generation = texture_pack_generation(); generation != loads_generation_)
            follow(generation);
    }
    // At the submit of frame `serial`: takes finished loads, and hands the sink the replacements of the textures
    // that wait for them, at most frame_bytes of them past the first.
    void deliver(RenderSink& sink, uint64_t serial) {
        if (waiting_.empty() && loading_ == 0 && loads_generation_ == texture_pack_generation())
            return;
        deliver_loads(sink, serial);
    }

    // Any thread: the pack_* fields of sl_render_stats.
    void stats(sl_render_stats& out) const;

  private:
    struct Index;
    struct Request {
        uint32_t file;
        uint32_t generation;
        uint32_t width, height; // the game's texture's, which the replacement's size is checked against
    };
    struct Completion {
        uint32_t file = 0;
        uint32_t generation = 0;
        bool ok = false;
        bool made = false; // its levels past the first made (set_levels)
        sl_texture_format format = SL_TEXTURE_RGBA8;
        uint32_t width = 0, height = 0, levels = 0;
        Vector<uint8_t> bytes;
    };
    enum class State : uint8_t { loading, ready, refused };
    struct Load {
        State state = State::loading;
        uint8_t gx_format = 255;
        sl_texture_format format = SL_TEXTURE_RGBA8;
        uint32_t width = 0, height = 0, levels = 0;
        bool made = false;
        uint32_t users = 0;     // textures waiting for it
        uint64_t last_used = 0; // the serial it was last asked for or delivered at
        Vector<uint8_t> bytes;
    };
    struct Waiting {
        uint32_t id;
        uint32_t file;
        uint64_t serial; // the frame begun last when the texture was made
        uint8_t gx_format;
    };
    // Per GX format, 0 to 14, then the rest: what the log's summary gives.
    struct Counts {
        uint32_t found = 0, loaded = 0, refused = 0, replaced = 0;
    };

    static void index_job(void* self) { static_cast<TexturePacks*>(self)->build_index(); }
    static void load_job(void* self) { static_cast<TexturePacks*>(self)->run_loads(); }
    void build_index();
    void run_loads();
    // On a worker: reads and checks the replacement at path, its levels into *out, those past the first made when it
    // has one and make_levels is set.
    void load(const char* path, const Request& request, bool make_levels, Completion* out) const;
    bool start_jobs(); // main thread
    void drop(uint32_t id);
    void deliver_loads(RenderSink& sink, uint64_t serial);
    // The game thread's loads, waits and requests, emptied for the generation now in use, and the replacements
    // delivered taken back from the sink.
    void follow(uint32_t generation);
    void evict();
    void log_summary();

    RenderSink* sink_ = nullptr;
    bool on_ = false; // main thread

    // Under mutex_: the index in use, what the jobs are asked for, and their results.
    mutable std::mutex mutex_;
    Index* index_ = nullptr;
    // Counts set() calls and shutdown; an index job installs only the latest's, and its walk stops once it is
    // stale. Changed under mutex_, read anywhere.
    std::atomic<uint64_t> index_serial_{0};
    bool stopping_ = false;
    bool levels_ = false; // set_levels: of the index's generation
    char game_id_[16] = {};
    Vector<Request> requests_;
    size_t next_request_ = 0;
    uint32_t loaders_ = 0; // load jobs running
    Vector<Completion> completions_;
    JobSystem jobs_;
    JobGroup group_;
    bool jobs_started_ = false; // main thread

    // Game thread.
    uint32_t loads_generation_ = 0;
    HashMap<uint32_t, Load> loads_; // by file
    Vector<Waiting> waiting_;
    uint32_t loading_ = 0;   // loads asked for and not taken back
    bool delivered_ = false; // a replacement went to the sink since the last follow()
    uint64_t cached_bytes_ = 0;
    Vector<Completion> taken_;
    Counts counts_[16];

    // Any thread: sl_render_stats.
    std::atomic<uint32_t> files_{0};
    std::atomic<uint64_t> made_{0}, found_{0}, loads_done_{0}, refused_{0}, replaced_{0}, wait_frames_{0};
    std::atomic<uint32_t> wait_most_{0};
    std::atomic<uint64_t> cached_{0};
    mutable std::atomic<uint64_t> mipmapped_{0}, levels_ns_{0}; // loads given levels, and the time it took
    uint64_t logged_mipmapped_ = 0, logged_levels_ns_ = 0;      // game thread: what log_summary gave last
};

} // namespace sonar::render
