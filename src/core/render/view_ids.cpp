// SPDX-License-Identifier: GPL-3.0-or-later
// The ids of a frame's views by their kind (frame.h, sl_view_ids), as emu64's recorder gave its own views first.
#include <sonar/render.h>

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>

#include <cstdint>

struct sl_view_ids {
    static constexpr uint32_t max_kinds = 16;
    struct Kind {
        uint64_t key;
        uint32_t count;
    };
    uint64_t owner = 0;
    Kind kinds[max_kinds]{};
    uint32_t kind_count = 0;
};

sl_view_ids* sl_view_ids_create(void) { return sonar::mem_new<sl_view_ids>(); }

void sl_view_ids_destroy(sl_view_ids* ids) {
    if (ids)
        sonar::mem_delete(ids);
}

void sl_view_ids_begin(sl_view_ids* ids, uint64_t owner) {
    if (!ids)
        return;
    ids->owner = owner;
    ids->kind_count = 0;
}

uint64_t sl_view_ids_next(sl_view_ids* ids, const sl_view_desc* view, uint32_t tag) {
    sl_view_desc scratch;
    if (!ids || !view || !(view = SL_SIZED_READ_GROWN(sl_view_desc, ui_scale, view, &scratch)))
        return 0;
    // The key: the tag's low two bits, orthographic, SL_VIEW_2D, the anchor and the target in emu64's places,
    // SL_VIEW_EDGES in a bit emu64 left 0, and the rest of the tag above them, so a tag below 4 keeps emu64's keys.
    const sl_mat44& p = view->camera.projection;
    const bool orthographic = p.m[3][0] == 0.0f && p.m[3][1] == 0.0f && p.m[3][2] == 0.0f;
    const uint64_t key = uint64_t{tag & 3u} | (orthographic ? 4u : 0u) | ((view->flags & SL_VIEW_2D) ? 8u : 0u) |
                         ((view->flags & SL_VIEW_EDGES) ? 0x10u : 0u) |
                         uint64_t{static_cast<uint32_t>(view->anchor) & 0xFFu} << 8 |
                         uint64_t{view->target & 0xFFu} << 16 | uint64_t{tag >> 2} << 24;
    uint32_t k = 0;
    while (k < ids->kind_count && ids->kinds[k].key != key)
        ++k;
    if (k == ids->kind_count) {
        if (k == sl_view_ids::max_kinds)
            return 0;
        ids->kinds[ids->kind_count++] = sl_view_ids::Kind{key, 0};
    }
    return sl_id_make(ids->owner + key, ids->kinds[k].count++);
}
