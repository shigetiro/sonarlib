// SPDX-License-Identifier: GPL-3.0-or-later
// MusyX 2.0 sound bank parser and zero-fragmentation sample store.
//
// Reads console big-endian .proj, .pool, and .sdir buffers directly without mutating them and without allocating
// expanded host-layout copies. Builds compact flat host-endian tables per pushed group (LIFO stack), and stores
// newly referenced sample bytes either in a single per-group host RAM slab (desktop) or directly from VFS with
// optional hardware auxiliary RAM caching (sl_mem_aux_alloc, e.g. Dreamcast AICA SPU RAM) and a shared LRU cache.
#include "internal.hpp"

#include <sonar/alloc.h>
#include <sonar/endian.h>
#include <sonar/log.h>
#include <sonar/os.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace sonar::newsyx {
namespace {

constexpr const char* kLogModule = "newsyx.bank";
constexpr uint32_t kDefaultAuxMax = 1536u * 1024u;
constexpr uint32_t kDefaultAuxReserve = 384u * 1024u;
constexpr uint32_t kDefaultVfsCacheBytes = 32u * 1024u;
constexpr uint32_t kSdirEntryBytes = 32u;
constexpr uint32_t kFxTabBytes = 10u;
constexpr uint32_t kPageBytes = 6u;
constexpr uint32_t kMidiSetupBytes = 84u;
constexpr uint32_t kAdpcmInfoBytes = 40u;
constexpr uint32_t kAdpcmBlockBytes = 6u;

template <class T>
T* alloc_array(size_t count) {
    if (count == 0)
        return nullptr;
    return static_cast<T*>(std::malloc(count * sizeof(T)));
}

void free_ptr(void* p) { std::free(p); }

// True when this thread is a real-time game thread holding the OS CPU token with interrupts enabled, so blocking host
// I/O (e.g. disc/LZ4 reads into AICA aux RAM) can release the CPU token to keep VI and audio running smoothly.
bool can_release_os_token() {
    if (!sl_os_is_started() || sl_os_is_deterministic() || sl_os_is_irq_active())
        return false;
    const sl_os_thread cur = sl_os_thread_current();
    if (cur.id == 0)
        return false;
    sl_os_thread_info info{};
    info.struct_size = sizeof info;
    return sl_os_thread_get_info(cur, &info) == SL_OK && info.state == SL_OS_THREAD_RUNNING &&
           info.interrupts_disabled == 0;
}

// Safely check [off, off + len) against an optional buffer size (0 means unbounded, as in legacy sndPushGroup).
bool in_bounds(size_t off, size_t len, size_t limit) {
    if (limit == 0)
        return true;
    return off <= limit && len <= limit - off;
}

// Temporary flat dynamic array used during group parsing (no STL allocator overhead).
template <class T>
struct ScratchVec {
    T* data = nullptr;
    uint32_t size = 0;
    uint32_t cap = 0;

    ~ScratchVec() { free_ptr(data); }
    ScratchVec() = default;
    ScratchVec(const ScratchVec&) = delete;
    ScratchVec& operator=(const ScratchVec&) = delete;

    bool reserve(uint32_t want) {
        if (want <= cap)
            return true;
        uint32_t next = cap ? cap * 2 : 32;
        while (next < want)
            next *= 2;
        T* p = alloc_array<T>(next);
        if (!p)
            return false;
        if (data && size)
            std::memcpy(p, data, size * sizeof(T));
        free_ptr(data);
        data = p;
        cap = next;
        return true;
    }

    bool push(const T& v) {
        if (size == cap && !reserve(size + 1))
            return false;
        data[size++] = v;
        return true;
    }

    T* release(uint32_t* out_count) {
        if (size == 0) {
            free_ptr(data);
            data = nullptr;
            cap = 0;
            *out_count = 0;
            return nullptr;
        }
        // Shrink-to-fit if we over-allocated significantly (saves RAM on consoles).
        if (cap > size + 16) {
            if (T* tight = alloc_array<T>(size)) {
                std::memcpy(tight, data, size * sizeof(T));
                free_ptr(data);
                data = tight;
                cap = size;
            }
        }
        T* out = data;
        *out_count = size;
        data = nullptr;
        size = 0;
        cap = 0;
        return out;
    }
};

// Parse a MusyX ID list (big-endian u16s until 0xFFFF; bit 15 denotes an inclusive [start, end] range).
bool parse_id_list(const uint8_t* base, size_t off, size_t limit, ScratchVec<uint16_t>& out) {
    for (;;) {
        if (!in_bounds(off, 2, limit))
            return false;
        const uint16_t v = sl_load_be16(base + off);
        if (v == 0xFFFFu)
            return true;
        if (v & 0x8000u) {
            if (!in_bounds(off + 2, 2, limit))
                return false;
            const uint16_t last = sl_load_be16(base + off + 2);
            if (last == 0xFFFFu)
                return false;
            const uint16_t first = static_cast<uint16_t>(v & 0x3FFFu);
            for (uint32_t id = first; id <= last; ++id) {
                if (!out.push(static_cast<uint16_t>(id)))
                    return false;
            }
            off += 4;
        } else {
            if (!out.push(v))
                return false;
            off += 2;
        }
    }
}

struct PoolChainEntry {
    uint16_t id;
    uint32_t offset;      // byte offset of payload (entry + 8)
    uint32_t payload_len; // bytes in payload (nextOff - 8)
};

// Walk a pool chain once in O(M) and sort by ID for O(log M) lookup while parsing the group's ID lists.
bool index_pool_chain(const uint8_t* pool, size_t pool_size, size_t chain_off, ScratchVec<PoolChainEntry>& out) {
    if (!pool || chain_off == 0)
        return true;
    size_t at = chain_off;
    uint32_t guard = 0;
    for (;;) {
        if (!in_bounds(at, 4, pool_size) || ++guard > 65536u)
            return false;
        const uint32_t next = sl_load_be32(pool + at);
        if (next == 0xFFFFFFFFu)
            break;
        if (next < 8 || !in_bounds(at, next, pool_size))
            return false;
        const uint16_t id = sl_load_be16(pool + at + 4);
        PoolChainEntry e{};
        e.id = id;
        e.offset = static_cast<uint32_t>(at + 8);
        e.payload_len = next - 8;
        if (!out.push(e))
            return false;
        at += next;
    }
    std::sort(out.data, out.data + out.size,
              [](const PoolChainEntry& a, const PoolChainEntry& b) { return a.id < b.id; });
    return true;
}

const PoolChainEntry* find_chain_entry(const ScratchVec<PoolChainEntry>& chain, uint16_t id) {
    uint32_t lo = 0;
    uint32_t hi = chain.size;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (chain.data[mid].id == id)
            return &chain.data[mid];
        if (chain.data[mid].id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return nullptr;
}

void release_vfs_file(Engine& e, uint8_t idx) {
    if (idx >= kMaxOpenVfsFiles || e.vfs_files[idx].refs == 0)
        return;
    if (--e.vfs_files[idx].refs == 0) {
        // Invalidate cache lines referencing this file.
        for (uint32_t c = 0; c < e.vfs_cache_slot_count; ++c) {
            if (e.vfs_cache[c].file_idx == idx) {
                e.vfs_cache[c].file_idx = 0xFF;
                e.vfs_cache[c].valid_len = 0;
            }
        }
        (void)sl_fs_close(e.vfs_files[idx].file);
        e.vfs_files[idx].file = {};
        e.vfs_files[idx].path[0] = '\0';
    }
}

void ensure_vfs_cache(Engine& e) {
    if (e.vfs_cache_slot_count > 0)
        return;
    const uint32_t want_bytes = e.vfs_cache_bytes ? e.vfs_cache_bytes : kDefaultVfsCacheBytes;
    uint32_t slots = (want_bytes + kVfsCacheBlockSize - 1u) / kVfsCacheBlockSize;
    if (slots < 2)
        slots = 2;
    if (slots > kMaxVfsCacheSlots)
        slots = kMaxVfsCacheSlots;
    for (uint32_t i = 0; i < slots; ++i) {
        auto* buf = static_cast<uint8_t*>(std::malloc(kVfsCacheBlockSize));
        if (!buf)
            break;
        e.vfs_cache[i].data = buf;
        e.vfs_cache[i].file_idx = 0xFF;
        e.vfs_cache[i].valid_len = 0;
        e.vfs_cache[i].stamp = 0;
        e.vfs_cache_slot_count = i + 1;
    }
}

void ensure_aux_ram(Engine& e) {
    if (e.aux_ram.id != 0 || (e.flags & SL_NEWSYX_USE_AUX_RAM) == 0)
        return;
    const uint32_t max_b = e.aux_ram_max_bytes ? e.aux_ram_max_bytes : kDefaultAuxMax;
    const uint32_t res_b = e.aux_ram_reserve_bytes ? e.aux_ram_reserve_bytes : kDefaultAuxReserve;
    uint32_t got = 0;
    e.aux_ram = sl_mem_aux_alloc(max_b, res_b, &got);
    e.aux_ram_size = got;
    e.aux_ram_used = 0;
    if (got > 0)
        SL_INFO(kLogModule, "acquired %u KiB of hardware aux RAM", static_cast<unsigned>(got >> 10));
}

// Find or insert a SampleEntry slot in the engine's sorted sample table.
SampleEntry* find_sample_mut(Engine& e, uint16_t id) {
    uint32_t lo = 0;
    uint32_t hi = e.sample_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (e.samples[mid].id == id)
            return &e.samples[mid];
        if (e.samples[mid].id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return nullptr;
}

SampleEntry* insert_sample_slot(Engine& e, uint16_t id) {
    uint32_t lo = 0;
    uint32_t hi = e.sample_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (e.samples[mid].id == id)
            return &e.samples[mid];
        if (e.samples[mid].id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
    if (e.sample_count == e.sample_cap) {
        const uint32_t next = e.sample_cap ? e.sample_cap * 2 : 128;
        auto* p = alloc_array<SampleEntry>(next);
        if (!p)
            return nullptr;
        if (e.samples && e.sample_count)
            std::memcpy(p, e.samples, e.sample_count * sizeof(SampleEntry));
        free_ptr(e.samples);
        e.samples = p;
        e.sample_cap = next;
    }
    if (lo < e.sample_count)
        std::memmove(e.samples + lo + 1, e.samples + lo, (e.sample_count - lo) * sizeof(SampleEntry));
    ++e.sample_count;
    e.samples[lo] = SampleEntry{};
    e.samples[lo].id = id;
    return &e.samples[lo];
}

void remove_sample_slot(Engine& e, uint16_t id) {
    uint32_t lo = 0;
    uint32_t hi = e.sample_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (e.samples[mid].id == id) {
            const SampleEntry& s = e.samples[mid];
            if (s.backing == SampleBacking::vfs_file) {
                e.stats.sample_vfs_bytes -= s.byte_size;
                release_vfs_file(e, s.vfs_file_idx);
            }
            if (mid + 1 < e.sample_count)
                std::memmove(e.samples + mid, e.samples + mid + 1, (e.sample_count - mid - 1) * sizeof(SampleEntry));
            --e.sample_count;
            e.stats.samples_loaded = e.sample_count;
            return;
        }
        if (e.samples[mid].id < id)
            lo = mid + 1;
        else
            hi = mid;
    }
}

void free_group_record(GroupRecord& g) {
    free_ptr(g.fx_entries);
    free_ptr(g.macro_defs);
    free_ptr(g.macro_steps);
    free_ptr(g.curve_defs);
    free_ptr(g.curve_bytes);
    free_ptr(g.keymap_defs);
    free_ptr(g.keymap_entries);
    free_ptr(g.layer_defs);
    free_ptr(g.layer_entries);
    free_ptr(g.norm_pages);
    free_ptr(g.drum_pages);
    free_ptr(g.midi_setups);
    free_ptr(g.sample_ids);
    free_ptr(g.sample_slab);
    free_ptr(g.plus_block_pool);
    g = GroupRecord{};
}

// Linear/binary search inside an SDIR table for a sample ID.
bool find_sdir_entry(const uint8_t* sdir, size_t sdir_size, uint16_t id, size_t* out_off) {
    if (!sdir)
        return false;
    size_t off = 0;
    while (in_bounds(off, 2, sdir_size)) {
        const uint16_t cur = sl_load_be16(sdir + off);
        if (cur == 0xFFFFu)
            return false;
        if (!in_bounds(off, kSdirEntryBytes, sdir_size))
            return false;
        if (cur == id) {
            *out_off = off;
            return true;
        }
        off += kSdirEntryBytes;
    }
    return false;
}

} // namespace

uint32_t sample_byte_length(uint32_t length_word) {
    const uint32_t n = length_word & 0x00FFFFFFu;
    switch (length_word >> 24) {
    case 0:
    case 1:
    case 4:
    case 5: return ((n + 13u) / 14u) * 8u;
    case 2: return n * 2u;
    case 3: return n;
    default: return n;
    }
}

void bank_acquire_aux_ram(Engine& e) { ensure_aux_ram(e); }

void bank_init(Engine& e) {
    while (e.group_depth > 0)
        bank_pop_group(e);
    free_ptr(e.samples);
    e.samples = nullptr;
    e.sample_count = 0;
    e.sample_cap = 0;
    e.bound_vfs_active = false;
    e.bound_vfs_path[0] = '\0';
    e.bound_vfs_offset = 0;
    e.bound_vfs_size = 0;
    ensure_aux_ram(e);
    e.aux_ram_used = 0;
    for (auto& f : e.vfs_files) {
        if (f.refs > 0)
            (void)sl_fs_close(f.file);
        f.file = {};
        f.refs = 0;
        f.path[0] = '\0';
    }
    for (uint32_t i = 0; i < e.vfs_cache_slot_count; ++i) {
        free_ptr(e.vfs_cache[i].data);
        e.vfs_cache[i].data = nullptr;
        e.vfs_cache[i].file_idx = 0xFF;
        e.vfs_cache[i].valid_len = 0;
        e.vfs_cache[i].stamp = 0;
    }
    e.vfs_cache_slot_count = 0;
    e.vfs_cache_clock = 0;
}

void bank_shutdown(Engine& e) {
    while (e.group_depth > 0)
        bank_pop_group(e);
    free_ptr(e.samples);
    e.samples = nullptr;
    e.sample_count = 0;
    e.sample_cap = 0;

    for (uint32_t i = 0; i < kMaxOpenVfsFiles; ++i) {
        if (e.vfs_files[i].refs > 0) {
            (void)sl_fs_close(e.vfs_files[i].file);
            e.vfs_files[i].file = {};
            e.vfs_files[i].refs = 0;
            e.vfs_files[i].path[0] = '\0';
        }
    }
    for (uint32_t i = 0; i < e.vfs_cache_slot_count; ++i) {
        free_ptr(e.vfs_cache[i].data);
        e.vfs_cache[i].data = nullptr;
        e.vfs_cache[i].file_idx = 0xFF;
    }
    e.vfs_cache_slot_count = 0;

    if (e.aux_ram.id != 0) {
        sl_mem_aux_free(e.aux_ram);
        e.aux_ram = {};
        e.aux_ram_size = 0;
        e.aux_ram_used = 0;
    }
    e.stats.samples_loaded = 0;
    e.stats.sample_ram_bytes = 0;
    e.stats.sample_aux_bytes = 0;
    e.stats.sample_vfs_bytes = 0;
    e.stats.groups_pushed = 0;
}

uint32_t bank_push_group(Engine& e, const void* project, size_t project_size, uint16_t group_id, const void* samples,
                         size_t samples_size, const char* vfs_path, uint64_t vfs_offset, uint32_t vfs_size,
                         const void* sdir, size_t sdir_size, const void* pool, size_t pool_size) {
    if (!e.initialized || !project || e.group_depth >= kMaxGroups)
        return 0;

    // Resolve bound VFS token passed through legacy sndPushGroup().
    if (!vfs_path && samples == reinterpret_cast<const void*>(kSampVfsToken) && e.bound_vfs_active) {
        vfs_path = e.bound_vfs_path;
        vfs_offset = e.bound_vfs_offset;
        vfs_size = e.bound_vfs_size;
        samples = nullptr;
        samples_size = 0;
    }

    const auto* prj = static_cast<const uint8_t*>(project);
    const auto* pl = static_cast<const uint8_t*>(pool);
    const auto* sd = static_cast<const uint8_t*>(sdir);
    const auto* smp_mem = static_cast<const uint8_t*>(samples);

    // 1. Locate group header in project chain.
    size_t g_off = 0;
    uint32_t guard = 0;
    bool found_group = false;
    for (;;) {
        if (!in_bounds(g_off, 4, project_size) || ++guard > 1024u)
            return 0;
        const uint32_t next = sl_load_be32(prj + g_off);
        if (next == 0xFFFFFFFFu)
            return 0;
        if (!in_bounds(g_off, 32, project_size))
            return 0;
        if (sl_load_be16(prj + g_off + 4) == group_id) {
            found_group = true;
            break;
        }
        g_off = next;
    }
    if (!found_group)
        return 0;

    const uint16_t g_type = sl_load_be16(prj + g_off + 6);
    const uint32_t macro_list_off = sl_load_be32(prj + g_off + 8);
    const uint32_t sample_list_off = sl_load_be32(prj + g_off + 12);
    const uint32_t curve_list_off = sl_load_be32(prj + g_off + 16);
    const uint32_t keymap_list_off = sl_load_be32(prj + g_off + 20);
    const uint32_t layer_list_off = sl_load_be32(prj + g_off + 24);

    // 2. Parse the five ID lists.
    ScratchVec<uint16_t> macro_ids, sample_ids, curve_ids, keymap_ids, layer_ids;
    if (!parse_id_list(prj, macro_list_off, project_size, macro_ids) ||
        !parse_id_list(prj, sample_list_off, project_size, sample_ids) ||
        !parse_id_list(prj, curve_list_off, project_size, curve_ids) ||
        !parse_id_list(prj, keymap_list_off, project_size, keymap_ids) ||
        !parse_id_list(prj, layer_list_off, project_size, layer_ids)) {
        SL_ERROR(kLogModule, "group %u: malformed ID list", static_cast<unsigned>(group_id));
        return 0;
    }

    GroupRecord rec{};
    rec.group_id = group_id;
    rec.group_type = g_type;
    rec.aux_ram_mark = e.aux_ram_used;

    // 3. Parse FX table (type 1) or Song pages & MIDI setups (type 0).
    if (g_type == 1) {
        const uint32_t fx_off = sl_load_be32(prj + g_off + 28);
        if (!in_bounds(fx_off, 4, project_size))
            return 0;
        const uint16_t num = sl_load_be16(prj + fx_off);
        if (!in_bounds(fx_off + 4, static_cast<size_t>(num) * kFxTabBytes, project_size))
            return 0;
        if (num > 0) {
            rec.fx_entries = alloc_array<FxEntry>(num);
            if (!rec.fx_entries)
                return 0;
            rec.fx_count = num;
            for (uint32_t i = 0; i < num; ++i) {
                const uint8_t* p = prj + fx_off + 4 + static_cast<size_t>(i) * kFxTabBytes;
                FxEntry& fx = rec.fx_entries[i];
                fx.id = sl_load_be16(p);
                fx.macro = sl_load_be16(p + 2);
                fx.max_voices = p[4];
                fx.priority = p[5];
                fx.volume = p[6];
                fx.panning = p[7];
                fx.key = p[8];
                fx.vgroup = p[9];
            }
            std::sort(rec.fx_entries, rec.fx_entries + rec.fx_count,
                      [](const FxEntry& a, const FxEntry& b) { return a.id < b.id; });
        }
    } else if (g_type == 0 && in_bounds(g_off, 40, project_size)) {
        const uint32_t norm_off = sl_load_be32(prj + g_off + 28);
        const uint32_t drum_off = sl_load_be32(prj + g_off + 32);
        const uint32_t midi_off = sl_load_be32(prj + g_off + 36);
        auto parse_pages = [&](uint32_t off, SeqPageEntry*& out_arr, uint32_t& out_cnt) -> bool {
            ScratchVec<SeqPageEntry> pages;
            size_t at = off;
            while (in_bounds(at, 5, project_size)) {
                if (prj[at + 4] == 0xFFu)
                    break;
                if (!in_bounds(at, kPageBytes, project_size))
                    return false;
                SeqPageEntry pe{};
                pe.macro = sl_load_be16(prj + at);
                pe.prio = prj[at + 2];
                pe.max_voices = prj[at + 3];
                pe.index = prj[at + 4];
                if (!pages.push(pe))
                    return false;
                at += kPageBytes;
            }
            out_arr = pages.release(&out_cnt);
            return true;
        };
        if (!parse_pages(norm_off, rec.norm_pages, rec.norm_page_count) ||
            !parse_pages(drum_off, rec.drum_pages, rec.drum_page_count)) {
            free_group_record(rec);
            return 0;
        }
        ScratchVec<MidiSetupEntry> setups;
        size_t at = midi_off;
        while (in_bounds(at, 2, project_size)) {
            const uint16_t sid = sl_load_be16(prj + at);
            if (sid == 0xFFFFu)
                break;
            if (!in_bounds(at, kMidiSetupBytes, project_size)) {
                free_group_record(rec);
                return 0;
            }
            MidiSetupEntry ms{};
            ms.song_id = sid;
            for (uint32_t ch = 0; ch < 16; ++ch) {
                const uint8_t* c = prj + at + 4 + ch * 5;
                ms.channel[ch].program = c[0];
                ms.channel[ch].volume = c[1];
                ms.channel[ch].panning = c[2];
                ms.channel[ch].reverb = c[3];
                ms.channel[ch].chorus = c[4];
            }
            if (!setups.push(ms)) {
                free_group_record(rec);
                return 0;
            }
            at += kMidiSetupBytes;
        }
        rec.midi_setups = setups.release(&rec.midi_setup_count);
    }

    // 4. Index pool chains once in O(M) and extract only this group's macros, curves, keymaps, layers.
    if (pl && in_bounds(0, 16, pool_size)) {
        const uint32_t p_macro = sl_load_be32(pl + 0);
        const uint32_t p_curve = sl_load_be32(pl + 4);
        const uint32_t p_keymap = sl_load_be32(pl + 8);
        const uint32_t p_layer = sl_load_be32(pl + 12);

        // Macros
        if (macro_ids.size > 0 && p_macro != 0) {
            ScratchVec<PoolChainEntry> chain;
            if (!index_pool_chain(pl, pool_size, p_macro, chain)) {
                free_group_record(rec);
                return 0;
            }
            ScratchVec<MacroDef> defs;
            ScratchVec<MacroStep> steps;
            for (uint32_t i = 0; i < macro_ids.size; ++i) {
                const uint16_t id = macro_ids.data[i];
                const PoolChainEntry* ce = find_chain_entry(chain, id);
                if (!ce)
                    continue;
                const uint32_t nsteps = ce->payload_len / 8u;
                MacroDef def{};
                def.id = id;
                def.step_offset = steps.size;
                def.step_count = static_cast<uint16_t>(nsteps + 1u);
                for (uint32_t s = 0; s < nsteps; ++s) {
                    const uint8_t* sp = pl + ce->offset + static_cast<size_t>(s) * 8u;
                    MacroStep st{{sl_load_be32(sp), sl_load_be32(sp + 4)}};
                    if (!steps.push(st)) {
                        free_group_record(rec);
                        return 0;
                    }
                }
                // Trailing EndOfMacro sentinel protects against unterminated macros.
                if (!steps.push(MacroStep{{0u, 0u}}) || !defs.push(def)) {
                    free_group_record(rec);
                    return 0;
                }
            }
            std::sort(defs.data, defs.data + defs.size,
                      [](const MacroDef& a, const MacroDef& b) { return a.id < b.id; });
            rec.macro_defs = defs.release(&rec.macro_count);
            rec.macro_steps = steps.release(&rec.macro_step_count);
        }

        // Curves (keep raw big-endian bytes so both ADSR and 128-byte volume table views work cleanly)
        if (curve_ids.size > 0 && p_curve != 0) {
            ScratchVec<PoolChainEntry> chain;
            if (!index_pool_chain(pl, pool_size, p_curve, chain)) {
                free_group_record(rec);
                return 0;
            }
            ScratchVec<CurveDef> defs;
            ScratchVec<uint8_t> blob;
            for (uint32_t i = 0; i < curve_ids.size; ++i) {
                const uint16_t id = curve_ids.data[i];
                const PoolChainEntry* ce = find_chain_entry(chain, id);
                if (!ce)
                    continue;
                CurveDef def{};
                def.id = id;
                def.byte_offset = blob.size;
                def.byte_len = static_cast<uint16_t>(std::min<uint32_t>(ce->payload_len, 65535u));
                if (!blob.reserve(blob.size + def.byte_len)) {
                    free_group_record(rec);
                    return 0;
                }
                std::memcpy(blob.data + blob.size, pl + ce->offset, def.byte_len);
                blob.size += def.byte_len;
                if (!defs.push(def)) {
                    free_group_record(rec);
                    return 0;
                }
            }
            std::sort(defs.data, defs.data + defs.size,
                      [](const CurveDef& a, const CurveDef& b) { return a.id < b.id; });
            rec.curve_defs = defs.release(&rec.curve_count);
            rec.curve_bytes = blob.release(&rec.curve_byte_count);
        }

        // Keymaps (stored with bit 14 set: id | 0x4000)
        if (keymap_ids.size > 0 && p_keymap != 0) {
            ScratchVec<PoolChainEntry> chain;
            if (!index_pool_chain(pl, pool_size, p_keymap, chain)) {
                free_group_record(rec);
                return 0;
            }
            ScratchVec<KeymapDef> defs;
            ScratchVec<KeymapEntry> entries;
            for (uint32_t i = 0; i < keymap_ids.size; ++i) {
                const uint16_t id = static_cast<uint16_t>(keymap_ids.data[i] | 0x4000u);
                const PoolChainEntry* ce = find_chain_entry(chain, id);
                if (!ce)
                    continue;
                const uint32_t nent = std::min<uint32_t>(ce->payload_len / 8u, 256u);
                KeymapDef def{};
                def.id = id;
                def.entry_offset = entries.size;
                def.entry_count = static_cast<uint16_t>(nent);
                for (uint32_t k = 0; k < nent; ++k) {
                    const uint8_t* kp = pl + ce->offset + static_cast<size_t>(k) * 8u;
                    KeymapEntry ke{};
                    ke.id = sl_load_be16(kp);
                    ke.transpose = static_cast<int8_t>(kp[2]);
                    ke.panning = kp[3];
                    ke.prio_offset = static_cast<int16_t>(sl_load_be16(kp + 4));
                    if (!entries.push(ke)) {
                        free_group_record(rec);
                        return 0;
                    }
                }
                if (!defs.push(def)) {
                    free_group_record(rec);
                    return 0;
                }
            }
            std::sort(defs.data, defs.data + defs.size,
                      [](const KeymapDef& a, const KeymapDef& b) { return a.id < b.id; });
            rec.keymap_defs = defs.release(&rec.keymap_count);
            rec.keymap_entries = entries.release(&rec.keymap_entry_count);
        }

        // Layers (stored with bit 15 set: id | 0x8000)
        if (layer_ids.size > 0 && p_layer != 0) {
            ScratchVec<PoolChainEntry> chain;
            if (!index_pool_chain(pl, pool_size, p_layer, chain)) {
                free_group_record(rec);
                return 0;
            }
            ScratchVec<LayerDef> defs;
            ScratchVec<LayerEntry> entries;
            for (uint32_t i = 0; i < layer_ids.size; ++i) {
                const uint16_t id = static_cast<uint16_t>(layer_ids.data[i] | 0x8000u);
                const PoolChainEntry* ce = find_chain_entry(chain, id);
                if (!ce || ce->payload_len < 4)
                    continue;
                const uint32_t count = sl_load_be32(pl + ce->offset);
                if (4u + static_cast<size_t>(count) * 12u > ce->payload_len) {
                    free_group_record(rec);
                    return 0;
                }
                LayerDef def{};
                def.id = id;
                def.entry_offset = entries.size;
                def.entry_count = static_cast<uint16_t>(std::min<uint32_t>(count, 65535u));
                for (uint32_t l = 0; l < def.entry_count; ++l) {
                    const uint8_t* lp = pl + ce->offset + 4 + static_cast<size_t>(l) * 12u;
                    LayerEntry le{};
                    le.id = sl_load_be16(lp);
                    le.key_low = lp[2];
                    le.key_high = lp[3];
                    le.transpose = static_cast<int8_t>(lp[4]);
                    le.volume = lp[5];
                    le.prio_offset = static_cast<int16_t>(sl_load_be16(lp + 6));
                    le.panning = lp[8];
                    if (!entries.push(le)) {
                        free_group_record(rec);
                        return 0;
                    }
                }
                if (!defs.push(def)) {
                    free_group_record(rec);
                    return 0;
                }
            }
            std::sort(defs.data, defs.data + defs.size,
                      [](const LayerDef& a, const LayerDef& b) { return a.id < b.id; });
            rec.layer_defs = defs.release(&rec.layer_count);
            rec.layer_entries = entries.release(&rec.layer_entry_count);
        }
    }

    // 5. Load samples referenced by this group (ref-counted; single RAM slab OR VFS + optional aux RAM!).
    // All file reads, LZ4 decompression, and hardware aux RAM transfers happen with interrupts enabled (and with the
    // OS CPU token released around blocking VFS reads) so bank loads never freeze audio or video. Only the final
    // metadata commit disables interrupts briefly.
    ScratchVec<uint16_t> existing_sids;
    ScratchVec<SampleEntry> prepared_entries;
    ScratchVec<uint16_t> pushed_sids;
    int vfs_idx = -1;
    uint32_t new_aux_used = rec.aux_ram_mark;
    uint64_t new_vfs_bytes = 0;

    if (sample_ids.size > 0 && sd != nullptr) {
        struct PendingSample {
            uint16_t id;
            size_t sdir_off;
            uint32_t samp_off;
            uint32_t byte_len;
            uint32_t slab_off;
            uint32_t plus_count;
            uint32_t plus_off;
        };
        ScratchVec<PendingSample> pending;
        uint32_t total_slab_bytes = 0;
        uint32_t total_plus_blocks = 0;

        {
            const int irq = sl_os_irq_disable();
            rec.aux_ram_mark = e.aux_ram_used;
            new_aux_used = e.aux_ram_used;
            for (uint32_t i = 0; i < sample_ids.size; ++i) {
                const uint16_t sid = sample_ids.data[i];
                if (find_sample_mut(e, sid) != nullptr) {
                    if (!existing_sids.push(sid) || !pushed_sids.push(sid)) {
                        sl_os_irq_restore(irq);
                        free_group_record(rec);
                        return 0;
                    }
                    continue;
                }
                bool dup = false;
                for (uint32_t k = 0; k < pending.size; ++k) {
                    if (pending.data[k].id == sid) {
                        dup = true;
                        break;
                    }
                }
                if (dup)
                    continue;

                size_t soff = 0;
                if (!find_sdir_entry(sd, sdir_size, sid, &soff))
                    continue;
                const uint32_t len_word = sl_load_be32(sd + soff + 16);
                const uint32_t blen = sample_byte_length(len_word);
                const uint8_t comp = static_cast<uint8_t>(len_word >> 24);
                PendingSample ps{};
                ps.id = sid;
                ps.sdir_off = soff;
                ps.samp_off = sl_load_be32(sd + soff + 4);
                ps.byte_len = blen;
                ps.slab_off = (total_slab_bytes + 7u) & ~7u;
                total_slab_bytes = ps.slab_off + blen;
                if (comp == 1) {
                    ps.plus_count = ((len_word & 0x00FFFFFFu) + 13u) / 14u;
                    ps.plus_off = total_plus_blocks;
                    total_plus_blocks += ps.plus_count;
                }
                if (!pending.push(ps)) {
                    sl_os_irq_restore(irq);
                    free_group_record(rec);
                    return 0;
                }
            }
            sl_os_irq_restore(irq);
        }

        // Allocate ADPCM+ block pool if needed.
        if (total_plus_blocks > 0) {
            rec.plus_block_pool = alloc_array<AdpcmBlock>(total_plus_blocks);
            if (!rec.plus_block_pool) {
                free_group_record(rec);
                return 0;
            }
            rec.plus_block_pool_count = total_plus_blocks;
        }

        const bool use_vfs = (vfs_path != nullptr && vfs_size > 0);
        const bool release_tok = use_vfs && can_release_os_token();
        if (use_vfs) {
            int found_idx = -1;
            {
                const int irq = sl_os_irq_disable();
                ensure_aux_ram(e);
                ensure_vfs_cache(e);
                for (uint32_t i = 0; i < kMaxOpenVfsFiles; ++i) {
                    if (e.vfs_files[i].refs > 0 && std::strcmp(e.vfs_files[i].path, vfs_path) == 0) {
                        ++e.vfs_files[i].refs;
                        found_idx = static_cast<int>(i);
                        break;
                    }
                }
                sl_os_irq_restore(irq);
            }
            sl_file opened{};
            bool opened_new = false;
            if (found_idx < 0) {
                if (release_tok)
                    sl_os_token_release();
                const sl_result orr = sl_fs_open(vfs_path, 0, &opened);
                if (release_tok)
                    sl_os_token_acquire();
                if (orr == SL_OK) {
                    opened_new = true;
                } else {
                    SL_ERROR(kLogModule, "could not open sample VFS file '%s'", vfs_path);
                }
            }
            if (found_idx >= 0) {
                vfs_idx = found_idx;
            } else if (opened_new) {
                const int irq2 = sl_os_irq_disable();
                for (uint32_t i = 0; i < kMaxOpenVfsFiles; ++i) {
                    if (e.vfs_files[i].refs == 0) {
                        e.vfs_files[i].file = opened;
                        e.vfs_files[i].refs = 1;
                        std::snprintf(e.vfs_files[i].path, sizeof e.vfs_files[i].path, "%s", vfs_path);
                        vfs_idx = static_cast<int>(i);
                        break;
                    }
                }
                sl_os_irq_restore(irq2);
                if (vfs_idx < 0) {
                    SL_ERROR(kLogModule, "open VFS file table full (%u files)",
                             static_cast<unsigned>(kMaxOpenVfsFiles));
                    if (release_tok)
                        sl_os_token_release();
                    (void)sl_fs_close(opened);
                    if (release_tok)
                        sl_os_token_acquire();
                }
            }
            if (vfs_idx < 0) {
                free_group_record(rec);
                return 0;
            }
            // Sort pending VFS samples by byte offset so reads sweep sequentially forward through LZ4 blocks.
            if (pending.size > 1) {
                std::sort(pending.data, pending.data + pending.size,
                          [](const PendingSample& a, const PendingSample& b) { return a.samp_off < b.samp_off; });
            }
        } else if (smp_mem != nullptr && total_slab_bytes > 0) {
            // Single contiguous RAM slab for all new samples in this group!
            rec.sample_slab = static_cast<uint8_t*>(std::malloc(total_slab_bytes));
            if (!rec.sample_slab) {
                free_group_record(rec);
                return 0;
            }
            rec.sample_slab_bytes = total_slab_bytes;
        }

        const sl_file vfs_handle = vfs_idx >= 0 ? e.vfs_files[vfs_idx].file : sl_file{};
        const sl_mem_aux aux_handle = e.aux_ram;
        const uint32_t aux_cap = e.aux_ram_size;
        uint8_t xfer_buf[8192];

        if (!prepared_entries.reserve(pending.size)) {
            if (vfs_idx >= 0) {
                const int irq = sl_os_irq_disable();
                release_vfs_file(e, static_cast<uint8_t>(vfs_idx));
                sl_os_irq_restore(irq);
            }
            free_group_record(rec);
            return 0;
        }

        for (uint32_t i = 0; i < pending.size; ++i) {
            const PendingSample& ps = pending.data[i];
            const uint8_t* se = sd + ps.sdir_off;
            SampleEntry ent{};
            ent.id = ps.id;
            ent.ref_count = 1;
            const uint32_t samp_off = ps.samp_off;
            ent.info = sl_load_be32(se + 12);
            const uint32_t len_word = sl_load_be32(se + 16);
            ent.comp_type = static_cast<uint8_t>(len_word >> 24);
            ent.length = len_word & 0x00FFFFFFu;
            ent.loop_offset = sl_load_be32(se + 20);
            ent.loop_length = sl_load_be32(se + 24);
            const uint32_t extra_off = sl_load_be32(se + 28);
            ent.byte_size = ps.byte_len;

            // Parse ADPCM metadata from SDIR extraData.
            if ((ent.comp_type == 0 || ent.comp_type == 1 || ent.comp_type == 4 || ent.comp_type == 5) &&
                extra_off != 0 && in_bounds(extra_off, kAdpcmInfoBytes, sdir_size)) {
                const uint8_t* ai = sd + extra_off;
                ent.initial_ps = ai[2];
                ent.loop_ps = ai[3];
                ent.loop_y0 = static_cast<int16_t>(sl_load_be16(ai + 4));
                ent.loop_y1 = static_cast<int16_t>(sl_load_be16(ai + 6));
                for (uint32_t c = 0; c < 16; ++c)
                    ent.coefs[c] = static_cast<int16_t>(sl_load_be16(ai + 8 + c * 2));
                if (ent.comp_type == 1 && ps.plus_count > 0 &&
                    in_bounds(extra_off + kAdpcmInfoBytes, static_cast<size_t>(ps.plus_count) * kAdpcmBlockBytes,
                              sdir_size)) {
                    ent.plus_blocks = rec.plus_block_pool + ps.plus_off;
                    ent.plus_block_count = ps.plus_count;
                    for (uint32_t b = 0; b < ps.plus_count; ++b) {
                        const uint8_t* bp = ai + kAdpcmInfoBytes + static_cast<size_t>(b) * kAdpcmBlockBytes;
                        ent.plus_blocks[b].y0 = static_cast<int16_t>(sl_load_be16(bp));
                        ent.plus_blocks[b].y1 = static_cast<int16_t>(sl_load_be16(bp + 2));
                        ent.plus_blocks[b].ps = bp[4];
                    }
                }
            }

            // Populate sample bytes backing.
            if (use_vfs) {
                const uint32_t aligned_aux = (new_aux_used + 7u) & ~7u;
                const bool fits_aux = (aux_handle.id != 0 && ps.byte_len > 0 && aligned_aux + ps.byte_len <= aux_cap &&
                                       samp_off + ps.byte_len <= vfs_size);
                if (fits_aux) {
                    // Stream directly from VFS into dedicated hardware sound RAM (e.g. Dreamcast AICA SPU RAM)
                    // with the OS CPU token released so VI and audio keep running during large bank loads.
                    uint32_t copied = 0;
                    bool ok = true;
                    while (copied < ps.byte_len) {
                        const uint32_t chunk = std::min<uint32_t>(sizeof xfer_buf, ps.byte_len - copied);
                        size_t got = 0;
                        if (release_tok)
                            sl_os_token_release();
                        const sl_result rr =
                            sl_fs_read(vfs_handle, vfs_offset + samp_off + copied, xfer_buf, chunk, &got);
                        if (rr == SL_OK && got == chunk)
                            sl_mem_aux_write(aux_handle, aligned_aux + copied, xfer_buf, chunk);
                        if (release_tok)
                            sl_os_token_acquire();
                        if (rr != SL_OK || got != chunk) {
                            ok = false;
                            break;
                        }
                        copied += chunk;
                    }
                    if (ok) {
                        ent.backing = SampleBacking::aux_ram;
                        ent.aux_offset = aligned_aux;
                        new_aux_used = aligned_aux + ps.byte_len;
                    } else {
                        ent.backing = SampleBacking::vfs_file;
                        ent.vfs_file_idx = static_cast<uint8_t>(vfs_idx);
                        ent.vfs_offset = vfs_offset + samp_off;
                        new_vfs_bytes += ps.byte_len;
                    }
                } else {
                    ent.backing = SampleBacking::vfs_file;
                    ent.vfs_file_idx = static_cast<uint8_t>(vfs_idx);
                    ent.vfs_offset = vfs_offset + samp_off;
                    new_vfs_bytes += ps.byte_len;
                }
            } else if (rec.sample_slab && smp_mem && ps.byte_len > 0) {
                uint8_t* dst = rec.sample_slab + ps.slab_off;
                if (in_bounds(samp_off, ps.byte_len, samples_size)) {
                    std::memcpy(dst, smp_mem + samp_off, ps.byte_len);
                } else {
                    std::memset(dst, 0, ps.byte_len);
                }
                ent.backing = SampleBacking::ram_slab;
                ent.ram_ptr = dst;
            }

            (void)prepared_entries.push(ent);
            (void)pushed_sids.push(ps.id);
        }

        rec.sample_ids = pushed_sids.release(&rec.sample_id_count);
    }

    // 6. Commit parsed group and sample registry atomically under a brief IRQ-disabled critical section.
    const int commit_irq = sl_os_irq_disable();
    if (e.group_depth >= kMaxGroups) {
        if (vfs_idx >= 0)
            release_vfs_file(e, static_cast<uint8_t>(vfs_idx));
        sl_os_irq_restore(commit_irq);
        free_group_record(rec);
        return 0;
    }
    for (uint32_t i = 0; i < existing_sids.size; ++i) {
        if (SampleEntry* existing = find_sample_mut(e, existing_sids.data[i]))
            ++existing->ref_count;
    }
    for (uint32_t i = 0; i < prepared_entries.size; ++i) {
        const SampleEntry& src_ent = prepared_entries.data[i];
        if (SampleEntry* dst_ent = insert_sample_slot(e, src_ent.id)) {
            *dst_ent = src_ent;
            if (src_ent.backing == SampleBacking::vfs_file && src_ent.vfs_file_idx < kMaxOpenVfsFiles)
                ++e.vfs_files[src_ent.vfs_file_idx].refs;
        }
    }
    if (vfs_idx >= 0)
        release_vfs_file(e, static_cast<uint8_t>(vfs_idx));
    e.aux_ram_used = new_aux_used;
    e.stats.sample_aux_bytes = e.aux_ram_used;
    e.stats.sample_vfs_bytes += new_vfs_bytes;
    e.stats.sample_ram_bytes += rec.sample_slab_bytes;
    e.stats.samples_loaded = e.sample_count;
    e.groups[e.group_depth++] = rec;
    e.stats.groups_pushed = e.group_depth;
    sl_os_irq_restore(commit_irq);
    return 1;
}

uint32_t bank_pop_group(Engine& e) {
    if (e.group_depth == 0)
        return 0;

    GroupRecord& g = e.groups[e.group_depth - 1];

    // Kill any voices playing macros owned by this group before freeing its memory!
    synth_kill_voices_for_group(e, g);

    // Decrement sample references; remove samples reaching 0.
    for (uint32_t i = 0; i < g.sample_id_count; ++i) {
        const uint16_t sid = g.sample_ids[i];
        if (SampleEntry* s = find_sample_mut(e, sid)) {
            if (s->ref_count <= 1) {
                remove_sample_slot(e, sid);
            } else {
                --s->ref_count;
            }
        }
    }

    // Reclaim LIFO hardware aux RAM bump region in O(1).
    e.aux_ram_used = g.aux_ram_mark;
    e.stats.sample_aux_bytes = e.aux_ram_used;
    e.stats.sample_ram_bytes -= g.sample_slab_bytes;

    free_group_record(g);
    --e.group_depth;
    e.stats.groups_pushed = e.group_depth;
    return 1;
}

// ---- Fast Lookups (top of LIFO group stack wins, matching MusyX stack semantics) --------------------------------

const FxEntry* bank_find_fx(const Engine& e, uint16_t fx_id) {
    for (uint32_t g = e.group_depth; g-- > 0;) {
        const GroupRecord& rec = e.groups[g];
        uint32_t lo = 0;
        uint32_t hi = rec.fx_count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint16_t id = rec.fx_entries[mid].id;
            if (id == fx_id)
                return &rec.fx_entries[mid];
            if (id < fx_id)
                lo = mid + 1;
            else
                hi = mid;
        }
    }
    return nullptr;
}

const MacroStep* bank_find_macro(const Engine& e, uint16_t macro_id, uint32_t* out_count) {
    for (uint32_t g = e.group_depth; g-- > 0;) {
        const GroupRecord& rec = e.groups[g];
        uint32_t lo = 0;
        uint32_t hi = rec.macro_count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint16_t id = rec.macro_defs[mid].id;
            if (id == macro_id) {
                if (out_count)
                    *out_count = rec.macro_defs[mid].step_count;
                return rec.macro_steps + rec.macro_defs[mid].step_offset;
            }
            if (id < macro_id)
                lo = mid + 1;
            else
                hi = mid;
        }
    }
    if (out_count)
        *out_count = 0;
    return nullptr;
}

const uint8_t* bank_find_curve(const Engine& e, uint16_t curve_id, uint32_t* out_len) {
    for (uint32_t g = e.group_depth; g-- > 0;) {
        const GroupRecord& rec = e.groups[g];
        uint32_t lo = 0;
        uint32_t hi = rec.curve_count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint16_t id = rec.curve_defs[mid].id;
            if (id == curve_id) {
                if (out_len)
                    *out_len = rec.curve_defs[mid].byte_len;
                return rec.curve_bytes + rec.curve_defs[mid].byte_offset;
            }
            if (id < curve_id)
                lo = mid + 1;
            else
                hi = mid;
        }
    }
    if (out_len)
        *out_len = 0;
    return nullptr;
}

const KeymapEntry* bank_find_keymap(const Engine& e, uint16_t keymap_id, uint32_t* out_count) {
    for (uint32_t g = e.group_depth; g-- > 0;) {
        const GroupRecord& rec = e.groups[g];
        uint32_t lo = 0;
        uint32_t hi = rec.keymap_count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint16_t id = rec.keymap_defs[mid].id;
            if (id == keymap_id) {
                if (out_count)
                    *out_count = rec.keymap_defs[mid].entry_count;
                return rec.keymap_entries + rec.keymap_defs[mid].entry_offset;
            }
            if (id < keymap_id)
                lo = mid + 1;
            else
                hi = mid;
        }
    }
    if (out_count)
        *out_count = 0;
    return nullptr;
}

const LayerEntry* bank_find_layer(const Engine& e, uint16_t layer_id, uint32_t* out_count) {
    for (uint32_t g = e.group_depth; g-- > 0;) {
        const GroupRecord& rec = e.groups[g];
        uint32_t lo = 0;
        uint32_t hi = rec.layer_count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint16_t id = rec.layer_defs[mid].id;
            if (id == layer_id) {
                if (out_count)
                    *out_count = rec.layer_defs[mid].entry_count;
                return rec.layer_entries + rec.layer_defs[mid].entry_offset;
            }
            if (id < layer_id)
                lo = mid + 1;
            else
                hi = mid;
        }
    }
    if (out_count)
        *out_count = 0;
    return nullptr;
}

const SampleEntry* bank_find_sample(const Engine& e, uint16_t sample_id) {
    uint32_t lo = 0;
    uint32_t hi = e.sample_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (e.samples[mid].id == sample_id)
            return &e.samples[mid];
        if (e.samples[mid].id < sample_id)
            lo = mid + 1;
        else
            hi = mid;
    }
    return nullptr;
}

// Paged sample reader callback for sl_voice_source.read (aux_ram and vfs_file backings).
// `user` encodes the uint16_t sample ID (immune to e.samples array growth while voices play).
void bank_read_sample_bytes(void* user, uint32_t offset, void* dst, uint32_t size) {
    auto* out = static_cast<uint8_t*>(dst);
    if (!dst || size == 0)
        return;

    Engine& e = engine();
    const auto sample_id = static_cast<uint16_t>(reinterpret_cast<uintptr_t>(user));
    const SampleEntry* smp = bank_find_sample(e, sample_id);
    if (!smp || offset >= smp->byte_size) {
        std::memset(out, 0, size);
        return;
    }
    const uint32_t avail = std::min(size, smp->byte_size - offset);
    if (avail < size)
        std::memset(out + avail, 0, size - avail);

    if (smp->backing == SampleBacking::aux_ram) {
        sl_mem_aux_read(e.aux_ram, smp->aux_offset + offset, out, avail);
        return;
    }

    if (smp->backing == SampleBacking::vfs_file && smp->vfs_file_idx < kMaxOpenVfsFiles &&
        e.vfs_files[smp->vfs_file_idx].refs > 0) {
        uint32_t done = 0;
        while (done < avail) {
            const uint64_t file_pos = smp->vfs_offset + offset + done;
            const uint64_t blk = file_pos & ~static_cast<uint64_t>(kVfsCacheBlockSize - 1u);
            const auto in_blk = static_cast<uint32_t>(file_pos - blk);
            const uint32_t take = std::min(avail - done, kVfsCacheBlockSize - in_blk);

            VfsCacheSlot* hit = nullptr;
            VfsCacheSlot* victim = nullptr;
            for (uint32_t i = 0; i < e.vfs_cache_slot_count; ++i) {
                VfsCacheSlot& slot = e.vfs_cache[i];
                if (slot.file_idx == smp->vfs_file_idx && slot.block_offset == blk && slot.valid_len > 0) {
                    hit = &slot;
                    break;
                }
                if (!victim || slot.file_idx == 0xFF || slot.stamp < victim->stamp)
                    victim = &slot;
            }
            if (!hit) {
                if (!victim || !victim->data) {
                    // Fallback direct read if cache couldn't be allocated.
                    size_t got = 0;
                    if (sl_fs_read(e.vfs_files[smp->vfs_file_idx].file, file_pos, out + done, take, &got) != SL_OK ||
                        got < take) {
                        std::memset(out + done + got, 0, take - got);
                    }
                    done += take;
                    continue;
                }
                size_t got = 0;
                if (sl_fs_read(e.vfs_files[smp->vfs_file_idx].file, blk, victim->data, kVfsCacheBlockSize, &got) !=
                    SL_OK) {
                    got = 0;
                }
                victim->file_idx = smp->vfs_file_idx;
                victim->block_offset = blk;
                victim->valid_len = static_cast<uint32_t>(got);
                hit = victim;
            }
            hit->stamp = ++e.vfs_cache_clock;
            if (in_blk < hit->valid_len) {
                const uint32_t can = std::min(take, hit->valid_len - in_blk);
                std::memcpy(out + done, hit->data + in_blk, can);
                if (can < take)
                    std::memset(out + done + can, 0, take - can);
            } else {
                std::memset(out + done, 0, take);
            }
            done += take;
        }
        return;
    }

    std::memset(out, 0, avail);
}

} // namespace sonar::newsyx
