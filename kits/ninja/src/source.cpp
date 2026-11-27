// SPDX-License-Identifier: GPL-3.0-or-later
// Chunks, buffers and objects: a resource's chunks as Ninja's loader walks them (load_nj_chunk_model_resource), and
// an NJS_OBJECT's 0x38 bytes (Ninja's NJS_OBJECT).
#include "read.hpp"

#include <sonar/base/sized.h>

#include <cstring>

using sonar::ninja::le32;
using sonar::ninja::Reader;

int sl_ninja_chunk_at(const void* data, size_t size, size_t offset, sl_ninja_chunk* out) {
    if (!out)
        return 0;
    *out = {};
    if (!data || offset > size || size - offset < 8)
        return 0;
    const auto* p = static_cast<const uint8_t*>(data) + offset;
    const uint32_t body = le32(p + 4);
    if (body > size - offset - 8)
        return 0;
    std::memcpy(out->tag, p, 4);
    out->body = p + 8;
    out->size = body;
    out->next = offset + 8 + body;
    return 1;
}

int sl_ninja_find_chunk(const void* data, size_t size, const char* tag, sl_ninja_chunk* out) {
    sl_ninja_chunk chunk{};
    if (out)
        *out = {};
    if (!tag || !out)
        return 0;
    size_t offset = 0;
    while (sl_ninja_chunk_at(data, size, offset, &chunk)) {
        if (std::memcmp(chunk.tag, tag, 4) == 0) {
            *out = chunk;
            return 1;
        }
        offset = chunk.next;
    }
    return 0;
}

const void* sl_ninja_buffer_memory(void* buffer, uint32_t address, size_t size) {
    const auto* b = static_cast<const sl_ninja_buffer*>(buffer);
    if (!b || !b->data || address == 0 || address < b->base)
        return nullptr;
    const size_t offset = address - b->base;
    if (offset > b->size || size > b->size - offset)
        return nullptr;
    return static_cast<const uint8_t*>(b->data) + offset;
}

sl_result sl_ninja_read_object(const sl_ninja_source* source, uint32_t address, sl_ninja_object* out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = {};
    sl_ninja_source scratch;
    if (!source || !(source = SL_SIZED_READ(sl_ninja_source, source, &scratch)) || address == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const Reader read(*source);
    const uint8_t* p = read.bytes(address, 0x38);
    if (!p)
        return SL_ERROR_NOT_FOUND;
    sl_ninja_node& n = out->node;
    n.flags = read.u32(p);
    for (int i = 0; i < 3; ++i) {
        n.position[i] = read.f32(p + 0x08 + 4 * i);
        n.angles[i] = static_cast<int32_t>(read.u32(p + 0x14 + 4 * i));
        n.scale[i] = read.f32(p + 0x20 + 4 * i);
        n.quaternion[i] = read.f32(p + 0x14 + 4 * i);
    }
    n.quaternion[3] = read.f32(p + 0x34);
    out->model = read.pointer(p + 0x04);
    out->child = read.pointer(p + 0x2C);
    out->sibling = read.pointer(p + 0x30);
    return SL_OK;
}
