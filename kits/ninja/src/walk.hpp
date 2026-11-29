// SPDX-License-Identifier: GPL-3.0-or-later
// An object tree's walk, as the chunk and Ginja draws make it: the static walk (transform_chunk_object_tree,
// traverse_model_node_tree) and the motion walks, each node before its children, a node's model drawn as it is
// visited. Shared by the chunk and Ginja compiles, which differ only in what a node's model holds.
#pragma once

#include "compile.hpp"
#include "read.hpp"

#include <sonar/base/hash.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/kit/ninja/ninja.h>

#include <cstdint>

namespace sonar::ninja {

inline void mix_key(sl_ninja_model& m, uint64_t v) { m.key = hash_combine(m.key, v); }

// SL_NINJA_COMPILE_MODEL's one node: the identity transform, its model at address, which must have size bytes.
inline sl_result single_node(const sl_ninja_source& source, uint32_t address, size_t size, sl_ninja_model& m) {
    if (!Reader(source).bytes(address, size))
        return SL_ERROR_NOT_FOUND;
    sl_ninja_model_node n{};
    n.node.flags = SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL;
    n.node.scale[0] = n.node.scale[1] = n.node.scale[2] = 1.0f;
    n.node.quaternion[3] = 1.0f;
    n.model = address;
    n.parent = -1;
    if (!m.nodes.push_back(n))
        return SL_ERROR_OUT_OF_MEMORY;
    mix_key(m, n.node.flags);
    return SL_OK;
}

// Walks the tree whose root object is at root into m.nodes, mixing each node's flags and parent into m.key, and calls
// visit(index, model) for each node whose model the draw draws, or every node's with SL_NINJA_COMPILE_ALL_NODES, in
// the draw's order; visit returns false to stop the walk, which then returns SL_ERROR_OUT_OF_MEMORY. The static walk
// reads address 0 for a 0 model not hidden and a 0 child not broken off, as it has no check: those count as
// null_reads and are none here. The motion walks check both and ignore SL_NINJA_EVAL_BREAK. A node that loops, or
// past node_limit, or unreadable, counts as unreadable.
template <class Visit>
sl_result walk_tree(const sl_ninja_source& source, uint32_t root, sl_ninja_model& m, Visit&& visit) {
    struct Pending {
        uint32_t address;
        int32_t parent;
    };
    const bool motion = (m.flags & SL_NINJA_COMPILE_MOTION) != 0;
    const bool all = (m.flags & SL_NINJA_COMPILE_ALL_NODES) != 0; // a hidden node's model visited too
    Vector<Pending> stack;
    Vector<int32_t> path;                // the visited node's ancestors, root first
    HashMap<uint32_t, uint32_t> on_path; // addresses on path, with their counts
    HashMap<uint64_t, uint8_t> seen;     // (parent + 1, address) pairs visited: a sibling list that loops
    if (!stack.push_back(Pending{root, -1}))
        return SL_ERROR_OUT_OF_MEMORY;
    while (!stack.empty()) {
        const Pending at = stack.back();
        stack.pop_back();
        while (!path.empty() && path.back() != at.parent) {
            if (uint32_t* count = on_path.find(m.nodes[static_cast<size_t>(path.back())].address))
                --*count;
            path.pop_back();
        }
        const uint32_t* ancestors = on_path.find(at.address);
        const uint64_t pair = static_cast<uint64_t>(static_cast<uint32_t>(at.parent + 1)) << 32 | at.address;
        if ((ancestors && *ancestors > 0) || m.nodes.size() >= node_limit) {
            ++m.counts.unreadable;
            continue;
        }
        const auto visited = seen.try_emplace(pair, uint8_t{1});
        if (!visited.value)
            return SL_ERROR_OUT_OF_MEMORY;
        if (!visited.inserted) {
            ++m.counts.unreadable;
            continue;
        }
        sl_ninja_object object{};
        if (sl_ninja_read_object(&source, at.address, &object) != SL_OK) {
            if (m.nodes.empty())
                return SL_ERROR_NOT_FOUND;
            ++m.counts.unreadable;
            continue;
        }
        const auto index = static_cast<int32_t>(m.nodes.size());
        sl_ninja_model_node n{};
        n.node = object.node;
        n.address = at.address;
        n.model = object.model;
        n.parent = at.parent;
        if (!m.nodes.push_back(n) || !path.push_back(index))
            return SL_ERROR_OUT_OF_MEMORY;
        const auto count = on_path.try_emplace(at.address, 0u);
        if (!count.value)
            return SL_ERROR_OUT_OF_MEMORY;
        ++*count.value;
        mix_key(m, n.node.flags);
        mix_key(m, static_cast<uint32_t>(n.parent));

        const bool hidden = (object.node.flags & SL_NINJA_EVAL_HIDE) != 0;
        const bool broken = !motion && (object.node.flags & SL_NINJA_EVAL_BREAK) != 0;
        if (!motion) {
            m.counts.null_reads += !object.model && !hidden ? 1u : 0u;
            m.counts.null_reads += !object.child && !broken ? 1u : 0u;
        }
        if (object.model && (!hidden || all) && !visit(static_cast<uint32_t>(index), object.model))
            return SL_ERROR_OUT_OF_MEMORY;
        if (object.sibling && !stack.push_back(Pending{object.sibling, at.parent}))
            return SL_ERROR_OUT_OF_MEMORY;
        if (object.child && !broken && !stack.push_back(Pending{object.child, index}))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    return SL_OK;
}

} // namespace sonar::ninja
