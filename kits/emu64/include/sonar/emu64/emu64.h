/* emu64's entry points on the kit (rendering.md, Retained models). One object holds the kit's materials, textures,
   static ranges, program cache and replay, and records each of emu64's tasks into a frame, for the port's emu64 glue
   to call from emu64's entry points. It is made and destroyed while the render module runs, whose materials,
   textures and models it makes. A NULL emu is ignored. Game thread, as the render module's frames are. */
#ifndef SONAR_EMU64_EMU64_H
#define SONAR_EMU64_EMU64_H

#include <sonar/base/config.h>
#include <sonar/emu64/gfx.h>
#include <sonar/render.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

typedef struct sl_emu64 sl_emu64;

/* The owner of part `part` of an owner (gfx.h, SL_EMU64_TAG_PART), by which a port forgets or snaps the part. */
static inline uint64_t sl_emu64_part(uint64_t owner, uint32_t part) { return sl_id_make(owner, part); }

#define SL_EMU64_VALIDATE 0x1u /* every use of a program hashes its ranges again (step 4a) */

typedef struct sl_emu64_stats {
    uint64_t compiles;                 /* lists compiled, again included */
    uint64_t recompiles;               /* of those, after a write or a changed hash */
    uint64_t vertex_holes, list_holes; /* replayed: G_VTX read at replay, and lists compiled transiently */
    uint64_t cpu_draws;                /* draws worked out on the CPU, as set_position draws them (step 4a) */
    uint64_t refused;                  /* step 4's other counts: aborts, bounds, stack overflows, loads past 127 */
    uint64_t view_overflows;           /* views past max_views */
    /* closes with nothing open, part markers outside every owner or out of range, and owners and parts left open at
       a task's end, which the recorder closes */
    uint64_t strays;
    uint32_t programs;  /* alive */
    uint32_t instances; /* recorded by the last task */
} sl_emu64_stats;

/* Its own materials and textures objects, as emu64_init leaves them. NULL when out of memory. */
SL_API sl_emu64* sl_emu64_create(uint32_t flags);
SL_API void sl_emu64_destroy(sl_emu64* emu);
/* Lists and vertices in [begin, end) are static: the executable's read-only and initialized
   data, and each range emu64_texture_cache_data_entry_set registers. */
SL_API void sl_emu64_static_range(sl_emu64* emu, const void* begin, const void* end);
/* The game wrote static data in [begin, end): programs that read it compile again at their next use. */
SL_API void sl_emu64_written(sl_emu64* emu, const void* begin, const void* end);
/* emu64_init then emu64_taskstart: records the lists from gfx on into frame. */
SL_API void sl_emu64_task(sl_emu64* emu, sl_frame* frame, const sl_emu64_gfx* gfx);
/* The owner is gone: sl_xform_forget(owner) before the next task. */
SL_API void sl_emu64_forget(sl_emu64* emu, uint64_t owner);
/* The owner jumped: sl_owner_snap(owner) in the next task's frame. A refusal, or a queue that cannot grow, counts
   in refused. */
SL_API void sl_emu64_snap(sl_emu64* emu, uint64_t owner);
/* Nothing blends in the next task's frame: sl_frame_snap_all. */
SL_API void sl_emu64_snap_all(sl_emu64* emu);
/* GXSetCopyClear's colour (R in bits 24 to 31, then G, B, A) and depth (24 bits, 0xFFFFFF far): the first view
   each later task adds clears to them, colour and depth. Until it is called, no view clears. */
SL_API void sl_emu64_set_clear(sl_emu64* emu, uint32_t rgba, uint32_t z);
/* emu64_refresh: every program hashes its ranges again at its next use. */
SL_API void sl_emu64_refresh(sl_emu64* emu);
SL_API void sl_emu64_get_stats(const sl_emu64* emu, sl_emu64_stats* out);

SL_EXTERN_C_END

#endif
