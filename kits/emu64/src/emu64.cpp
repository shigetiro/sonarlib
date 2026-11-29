// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's entry points (emu64.h): the kit's parts for one emu64, and each task as emu64_init and emu64_taskstart run
// it, through the replay (replay.hpp) into the recorder (record.hpp).
#include <sonar/kit/emu64/emu64.h>

#include "compile.hpp"
#include "material.h"
#include "record.hpp"
#include "replay.hpp"
#include "texture.h"

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include "texture.hpp"

#include <cstdint>
#include <cstring>

namespace {

using namespace sonar::emu64;

// The renderer held for a task's render calls (render.h): a task waits for no other thread, and its one callback, a
// port's memory map, turns an address into a pointer.
struct TaskHold {
    TaskHold() { sl_render_hold_begin(); }
    ~TaskHold() { sl_render_hold_end(); }
    TaskHold(const TaskHold&) = delete;
    TaskHold& operator=(const TaskHold&) = delete;
};

// The textures, released by their destructor.
struct Textures {
    Textures() : textures(sl_emu64_textures_create()) {}
    ~Textures() { sl_emu64_textures_destroy(textures); }
    Textures(const Textures&) = delete;
    Textures& operator=(const Textures&) = delete;

    sl_emu64_textures* textures;
};

// The materials on the textures, released by their destructor.
struct Materials {
    explicit Materials(sl_emu64_textures* textures) : materials(sl_emu64_materials_create(textures)) {}
    ~Materials() { sl_emu64_materials_destroy(materials); }
    Materials(const Materials&) = delete;
    Materials& operator=(const Materials&) = delete;

    sl_emu64_materials* materials;
};

// The counts of a task's views by kind (core's sl_view_ids), freed by their destructor.
struct ViewIds {
    ViewIds() : ids(sl_view_ids_create()) {}
    ~ViewIds() { sl_view_ids_destroy(ids); }
    ViewIds(const ViewIds&) = delete;
    ViewIds& operator=(const ViewIds&) = delete;

    sl_view_ids* ids;
};

} // namespace

uint64_t sl_emu64_part(uint64_t owner, uint32_t part) { return sl_id_make(owner, part); }

// The parts in the order create makes them, which their destructors release in reverse.
struct sl_emu64 {
    explicit sl_emu64(uint32_t flags)
        : materials(textures.textures), cache(ranges), replay(materials.materials, textures.textures, cache) {
        cache.set_validate((flags & SL_EMU64_VALIDATE) != 0);
    }

    Textures textures;
    Materials materials;
    StaticRanges ranges;
    ProgramCache cache;
    Replay replay;
    ViewIds view_ids;
    sonar::Vector<uint64_t> forgets; // the owners the next task forgets, in the order queued
    sonar::Vector<uint64_t> snaps;   // the owners the next task's frame snaps, in the order queued
    bool snap_all = false;           // the next task's frame snaps everything
    bool snap_lights = false;        // the next task's lights snap
    sl_emu64_stats stats{};          // the counts the kit adds up; get_stats takes the cache's from the cache
    bool clears = false;             // set_clear was called: each task's first view clears to these
    sl_vec4 clear_color{};
    float clear_depth = 1.0f;
    const void* (*memory)(void*, uint32_t, size_t) = nullptr; // set_memory's, for the GX lists the game builds
    void* memory_user = nullptr;
};

sl_emu64* sl_emu64_create(const sl_emu64_desc* desc) {
    sl_emu64_desc scratch;
    if (desc && !(desc = SL_SIZED_READ(sl_emu64_desc, desc, &scratch)))
        return nullptr;
    const uint32_t flags = desc ? desc->flags : 0;
    sl_emu64* emu = sonar::mem_new<sl_emu64>(flags);
    if (!emu)
        return nullptr;
    if (!emu->textures.textures || !emu->materials.materials || !emu->view_ids.ids) {
        sonar::mem_delete(emu);
        return nullptr;
    }
    emu->textures.textures->ranges = &emu->ranges;
    emu->textures.textures->validate = (flags & SL_EMU64_VALIDATE) != 0;
    return emu;
}

void sl_emu64_destroy(sl_emu64* emu) {
    if (emu)
        sonar::mem_delete(emu);
}

void sl_emu64_static_range(sl_emu64* emu, const void* begin, const void* end) {
    const auto b = reinterpret_cast<uintptr_t>(begin), e = reinterpret_cast<uintptr_t>(end);
    if (!emu || !begin || !end || b >= e)
        return;
    if (!emu->ranges.add(b, e))
        ++emu->stats.refused;
}

void sl_emu64_written(sl_emu64* emu, const void* begin, const void* end) {
    const auto b = reinterpret_cast<uintptr_t>(begin), e = reinterpret_cast<uintptr_t>(end);
    if (!emu || !begin || !end || b >= e)
        return;
    emu->cache.mark_written(b, e);
    forget_texels(*emu->textures.textures, b, e);
}

void sl_emu64_task(sl_emu64* emu, sl_frame* frame, const sl_emu64_gfx* gfx) {
    if (!emu || !frame || !gfx)
        return;
    const TaskHold hold;
    sl_emu64_stats& s = emu->stats;
    // The marks queued: the forgets, then the owner snaps, then the snap-all.
    for (const uint64_t owner : emu->forgets)
        if (sl_owner_forget(owner) != SL_OK)
            ++s.refused;
    emu->forgets.clear();
    for (const uint64_t owner : emu->snaps)
        if (sl_owner_snap(frame, owner) != SL_OK)
            ++s.refused;
    emu->snaps.clear();
    if (emu->snap_all)
        sl_frame_snap_all(frame);
    emu->snap_all = false;

    // A task is one of emu64's frames, and starts with emu64_init.
    sl_emu64_materials_frame(emu->materials.materials);
    sl_emu64_textures_frame(emu->textures.textures);
    sl_emu64_materials_reset(emu->materials.materials);
    sl_emu64_textures_reset(emu->textures.textures);
    emu->replay.reset();
    emu->cache.begin_task();

    // emu64_taskstart.
    Recorder recorder(frame, emu->textures.textures, emu->view_ids.ids);
    recorder.set_widening(sl_render_get_widening());
    recorder.set_memory(emu->memory, emu->memory_user);
    if (emu->clears)
        recorder.set_clear(emu->clear_color, emu->clear_depth);
    if (emu->snap_lights)
        recorder.set_snap_lights();
    emu->snap_lights = false;
    // The game writes no memory while its task runs, so a tile's texels find the texture a draw of the task found.
    emu->textures.textures->in_task = true;
    if (!emu->replay.run(gfx, recorder))
        ++s.refused;
    emu->textures.textures->in_task = false;
    recorder.finish();

    const ReplayCounts& run = emu->replay.counts();
    const RecordCounts& recorded = recorder.counts();
    s.vertex_holes += run.holes;
    s.cpu_draws += run.cpu_draws;
    s.refused +=
        uint64_t{run.aborts} + run.bounds + run.list_overflows + run.past_entries + run.unremembered + recorded.refused;
    s.view_overflows += recorded.views_over;
    s.strays += uint64_t{recorded.stray_closes} + recorded.stray_parts + recorded.stray_anchors + recorded.open_owners;
    s.instances = recorded.instances;
}

void sl_emu64_forget(sl_emu64* emu, uint64_t owner) {
    if (!emu || owner == 0)
        return;
    // An owner the queue cannot hold is forgotten at once.
    if (!emu->forgets.push_back(owner) && sl_owner_forget(owner) != SL_OK)
        ++emu->stats.refused;
}

void sl_emu64_snap(sl_emu64* emu, uint64_t owner) {
    if (emu && !emu->snaps.push_back(owner))
        ++emu->stats.refused;
}

void sl_emu64_snap_all(sl_emu64* emu) {
    if (emu)
        emu->snap_all = true;
}

void sl_emu64_snap_lights(sl_emu64* emu) {
    if (emu)
        emu->snap_lights = true;
}

void sl_emu64_set_clear(sl_emu64* emu, uint32_t rgba, uint32_t z) {
    if (!emu)
        return;
    const auto byte = [rgba](int shift) { return static_cast<float>((rgba >> shift) & 0xFFu) / 255.0f; };
    emu->clears = true;
    emu->clear_color = sl_vec4{byte(24), byte(16), byte(8), byte(0)};
    emu->clear_depth = static_cast<float>(z > 0xFFFFFFu ? 0xFFFFFFu : z) / static_cast<float>(0xFFFFFFu);
}

void sl_emu64_set_memory(sl_emu64* emu, const void* (*memory)(void* user, uint32_t address, size_t size), void* user) {
    if (!emu)
        return;
    emu->memory = memory;
    emu->memory_user = user;
}

void sl_emu64_refresh(sl_emu64* emu) {
    if (emu) {
        emu->cache.rehash();
        forget_statics(*emu->textures.textures);
    }
}

sl_result sl_emu64_get_stats(const sl_emu64* emu, sl_emu64_stats* out) {
    if (!out || !SL_SIZED_CHECK(sl_emu64_stats, out))
        return SL_ERROR_INVALID_ARGUMENT;
    // Field by field into zeros: a copy of the object's stats would hand out the bytes after struct_size, padding
    // that nothing initialized.
    sl_emu64_stats stats;
    std::memset(static_cast<void*>(&stats), 0, sizeof stats);
    stats.struct_size = sizeof stats;
    if (emu) {
        const sl_emu64_stats& kept = emu->stats;
        stats.compiles = emu->cache.compiled();
        stats.recompiles = emu->cache.recompiled();
        stats.vertex_holes = kept.vertex_holes;
        stats.list_holes = emu->cache.transients();
        stats.cpu_draws = kept.cpu_draws;
        stats.refused = kept.refused;
        stats.view_overflows = kept.view_overflows;
        stats.strays = kept.strays;
        stats.programs = static_cast<uint32_t>(emu->cache.size());
        stats.instances = kept.instances;
    }
    SL_SIZED_WRITE(sl_emu64_stats, out, stats);
    return emu ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}
