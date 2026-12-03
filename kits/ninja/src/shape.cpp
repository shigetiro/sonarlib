// SPDX-License-Identifier: GPL-3.0-or-later
// A shape motion as a morph (sl_ninja_shape_create). Ninja's shape draw writes, each draw, each node's vertex list
// with every record's position, and normal, the blend of the two keys of its row around the frame
// (interpolate_shape_vertices); the keys' records are 3 floats a record, in the list's order. The chunk compile keeps
// a node's writes in that order (compile.cpp, run_vertex_list), one a record, so write i of a node is record i: each
// key moves it from the base's record to the key's. Channels of the same frames share targets, so a frame's weights are
// the two keys' around it (find_motion_key_interval) and add up to 1, and the base's records weigh nothing in the draw.
#include "morph.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/render.h>

#include <cmath>

struct sl_ninja_shape {
    // Targets first to first + count - 1, one per key of a channel's frames, frames[at] to frames[at + count - 1].
    struct Group {
        uint32_t first = 0;
        uint32_t count = 0;
        uint32_t at = 0;
    };
    sl_ninja_morph* morph = nullptr;
    sonar::Vector<Group> groups;
    sonar::Vector<uint32_t> frames;

    sl_ninja_shape() = default;
    sl_ninja_shape(const sl_ninja_shape&) = delete;
    sl_ninja_shape& operator=(const sl_ninja_shape&) = delete;
    ~sl_ninja_shape() { sl_ninja_morph_destroy(morph); }
};

namespace {

using sonar::Vector;
using sonar::ninja::Kind;
using sonar::ninja::none;
using sonar::ninja::Term;

// The group of keys' frames, made where no group has them: its index, none when out of memory. total counts the
// targets.
uint32_t group_of(sl_ninja_shape& shape, const sl_ninja_shape_key* keys, uint32_t count, uint32_t& total) {
    for (uint32_t g = 0; g < shape.groups.size(); ++g) {
        const sl_ninja_shape::Group& group = shape.groups[g];
        bool same = group.count == count;
        for (uint32_t k = 0; same && k < count; ++k)
            same = shape.frames[group.at + k] == keys[k].frame;
        if (same)
            return g;
    }
    sl_ninja_shape::Group group;
    group.first = total;
    group.count = count;
    group.at = static_cast<uint32_t>(shape.frames.size());
    for (uint32_t k = 0; k < count; ++k)
        if (!shape.frames.push_back(keys[k].frame))
            return none;
    if (!shape.groups.push_back(group))
        return none;
    total += count;
    return static_cast<uint32_t>(shape.groups.size() - 1);
}

bool valid_keys(const sl_ninja_shape_key* keys, uint32_t count) {
    if (!keys)
        return count == 0;
    for (uint32_t k = 0; k < count; ++k)
        if (!keys[k].values)
            return false;
    return true;
}

// find_motion_key_partition_u32: the halving search, the last key at or before frame where the keys ascend.
uint32_t partition(const uint32_t* frames, uint32_t count, uint32_t frame) {
    uint32_t lo = 0;
    while (count - lo > 1) {
        const uint32_t mid = (lo + count) >> 1;
        if (frame >= frames[mid])
            lo = mid;
        else
            count = mid;
    }
    return lo;
}

} // namespace

sl_result sl_ninja_shape_create(const sl_ninja_shape_desc* desc, sl_ninja_shape** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    sl_ninja_shape_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_ninja_shape_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_model* base = desc->base;
    if (!base || base->ginja || (base->flags & SL_NINJA_COMPILE_MOTION) == 0 || (!desc->rows && desc->row_count != 0) ||
        (desc->flags & ~SL_NINJA_MORPH_NORMALIZE) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    // Each node's row: the walk's nodes without SL_NINJA_EVAL_SHAPE_SKIP take the rows in order.
    const auto nodes = static_cast<uint32_t>(base->nodes.size());
    uint32_t rows = 0;
    for (uint32_t n = 0; n < nodes && rows < desc->row_count; ++n)
        rows += (base->nodes[n].node.flags & SL_NINJA_EVAL_SHAPE_SKIP) == 0 ? 1u : 0u;
    for (uint32_t r = 0; r < rows; ++r)
        if (!valid_keys(desc->rows[r].positions, desc->rows[r].position_count) ||
            !valid_keys(desc->rows[r].normals, desc->rows[r].normal_count))
            return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_render_is_initialized() || (!base->sections.empty() && base->model.id == 0))
        return SL_ERROR_NOT_INITIALIZED;
    if (base->counts.ignored_vertex_chunks != 0)
        return SL_ERROR_UNSUPPORTED;

    auto* shape = sonar::mem_new<sl_ninja_shape>();
    if (!shape)
        return SL_ERROR_OUT_OF_MEMORY;
    const auto fail = [&](sl_result r) {
        sonar::mem_delete(shape);
        return r;
    };

    // Each node's row, and each row's channels' groups.
    Vector<uint32_t> row_of, position_group, normal_group;
    if (!row_of.resize(nodes, none) || !position_group.resize(rows, none) || !normal_group.resize(rows, none))
        return fail(SL_ERROR_OUT_OF_MEMORY);
    for (uint32_t n = 0, r = 0; n < nodes && r < rows; ++n)
        if ((base->nodes[n].node.flags & SL_NINJA_EVAL_SHAPE_SKIP) == 0)
            row_of[n] = r++;
    uint32_t total = 0;
    for (uint32_t r = 0; r < rows; ++r) {
        const sl_ninja_shape_row& row = desc->rows[r];
        if (row.position_count != 0 &&
            (position_group[r] = group_of(*shape, row.positions, row.position_count, total)) == none)
            return fail(SL_ERROR_OUT_OF_MEMORY);
        if (row.normal_count != 0 && (normal_group[r] = group_of(*shape, row.normals, row.normal_count, total)) == none)
            return fail(SL_ERROR_OUT_OF_MEMORY);
        if (total > SL_MESH_MAX_MORPH_TARGETS)
            return fail(SL_ERROR_UNSUPPORTED);
    }
    if (total == 0)
        return fail(SL_ERROR_UNSUPPORTED);

    auto* morph = sonar::mem_new<sl_ninja_morph>();
    if (!morph)
        return fail(SL_ERROR_OUT_OF_MEMORY);
    shape->morph = morph;
    morph->base = base;
    morph->key_count = total;
    morph->flags = desc->flags;
    morph->counts.struct_size = sizeof morph->counts;
    morph->counts.keys = total;

    // Each key's moves of its row's node's writes: write i of a node is its list's record i, and its normal the
    // normal channel's record of the writes with normals before it.
    const auto terms = static_cast<uint32_t>(base->terms.size());
    Vector<float> deltas;
    Vector<uint8_t> moved, turns;
    Vector<uint32_t> written, normals_written; // per node: its writes so far, and those with normals
    if (!deltas.resize(static_cast<size_t>(total) * terms * 6, 0.0f) || !moved.resize(terms, uint8_t{0}) ||
        !turns.resize(terms, uint8_t{0}) || !written.resize(nodes, 0u) || !normals_written.resize(nodes, 0u))
        return fail(SL_ERROR_OUT_OF_MEMORY);
    for (uint32_t t = 0; t < terms; ++t) {
        const Term& term = base->terms[t];
        if (term.node >= nodes)
            continue;
        const uint32_t record = written[term.node]++;
        const bool with_normal = term.kind != Kind::colour;
        const uint32_t normal_record = with_normal ? normals_written[term.node]++ : none;
        const uint32_t r = row_of[term.node];
        if (r == none)
            continue;
        const sl_ninja_shape_row& row = desc->rows[r];
        const auto move_by = [&](uint32_t g, const sl_ninja_shape_key* keys, uint32_t index, const float* from,
                                 int at) {
            const sl_ninja_shape::Group& group = shape->groups[g];
            for (uint32_t k = 0; k < group.count; ++k) {
                float* move = deltas.data() + (static_cast<size_t>(group.first + k) * terms + t) * 6 + at;
                const float* to = keys[k].values + static_cast<size_t>(index) * 3;
                for (int c = 0; c < 3; ++c) {
                    move[c] = to[c] - from[c];
                    if (!std::isfinite(move[c]))
                        move[c] = 0.0f;
                    if (move[c] != 0.0f) {
                        moved[t] = 1;
                        turns[t] = at != 0 ? uint8_t{1} : turns[t];
                    }
                }
            }
        };
        if (position_group[r] != none)
            move_by(position_group[r], row.positions, record, term.position, 0);
        if (normal_group[r] != none && with_normal)
            move_by(normal_group[r], row.normals, normal_record, term.normal, 3);
    }

    const sl_result r = sonar::ninja::make_morph_core(*morph, deltas, moved, turns);
    if (r != SL_OK)
        return fail(r);
    *out = shape;
    return SL_OK;
}

void sl_ninja_shape_destroy(sl_ninja_shape* shape) {
    if (shape)
        sonar::mem_delete(shape);
}

const sl_ninja_morph* sl_ninja_shape_morph(const sl_ninja_shape* shape) { return shape ? shape->morph : nullptr; }

uint32_t sl_ninja_shape_weights(const sl_ninja_shape* shape, float frame, float* weights, uint32_t capacity) {
    if (!shape)
        return 0;
    const uint32_t count = shape->morph->key_count;
    if (!weights)
        capacity = 0;
    if (capacity > count)
        capacity = count;
    for (uint32_t k = 0; k < capacity; ++k)
        weights[k] = 0.0f;
    if (!std::isfinite(frame) || frame < 0.0f)
        frame = 0.0f;
    // (u32)frame, as Ninja's search takes the frame's whole part.
    const uint32_t whole = frame >= 4294967296.0f ? 0xFFFFFFFFu : static_cast<uint32_t>(frame);
    for (const sl_ninja_shape::Group& group : shape->groups) {
        const uint32_t* frames = shape->frames.data() + group.at;
        const uint32_t a = partition(frames, group.count, whole);
        const uint32_t b = a < group.count - 1 ? a + 1 : 0;
        const auto span = static_cast<int32_t>(frames[b] - frames[a]);
        const float rate = span > 0 ? (frame - static_cast<float>(frames[a])) / static_cast<float>(span)
                                    : frame - static_cast<float>(frames[a]);
        if (group.first + a < capacity)
            weights[group.first + a] += 1.0f - rate;
        if (group.first + b < capacity)
            weights[group.first + b] += rate;
    }
    return count;
}
