// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK libraries AR and ARQ, the auxiliary memory and its DMA queue, under their own names.
//
// Two storage modes share one API (selected by sl_dolphin_sdk_desc.aram_tiered; automatic defaults to flat host memory
// on desktop and tiered ARAM on memory-constrained consoles):
//   - Flat host ARAM: a single zeroed host buffer of desc->aram_size bytes.
//   - Tiered ARAM: presents up to 16 MiB of virtual ARAM with minimal main RAM via a 3-tier hierarchy:
//       1. Read-only VFS file windows (sl_dolphin_sdk_aram_map_file) backed by a 64 KiB LRU read cache — zero main RAM
//          for static disc archives and overflow MusyX sample banks.
//       2. Dedicated hardware auxiliary/sound RAM via sl_mem_aux_alloc (e.g. Dreamcast AICA SPU RAM, up to 1.5 MiB)
//          for the low ARAM region (hot MusyX SFX samples) — zero main RAM and zero VRAM.
//       3. Lazy 16 KiB demand-paged main-RAM pages for any unmapped writable ARAM ranges, consuming 0 bytes until
//          written and freed on unmap/shutdown.
#include "internal.h"

#include <sonar/base/config.h>
#include <sonar/fs.h>
#include <sonar/mem.h>
#include <sonar/os.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

namespace {

constexpr uint32_t ar_user_base = 0x4000u;
constexpr uint32_t ar_max_size = 16u * 1024u * 1024u;
constexpr uint32_t arq_type_mram_to_aram = 0u;
constexpr uint32_t arq_priority_low = 0u;
constexpr uint32_t arq_priority_high = 1u;

constexpr uint32_t aram_page_shift = 14u; // 16 KiB lazy demand pages
constexpr uint32_t aram_page_size = 1u << aram_page_shift;
constexpr uint32_t aram_max_pages = ar_max_size >> aram_page_shift; // 1024 pages = 16 MiB
constexpr uint32_t aram_max_open_files = 8u;
constexpr uint32_t aram_max_windows = 512u;
constexpr uint32_t aram_cache_slots = 8u;
constexpr uint32_t aram_cache_block = 8192u; // 8 x 8 KiB = 64 KiB shared LRU VFS read cache
constexpr uint32_t aram_aux_max_bytes = 1536u * 1024u;
constexpr uint32_t aram_aux_reserve_bytes = 384u * 1024u;

using ARQCallback = void (*)(uintptr_t request);

const char* const log_module = "ar";

struct OpenFile {
    sl_file file{};
    uint32_t refs = 0;
    char path[96] = {};
};

struct FileWindow {
    uint32_t ar_addr = 0;
    uint32_t size = 0;
    uint32_t file_offset = 0;
    uint8_t file_idx = 0;
    uint8_t active = 0;
};

struct CacheSlot {
    sl_file file{};
    uint64_t block_offset = 0;
    uint32_t valid_len = 0;
    uint32_t stamp = 0;
    uint8_t* data = nullptr;
};

uint8_t* aram = nullptr;
uint32_t aram_size = 0;
bool aram_ready = false;
bool aram_is_tiered = false;
bool ar_initialized = false;
uint32_t stack_pointer = 0;
uint32_t* block_length = nullptr;
uint32_t free_blocks = 0;
bool out_of_aram_logged = false;
bool outside_logged = false;
bool no_memory_logged = false;

sl_mem_aux aux_region{};
uint32_t aux_aram_size = 0;
uint8_t* lazy_pages[aram_max_pages] = {};
OpenFile open_files[aram_max_open_files] = {};
FileWindow file_windows[aram_max_windows] = {};
uint32_t file_window_high = 0;
CacheSlot vfs_cache[aram_cache_slots] = {};
uint32_t vfs_cache_clock = 0;
std::mutex aram_mutex;

bool want_tiered_aram() {
    const int32_t mode = sl_dsdk_desc()->aram_tiered;
    if (mode > 0)
        return true;
    if (mode < 0)
        return false;
#if defined(SL_PLATFORM_CONSOLE)
    return true;
#else
    return false;
#endif
}

FileWindow* find_file_window(uint32_t ar_addr) {
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (!file_windows[i].active)
            continue;
        if (ar_addr >= file_windows[i].ar_addr && ar_addr - file_windows[i].ar_addr < file_windows[i].size)
            return &file_windows[i];
    }
    return nullptr;
}

uint32_t next_file_window_start(uint32_t ar_addr, uint32_t limit) {
    uint32_t best = limit;
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (!file_windows[i].active)
            continue;
        if (file_windows[i].ar_addr > ar_addr && file_windows[i].ar_addr < best)
            best = file_windows[i].ar_addr;
    }
    return best;
}

int acquire_open_file(const char* vfs_path) {
    int free_slot = -1;
    for (uint32_t i = 0; i < aram_max_open_files; ++i) {
        if (open_files[i].refs > 0 && std::strcmp(open_files[i].path, vfs_path) == 0) {
            open_files[i].refs++;
            return static_cast<int>(i);
        }
        if (open_files[i].refs == 0 && free_slot < 0)
            free_slot = static_cast<int>(i);
    }
    if (free_slot < 0 || std::strlen(vfs_path) >= sizeof(open_files[0].path))
        return -1;
    sl_file f{};
    if (sl_fs_open(vfs_path, 0, &f) != SL_OK)
        return -1;
    open_files[free_slot].file = f;
    open_files[free_slot].refs = 1;
    std::strcpy(open_files[free_slot].path, vfs_path);
    return free_slot;
}

void release_open_file(uint8_t idx) {
    if (idx >= aram_max_open_files || open_files[idx].refs == 0)
        return;
    if (--open_files[idx].refs == 0) {
        for (uint32_t i = 0; i < aram_cache_slots; ++i) {
            if (vfs_cache[i].file.id == open_files[idx].file.id) {
                vfs_cache[i].file.id = 0;
                vfs_cache[i].stamp = 0;
            }
        }
        (void)sl_fs_close(open_files[idx].file);
        open_files[idx].file.id = 0;
        open_files[idx].path[0] = '\0';
    }
}

void vfs_cache_read(sl_file file, uint64_t offset, void* dst, uint32_t len) {
    auto* out = static_cast<uint8_t*>(dst);
    while (len > 0) {
        const uint64_t block_off = offset & ~uint64_t{aram_cache_block - 1u};
        const auto in_block = static_cast<uint32_t>(offset - block_off);
        const uint32_t max_take = aram_cache_block - in_block;
        const uint32_t take = len < max_take ? len : max_take;

        int hit = -1;
        int victim = 0;
        uint32_t oldest = UINT32_MAX;
        for (uint32_t i = 0; i < aram_cache_slots; ++i) {
            if (vfs_cache[i].file.id == file.id && vfs_cache[i].block_offset == block_off &&
                vfs_cache[i].data != nullptr) {
                hit = static_cast<int>(i);
                break;
            }
            if (vfs_cache[i].stamp < oldest) {
                oldest = vfs_cache[i].stamp;
                victim = static_cast<int>(i);
            }
        }
        if (hit < 0) {
            hit = victim;
            if (vfs_cache[hit].data == nullptr) {
                vfs_cache[hit].data = static_cast<uint8_t*>(std::malloc(aram_cache_block));
                if (vfs_cache[hit].data == nullptr) {
                    size_t got = 0;
                    if (sl_fs_read(file, offset, out, take, &got) != SL_OK || got < take)
                        std::memset(out + got, 0, take - got);
                    out += take;
                    offset += take;
                    len -= take;
                    continue;
                }
            }
            size_t got = 0;
            if (sl_fs_read(file, block_off, vfs_cache[hit].data, aram_cache_block, &got) != SL_OK)
                got = 0;
            if (got < aram_cache_block)
                std::memset(vfs_cache[hit].data + got, 0, aram_cache_block - got);
            vfs_cache[hit].file = file;
            vfs_cache[hit].block_offset = block_off;
            vfs_cache[hit].valid_len = static_cast<uint32_t>(got);
        }
        vfs_cache[hit].stamp = ++vfs_cache_clock;
        std::memcpy(out, vfs_cache[hit].data + in_block, take);
        out += take;
        offset += take;
        len -= take;
    }
}

void unmap_range_locked(uint32_t ar_addr, uint32_t size) {
    if (size == 0)
        return;
    const uint32_t end = ar_addr > aram_size - size ? aram_size : ar_addr + size;
    const uint32_t scan = file_window_high;
    for (uint32_t i = 0; i < scan; ++i) {
        if (!file_windows[i].active)
            continue;
        const uint32_t w_start = file_windows[i].ar_addr;
        const uint32_t w_end = w_start + file_windows[i].size;
        if (w_start >= end || w_end <= ar_addr)
            continue;
        if (ar_addr <= w_start && end >= w_end) {
            // Fully covered: drop the window.
            release_open_file(file_windows[i].file_idx);
            file_windows[i].active = 0;
        } else if (ar_addr > w_start && end >= w_end) {
            // Right tail unmapped: keep [w_start, ar_addr).
            file_windows[i].size = ar_addr - w_start;
        } else if (ar_addr <= w_start && end < w_end) {
            // Left head unmapped: keep [end, w_end).
            const uint32_t cut = end - w_start;
            file_windows[i].ar_addr = end;
            file_windows[i].file_offset += cut;
            file_windows[i].size = w_end - end;
        } else {
            // Middle punch-out: keep [w_start, ar_addr) here and split [end, w_end) into a new slot.
            const uint32_t right_size = w_end - end;
            const uint32_t right_off = file_windows[i].file_offset + (end - w_start);
            const uint8_t fidx = file_windows[i].file_idx;
            file_windows[i].size = ar_addr - w_start;
            for (uint32_t s = 0; s < aram_max_windows; ++s) {
                if (!file_windows[s].active) {
                    open_files[fidx].refs++;
                    file_windows[s].ar_addr = end;
                    file_windows[s].size = right_size;
                    file_windows[s].file_offset = right_off;
                    file_windows[s].file_idx = fidx;
                    file_windows[s].active = 1;
                    if (s + 1u > file_window_high)
                        file_window_high = s + 1u;
                    break;
                }
            }
        }
    }
    uint32_t new_high = 0;
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (file_windows[i].active)
            new_high = i + 1u;
    }
    file_window_high = new_high;
    // Free any fully covered demand-paged main-RAM pages so unloaded banks return main RAM immediately.
    const uint32_t first_page = (ar_addr + aram_page_size - 1u) >> aram_page_shift;
    const uint32_t last_page = end >> aram_page_shift;
    for (uint32_t p = first_page; p < last_page && p < aram_max_pages; ++p) {
        if (lazy_pages[p] != nullptr) {
            std::free(lazy_pages[p]);
            lazy_pages[p] = nullptr;
        }
    }
}

void make_aram(const char* caller) {
    if (aram_ready)
        return;
    std::lock_guard lock(aram_mutex);
    if (aram_ready)
        return;
    aram_size = sl_dsdk_desc()->aram_size;
    if (aram_size == 0)
        aram_size = ar_max_size;
    aram_is_tiered = want_tiered_aram();
    if (aram_is_tiered) {
        aram = nullptr;
        const uint32_t cap = aram_size < aram_aux_max_bytes ? (aram_size & ~4095u) : aram_aux_max_bytes;
        aux_region = sl_mem_aux_alloc(cap, aram_aux_reserve_bytes, &aux_aram_size);
        SL_INFO(log_module, "tiered ARAM: %u KiB virtual (%u KiB hardware aux RAM, VFS windows + 16 KiB lazy pages)",
                static_cast<unsigned>(aram_size >> 10), static_cast<unsigned>(aux_aram_size >> 10));
        aram_ready = true;
        return;
    }
    aram = static_cast<uint8_t*>(std::calloc(aram_size, 1));
    if (aram == nullptr) {
        aram_size = 0;
        if (!no_memory_logged) {
            no_memory_logged = true;
            SL_ERROR(log_module, "%s: no host memory for ARAM", caller);
        }
        return;
    }
    aram_ready = true;
}

// ---- The DMA queue ----

sl_os_irq dma_irq{};
sl_dolphin_sdk_arq_request* queue_head[2] = {};
sl_dolphin_sdk_arq_request* queue_tail[2] = {};

sl_dolphin_sdk_arq_request* pop_request() {
    sl_dolphin_sdk_arq_request* request = nullptr;
    const int disabled = sl_os_irq_disable();
    for (int priority = static_cast<int>(arq_priority_high);
         priority >= static_cast<int>(arq_priority_low) && request == nullptr; --priority) {
        request = queue_head[priority];
        if (request != nullptr) {
            queue_head[priority] = request->next;
            if (queue_head[priority] == nullptr)
                queue_tail[priority] = nullptr;
        }
    }
    sl_os_irq_restore(disabled);
    return request;
}

void dma_done(void*) {
    while (sl_dolphin_sdk_arq_request* request = pop_request()) {
        if (request->callback != nullptr)
            request->callback(reinterpret_cast<uintptr_t>(request));
    }
}

void raise_dma_done() {
    if (!sl_os_is_started()) {
        dma_done(nullptr);
        return;
    }
    if (dma_irq.id == 0 || sl_os_irq_raise(dma_irq) != SL_OK) {
        sl_os_irq_desc desc{};
        desc.fn = dma_done;
        desc.user = nullptr;
        desc.name = "ARAM DMA";
        dma_irq = sl_os_irq_create(&desc);
        if (sl_os_irq_raise(dma_irq) != SL_OK) {
            dma_done(nullptr);
            return;
        }
    }
    // Deterministic mode delivers where the request was posted, as normal mode does at that handoff, so a game
    // spinning until its callbacks have run sees them run.
    if (sl_os_is_deterministic() && !sl_os_is_irq_active() && sl_os_thread_current().id != 0)
        (void)sl_os_irq_dispatch();
}

void transfer(const sl_dolphin_sdk_arq_request* request) {
    const bool to_aram = request->type == arq_type_mram_to_aram;
    const uintptr_t aram_address = to_aram ? request->dest : request->source;
    if (!aram_ready || aram_address > aram_size || request->length > aram_size - aram_address) {
        if (!outside_logged) {
            outside_logged = true;
            SL_ERROR(log_module, "ARQPostRequest: 0x%x bytes at ARAM 0x%lx are outside it",
                     static_cast<unsigned>(request->length), static_cast<unsigned long>(aram_address));
        }
        return;
    }
    if (to_aram)
        sl_dolphin_sdk_aram_write(static_cast<uint32_t>(aram_address), reinterpret_cast<const void*>(request->source),
                                  request->length);
    else
        sl_dolphin_sdk_aram_read(static_cast<uint32_t>(aram_address), reinterpret_cast<void*>(request->dest),
                                 request->length);
}

} // namespace

extern "C" {

sl_result sl_dolphin_sdk_get_aram(void** data, uint32_t* size) {
    if (data == nullptr || size == nullptr)
        return SL_ERROR_INVALID_ARGUMENT;
    make_aram("sl_dolphin_sdk_get_aram");
    *data = aram;
    *size = aram_size;
    return aram_ready ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

void sl_dolphin_sdk_aram_read(uint32_t ar_addr, void* dst, uint32_t size) {
    if (dst == nullptr || size == 0)
        return;
    make_aram("sl_dolphin_sdk_aram_read");
    if (ar_addr > aram_size || size > aram_size - ar_addr) {
        std::memset(dst, 0, size);
        return;
    }
    if (!aram_is_tiered) {
        if (aram != nullptr)
            std::memcpy(dst, aram + ar_addr, size);
        else
            std::memset(dst, 0, size);
        return;
    }
    std::lock_guard lock(aram_mutex);
    auto* out = static_cast<uint8_t*>(dst);
    uint32_t cur = ar_addr;
    uint32_t rem = size;
    while (rem > 0) {
        if (FileWindow* w = find_file_window(cur)) {
            const uint32_t rel = cur - w->ar_addr;
            const uint32_t avail = w->size - rel;
            const uint32_t take = rem < avail ? rem : avail;
            vfs_cache_read(open_files[w->file_idx].file, uint64_t{w->file_offset} + rel, out, take);
            out += take;
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t max_non_window = next_file_window_start(cur, cur + rem) - cur;
        if (cur < aux_aram_size) {
            const uint32_t avail = aux_aram_size - cur;
            const uint32_t take = max_non_window < avail ? max_non_window : avail;
            sl_mem_aux_read(aux_region, cur, out, take);
            out += take;
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t page = cur >> aram_page_shift;
        const uint32_t in_page = cur & (aram_page_size - 1u);
        const uint32_t avail = aram_page_size - in_page;
        const uint32_t take = max_non_window < avail ? max_non_window : avail;
        if (page < aram_max_pages && lazy_pages[page] != nullptr)
            std::memcpy(out, lazy_pages[page] + in_page, take);
        else
            std::memset(out, 0, take);
        out += take;
        cur += take;
        rem -= take;
    }
}

void sl_dolphin_sdk_aram_write(uint32_t ar_addr, const void* src, uint32_t size) {
    if (src == nullptr || size == 0)
        return;
    make_aram("sl_dolphin_sdk_aram_write");
    if (ar_addr > aram_size || size > aram_size - ar_addr)
        return;
    if (!aram_is_tiered) {
        if (aram != nullptr)
            std::memcpy(aram + ar_addr, src, size);
        return;
    }
    std::lock_guard lock(aram_mutex);
    if (file_window_high > 0)
        unmap_range_locked(ar_addr, size);
    const auto* in = static_cast<const uint8_t*>(src);
    uint32_t cur = ar_addr;
    uint32_t rem = size;
    while (rem > 0) {
        if (cur < aux_aram_size) {
            const uint32_t avail = aux_aram_size - cur;
            const uint32_t take = rem < avail ? rem : avail;
            sl_mem_aux_write(aux_region, cur, in, take);
            in += take;
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t page = cur >> aram_page_shift;
        const uint32_t in_page = cur & (aram_page_size - 1u);
        const uint32_t avail = aram_page_size - in_page;
        const uint32_t take = rem < avail ? rem : avail;
        if (page < aram_max_pages) {
            if (lazy_pages[page] == nullptr) {
                lazy_pages[page] = static_cast<uint8_t*>(std::calloc(aram_page_size, 1));
                if (lazy_pages[page] == nullptr && !no_memory_logged) {
                    no_memory_logged = true;
                    SL_ERROR(log_module, "ARAM lazy page alloc failed at 0x%x", static_cast<unsigned>(cur));
                }
            }
            if (lazy_pages[page] != nullptr)
                std::memcpy(lazy_pages[page] + in_page, in, take);
        }
        in += take;
        cur += take;
        rem -= take;
    }
}

void sl_dolphin_sdk_aram_zero(uint32_t ar_addr, uint32_t size) {
    if (size == 0)
        return;
    make_aram("sl_dolphin_sdk_aram_zero");
    if (ar_addr > aram_size || size > aram_size - ar_addr)
        return;
    if (!aram_is_tiered) {
        if (aram != nullptr)
            std::memset(aram + ar_addr, 0, size);
        return;
    }
    std::lock_guard lock(aram_mutex);
    if (file_window_high > 0)
        unmap_range_locked(ar_addr, size);
    uint32_t cur = ar_addr;
    uint32_t rem = size;
    while (rem > 0) {
        if (cur < aux_aram_size) {
            const uint32_t avail = aux_aram_size - cur;
            const uint32_t take = rem < avail ? rem : avail;
            sl_mem_aux_zero(aux_region, cur, take);
            cur += take;
            rem -= take;
            continue;
        }
        const uint32_t page = cur >> aram_page_shift;
        const uint32_t in_page = cur & (aram_page_size - 1u);
        const uint32_t avail = aram_page_size - in_page;
        const uint32_t take = rem < avail ? rem : avail;
        if (page < aram_max_pages && lazy_pages[page] != nullptr)
            std::memset(lazy_pages[page] + in_page, 0, take);
        cur += take;
        rem -= take;
    }
}

sl_result sl_dolphin_sdk_aram_map_file(uint32_t ar_addr, uint32_t size, const char* vfs_path, uint64_t file_offset) {
    if (vfs_path == nullptr || size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    make_aram("sl_dolphin_sdk_aram_map_file");
    if (ar_addr > aram_size || size > aram_size - ar_addr)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!aram_is_tiered) {
        if (aram == nullptr)
            return SL_ERROR_OUT_OF_MEMORY;
        sl_file file{};
        const sl_result res = sl_fs_open(vfs_path, 0, &file);
        if (res != SL_OK)
            return res;
        size_t got = 0;
        const sl_result rres = sl_fs_read(file, file_offset, aram + ar_addr, size, &got);
        (void)sl_fs_close(file);
        if (rres != SL_OK)
            return rres;
        if (got < size)
            std::memset(aram + ar_addr + got, 0, size - got);
        return SL_OK;
    }
    std::lock_guard lock(aram_mutex);
    unmap_range_locked(ar_addr, size);
    const int fidx = acquire_open_file(vfs_path);
    if (fidx < 0)
        return SL_ERROR_OUT_OF_MEMORY;
    // Merge with an immediately preceding contiguous window on the same file (keeps MusyX banks to 1 entry).
    for (uint32_t i = 0; i < file_window_high; ++i) {
        if (!file_windows[i].active || file_windows[i].file_idx != static_cast<uint8_t>(fidx))
            continue;
        if (file_windows[i].ar_addr + file_windows[i].size == ar_addr &&
            uint64_t{file_windows[i].file_offset} + file_windows[i].size == file_offset) {
            file_windows[i].size += size;
            release_open_file(static_cast<uint8_t>(fidx));
            return SL_OK;
        }
    }
    int slot = -1;
    for (uint32_t i = 0; i < aram_max_windows; ++i) {
        if (!file_windows[i].active) {
            slot = static_cast<int>(i);
            break;
        }
    }
    if (slot < 0) {
        release_open_file(static_cast<uint8_t>(fidx));
        return SL_ERROR_OUT_OF_MEMORY;
    }
    file_windows[slot].ar_addr = ar_addr;
    file_windows[slot].size = size;
    file_windows[slot].file_offset = static_cast<uint32_t>(file_offset);
    file_windows[slot].file_idx = static_cast<uint8_t>(fidx);
    file_windows[slot].active = 1;
    if (static_cast<uint32_t>(slot + 1) > file_window_high)
        file_window_high = static_cast<uint32_t>(slot + 1);
    return SL_OK;
}

void sl_dolphin_sdk_aram_unmap_range(uint32_t ar_addr, uint32_t size) {
    if (size == 0 || !aram_is_tiered)
        return;
    std::lock_guard lock(aram_mutex);
    unmap_range_locked(ar_addr, size);
}

uint32_t sl_dolphin_sdk_aram_spu_size(void) {
    make_aram("sl_dolphin_sdk_aram_spu_size");
    return aram_is_tiered ? aux_aram_size : 0u;
}

uint32_t ARInit(uint32_t* stack_index_addr, uint32_t num_entries) {
    if (ar_initialized)
        return ar_user_base;
    make_aram("ARInit");
    const int disabled = sl_os_irq_disable();
    stack_pointer = ar_user_base;
    block_length = stack_index_addr;
    free_blocks = num_entries;
    ar_initialized = true;
    sl_os_irq_restore(disabled);
    return ar_user_base;
}

uint32_t ARAlloc(uint32_t length) {
    const int disabled = sl_os_irq_disable();
    const uint32_t address = stack_pointer;
    if ((length > aram_size || stack_pointer > aram_size - length || free_blocks == 0) && !out_of_aram_logged) {
        out_of_aram_logged = true;
        SL_ERROR(log_module, "ARAlloc: 0x%x bytes at 0x%x are past ARAM's 0x%x or its blocks",
                 static_cast<unsigned>(length), static_cast<unsigned>(address), static_cast<unsigned>(aram_size));
    }
    stack_pointer += length;
    if (free_blocks != 0 && block_length != nullptr) {
        *block_length++ = length;
        free_blocks--;
    }
    sl_os_irq_restore(disabled);
    return address;
}

uint32_t ARGetBaseAddress(void) { return ar_user_base; }

uint32_t ARGetSize(void) { return aram_ready ? aram_size : sl_dsdk_desc()->aram_size; }

void ARQInit(void) {}

void ARQPostRequest(sl_dolphin_sdk_arq_request* task, uintptr_t owner, uint32_t type, uint32_t priority,
                    uintptr_t source, uintptr_t dest, uint32_t length, ARQCallback callback) {
    const uint32_t queue = priority == arq_priority_low ? arq_priority_low : arq_priority_high;
    if (task == nullptr)
        return;
    task->next = nullptr;
    task->owner = owner;
    task->type = type;
    task->source = source;
    task->dest = dest;
    task->length = length;
    task->callback = callback;
    transfer(task);
    const int disabled = sl_os_irq_disable();
    if (queue_tail[queue] != nullptr)
        queue_tail[queue]->next = task;
    else
        queue_head[queue] = task;
    queue_tail[queue] = task;
    sl_os_irq_restore(disabled);
    raise_dma_done();
}

void ARQRemoveRequest(sl_dolphin_sdk_arq_request* request) {
    const int disabled = sl_os_irq_disable();
    for (int priority = static_cast<int>(arq_priority_low); priority <= static_cast<int>(arq_priority_high);
         ++priority) {
        sl_dolphin_sdk_arq_request* previous = nullptr;
        sl_dolphin_sdk_arq_request* r = queue_head[priority];
        while (r != nullptr && r != request) {
            previous = r;
            r = r->next;
        }
        if (r == nullptr)
            continue;
        if (previous != nullptr)
            previous->next = r->next;
        else
            queue_head[priority] = r->next;
        if (queue_tail[priority] == r)
            queue_tail[priority] = previous;
        break;
    }
    sl_os_irq_restore(disabled);
}

void sl_dsdk_ar_shutdown(void) {
    if (dma_irq.id != 0 && sl_os_is_started())
        sl_os_irq_destroy(dma_irq);
    dma_irq.id = 0;
    queue_head[0] = queue_head[1] = nullptr;
    queue_tail[0] = queue_tail[1] = nullptr;
    {
        std::lock_guard lock(aram_mutex);
        for (uint32_t i = 0; i < file_window_high; ++i) {
            if (file_windows[i].active) {
                release_open_file(file_windows[i].file_idx);
                file_windows[i].active = 0;
            }
        }
        file_window_high = 0;
        for (uint32_t i = 0; i < aram_max_open_files; ++i) {
            if (open_files[i].refs > 0) {
                (void)sl_fs_close(open_files[i].file);
                open_files[i].file.id = 0;
                open_files[i].refs = 0;
                open_files[i].path[0] = '\0';
            }
        }
        for (uint32_t i = 0; i < aram_cache_slots; ++i) {
            std::free(vfs_cache[i].data);
            vfs_cache[i].data = nullptr;
            vfs_cache[i].file.id = 0;
            vfs_cache[i].stamp = 0;
        }
        vfs_cache_clock = 0;
        for (uint32_t p = 0; p < aram_max_pages; ++p) {
            std::free(lazy_pages[p]);
            lazy_pages[p] = nullptr;
        }
        if (aux_region.id != 0) {
            sl_mem_aux_free(aux_region);
            aux_region.id = 0;
        }
        aux_aram_size = 0;
        std::free(aram);
        aram = nullptr;
        aram_size = 0;
        aram_ready = false;
        aram_is_tiered = false;
    }
    ar_initialized = false;
    stack_pointer = 0;
    block_length = nullptr;
    free_blocks = 0;
    out_of_aram_logged = false;
    outside_logged = false;
    no_memory_logged = false;
}

} // extern "C"
