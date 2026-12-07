// SPDX-License-Identifier: GPL-3.0-or-later
// Primitive triangulation for GX primitive types (display_list.h): split from display_list.cpp so consumers that
// triangulate native-format geometry (such as Ninja chunks) do not pull in the GX display-list decoder.
#include <sonar/fmt/gx/display_list.h>

uint32_t sl_gx_triangulate_count(sl_gx_primitive primitive, uint32_t vertex_count) {
    switch (primitive) {
    case SL_GX_QUADS:
    case SL_GX_QUADS2: return vertex_count / 4 * 6;
    case SL_GX_TRIANGLES: return vertex_count / 3 * 3;
    case SL_GX_TRIANGLE_STRIP:
    case SL_GX_TRIANGLE_FAN: return vertex_count < 3 ? 0 : (vertex_count - 2) * 3;
    case SL_GX_LINES: return vertex_count / 2 * 2;
    case SL_GX_LINE_STRIP: return vertex_count < 2 ? 0 : (vertex_count - 1) * 2;
    case SL_GX_POINTS: return vertex_count;
    }
    return 0;
}

uint32_t sl_gx_triangulate(sl_gx_primitive primitive, uint32_t vertex_count, uint32_t first, uint32_t* out,
                           uint32_t out_count) {
    const uint32_t count = sl_gx_triangulate_count(primitive, vertex_count);
    if (count == 0 || !out || out_count < count)
        return 0;
    uint32_t* o = out;
    const auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        *o++ = first + a;
        *o++ = first + b;
        *o++ = first + c;
    };
    switch (primitive) {
    case SL_GX_QUADS:
    case SL_GX_QUADS2:
        for (uint32_t q = 0; q + 4 <= vertex_count; q += 4) {
            emit(q, q + 1, q + 2);
            emit(q, q + 2, q + 3);
        }
        break;
    case SL_GX_TRIANGLE_STRIP:
        // Every second triangle swaps its last two vertices, so all keep the first one's winding.
        for (uint32_t k = 0; k + 2 < vertex_count; ++k) {
            if (k & 1) {
                emit(k, k + 2, k + 1);
            } else {
                emit(k, k + 1, k + 2);
            }
        }
        break;
    case SL_GX_TRIANGLE_FAN:
        for (uint32_t i = 2; i < vertex_count; ++i)
            emit(0, i - 1, i);
        break;
    case SL_GX_LINE_STRIP:
        for (uint32_t i = 1; i < vertex_count; ++i) {
            *o++ = first + i - 1;
            *o++ = first + i;
        }
        break;
    case SL_GX_TRIANGLES:
    case SL_GX_LINES:
    case SL_GX_POINTS:
        for (uint32_t i = 0; i < count; ++i)
            *o++ = first + i;
        break;
    }
    return count;
}
