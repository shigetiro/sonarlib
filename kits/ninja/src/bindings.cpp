// SPDX-License-Identifier: GPL-3.0-or-later
// The bindings (sl_ninja_bindings_*): compiled models bound to the addresses a game draws them from. The table keeps
// its bindings by their roots' order in one sorted list, so a find by root and an unbind of a range of memory are a
// search, and the unbind then takes the run of bindings in the range at once; each binding keeps its nodes by their
// models' order, so a find by a model's address in a binding is a search too, and a count by model address over every
// binding is one map's lookup, as is a find by an inner node. Each binding is its own allocation, so the pointers the
// table gives out stay until it is unbound.
#include <sonar/kit/ninja/ninja.h>

#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>

#include <algorithm>

namespace {

struct Binding {
    sl_ninja_binding binding{};
    sonar::Vector<sl_ninja_binding_node> nodes;
    sonar::Vector<uint64_t> inner; // the tree's nodes other than its root, in order, each once
    uint64_t order = 0;            // the table's bound count when it was bound
};

// The bindings that hold one inner node under each walk that has them (0, then SL_NINJA_COMPILE_MOTION): the one a
// find gives, the first bound of those still bound, and how many hold it.
struct Inner {
    Binding* by_walk[2] = {nullptr, nullptr};
    uint32_t holders[2] = {0, 0};
};

uint32_t inner_slot(uint32_t walk) { return walk == SL_NINJA_COMPILE_MOTION ? 1u : 0u; }

uint32_t walk_slot(uint32_t walk) { return walk == 0 ? 0u : walk == SL_NINJA_COMPILE_MOTION ? 1u : 2u; }

struct RootSlots {
    Binding* by_walk[3] = {nullptr, nullptr, nullptr};
};

// One entry of the roots' list, in the order of root, then walk.
struct Root {
    uint64_t root = 0;
    uint32_t walk = 0;
    Binding* binding = nullptr;
};

bool before(const Root& entry, uint64_t root, uint32_t walk) {
    return entry.root < root || (entry.root == root && entry.walk < walk);
}

bool node_before(const sl_ninja_binding_node& a, const sl_ninja_binding_node& b) {
    return a.model < b.model || (a.model == b.model && a.index < b.index);
}

bool valid_walk(uint32_t walk) {
    return walk == 0 || walk == SL_NINJA_COMPILE_MOTION || walk == SL_NINJA_COMPILE_MODEL;
}

} // namespace

struct sl_ninja_bindings {
    sonar::Vector<Root> roots;
    sonar::HashMap<uint64_t, RootSlots> by_root; // O(1) lookup for sl_ninja_bindings_find
    sonar::HashMap<uint64_t, uint32_t> models;   // the nodes bound at each model address
    sonar::HashMap<uint64_t, Inner> inner;       // the bindings that hold each inner node
    uint32_t nodes = 0;
    uint64_t bound = 0;
    uint64_t unbound = 0;

    size_t lower(uint64_t root, uint32_t walk) const {
        const Root* at = std::lower_bound(roots.begin(), roots.end(), root,
                                          [walk](const Root& entry, uint64_t key) { return before(entry, key, walk); });
        return static_cast<size_t>(at - roots.begin());
    }

    // Takes a binding's nodes out of the models' counts and its inner nodes out of the inner map.
    void forget(const Binding& binding) {
        for (const sl_ninja_binding_node& node : binding.nodes) {
            uint32_t* count = models.find(node.model);
            SL_ASSERT(count && *count > 0);
            if (count && --*count == 0)
                models.erase(node.model);
        }
        nodes -= static_cast<uint32_t>(binding.nodes.size());
        const uint32_t slot = inner_slot(binding.binding.walk);
        for (uint64_t node : binding.inner) {
            Inner* held = inner.find(node);
            SL_ASSERT(held && held->holders[slot] > 0);
            if (!held)
                continue;
            if (--held->holders[slot] == 0)
                held->by_walk[slot] = nullptr;
            else if (held->by_walk[slot] == &binding)
                held->by_walk[slot] = holder(node, binding.binding.walk, &binding);
            if (held->holders[0] == 0 && held->holders[1] == 0)
                inner.erase(node);
        }
    }

    // The first bound binding other than gone that holds node under walk: only when a binding that two hold goes.
    Binding* holder(uint64_t node, uint32_t walk, const Binding* gone) const {
        Binding* first = nullptr;
        for (const Root& entry : roots) {
            Binding* binding = entry.binding;
            if (!binding || binding == gone || entry.walk != walk ||
                !std::binary_search(binding->inner.begin(), binding->inner.end(), node))
                continue;
            if (!first || binding->order < first->order)
                first = binding;
        }
        return first;
    }
};

extern "C" {

sl_ninja_bindings* sl_ninja_bindings_create(void) { return sonar::mem_new<sl_ninja_bindings>(); }

void sl_ninja_bindings_destroy(sl_ninja_bindings* bindings) {
    if (!bindings)
        return;
    for (Root& entry : bindings->roots)
        sonar::mem_delete(entry.binding);
    sonar::mem_delete(bindings);
}

sl_result sl_ninja_bindings_bind(sl_ninja_bindings* bindings, const sl_ninja_binding_desc* desc,
                                 const sl_ninja_binding** out) {
    if (out)
        *out = nullptr;
    sl_ninja_binding_desc scratch;
    if (!bindings || !desc || !(desc = SL_SIZED_READ_GROWN(sl_ninja_binding_desc, inner, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!valid_walk(desc->walk) || desc->root == 0 || !desc->model || (!desc->nodes && desc->node_count) ||
        desc->reserved != 0 || (!desc->inner && desc->inner_count) ||
        (desc->inner_count && desc->walk == SL_NINJA_COMPILE_MODEL) || desc->reserved2 != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t model_nodes = sl_ninja_model_nodes(desc->model, nullptr);
    for (uint32_t i = 0; i < desc->node_count; ++i) {
        const sl_ninja_binding_node& node = desc->nodes[i];
        if (node.model == 0 || node.index >= model_nodes || node.reserved != 0)
            return SL_ERROR_INVALID_ARGUMENT;
    }
    for (uint32_t i = 0; i < desc->inner_count; ++i)
        if (desc->inner[i] == 0)
            return SL_ERROR_INVALID_ARGUMENT;
    const size_t at = bindings->lower(desc->root, desc->walk);
    if (at < bindings->roots.size() && bindings->roots[at].root == desc->root && bindings->roots[at].walk == desc->walk)
        return SL_ERROR_BUSY;
    if (bindings->nodes > UINT32_MAX - desc->node_count)
        return SL_ERROR_OUT_OF_MEMORY;

    // Everything that allocates first, so that nothing is bound when it fails.
    Binding* binding = sonar::mem_new<Binding>();
    if (!binding || !binding->nodes.assign(desc->nodes, desc->node_count) ||
        !binding->inner.assign(desc->inner, desc->inner_count) ||
        !bindings->roots.reserve(bindings->roots.size() + 1) ||
        !bindings->by_root.reserve(bindings->by_root.size() + 1) ||
        !bindings->models.reserve(bindings->models.size() + desc->node_count) ||
        !bindings->inner.reserve(bindings->inner.size() + desc->inner_count)) {
        sonar::mem_delete(binding);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    std::sort(binding->nodes.begin(), binding->nodes.end(), node_before);
    std::sort(binding->inner.begin(), binding->inner.end());
    (void)binding->inner.resize(
        static_cast<size_t>(std::unique(binding->inner.begin(), binding->inner.end()) - binding->inner.begin()));
    binding->order = bindings->bound;
    binding->binding.root = desc->root;
    binding->binding.model = desc->model;
    binding->binding.nodes = binding->nodes.data();
    binding->binding.node_count = desc->node_count;
    binding->binding.walk = desc->walk;
    binding->binding.user = desc->user;

    // The reserves leave room, so neither the insert nor the counts can fail.
    Root entry;
    entry.root = desc->root;
    entry.walk = desc->walk;
    entry.binding = binding;
    (void)bindings->roots.emplace_back(entry);
    std::rotate(bindings->roots.begin() + at, bindings->roots.end() - 1, bindings->roots.end());
    bindings->by_root.try_emplace(desc->root, RootSlots{}).value->by_walk[walk_slot(desc->walk)] = binding;
    for (const sl_ninja_binding_node& node : binding->nodes)
        ++*bindings->models.try_emplace(node.model, 0u).value;
    const uint32_t slot = inner_slot(desc->walk);
    for (uint64_t node : binding->inner) {
        Inner* held = bindings->inner.try_emplace(node, Inner{}).value;
        if (held->holders[slot]++ == 0)
            held->by_walk[slot] = binding;
    }
    bindings->nodes += desc->node_count;
    ++bindings->bound;
    if (out)
        *out = &binding->binding;
    return SL_OK;
}

const sl_ninja_binding* sl_ninja_bindings_find(const sl_ninja_bindings* bindings, uint64_t root, uint32_t walk) {
    if (!bindings || !valid_walk(walk))
        return nullptr;
    const RootSlots* slots = bindings->by_root.find(root);
    const Binding* binding = slots ? slots->by_walk[walk_slot(walk)] : nullptr;
    return binding ? &binding->binding : nullptr;
}

const sl_ninja_binding* sl_ninja_bindings_find_inner(const sl_ninja_bindings* bindings, uint64_t node, uint32_t walk) {
    if (!bindings || (walk != 0 && walk != SL_NINJA_COMPILE_MOTION))
        return nullptr;
    const Inner* held = bindings->inner.find(node);
    const Binding* binding = held ? held->by_walk[inner_slot(walk)] : nullptr;
    return binding ? &binding->binding : nullptr;
}

uint32_t sl_ninja_binding_find_node(const sl_ninja_binding* binding, uint64_t model, uint32_t* first) {
    if (first)
        *first = 0;
    if (!binding)
        return 0;
    const sl_ninja_binding_node* begin = binding->nodes;
    const sl_ninja_binding_node* end = begin + binding->node_count;
    const sl_ninja_binding_node* lo = std::lower_bound(
        begin, end, model, [](const sl_ninja_binding_node& node, uint64_t key) { return node.model < key; });
    const sl_ninja_binding_node* hi = std::upper_bound(
        lo, end, model, [](uint64_t key, const sl_ninja_binding_node& node) { return key < node.model; });
    if (lo != hi && first)
        *first = static_cast<uint32_t>(lo - begin);
    return static_cast<uint32_t>(hi - lo);
}

uint32_t sl_ninja_bindings_model_count(const sl_ninja_bindings* bindings, uint64_t model) {
    if (!bindings)
        return 0;
    const uint32_t* count = bindings->models.find(model);
    return count ? *count : 0;
}

uint32_t sl_ninja_bindings_unbind(sl_ninja_bindings* bindings, uint64_t start, uint64_t size,
                                  sl_ninja_unbound_fn unbound, void* context) {
    if (!bindings || size == 0)
        return 0;
    const uint64_t last = size - 1 > UINT64_MAX - start ? UINT64_MAX : start + (size - 1);
    const size_t first = bindings->lower(start, 0);
    size_t end = first;
    while (end < bindings->roots.size() && bindings->roots[end].root <= last)
        ++end;
    if (end == first)
        return 0;
    for (size_t i = first; i < end; ++i) {
        Binding* binding = bindings->roots[i].binding;
        if (RootSlots* slots = bindings->by_root.find(bindings->roots[i].root)) {
            slots->by_walk[walk_slot(bindings->roots[i].walk)] = nullptr;
            if (!slots->by_walk[0] && !slots->by_walk[1] && !slots->by_walk[2])
                bindings->by_root.erase(bindings->roots[i].root);
        }
        if (unbound)
            unbound(&binding->binding, context);
        bindings->forget(*binding);
        sonar::mem_delete(binding);
        bindings->roots[i].binding = nullptr; // so that a later forget's holder search passes it
    }
    const size_t count = end - first;
    std::move(bindings->roots.begin() + end, bindings->roots.end(), bindings->roots.begin() + first);
    (void)bindings->roots.resize(bindings->roots.size() - count);
    bindings->unbound += count;
    return static_cast<uint32_t>(count);
}

sl_result sl_ninja_bindings_get_counts(const sl_ninja_bindings* bindings, sl_ninja_bindings_counts* out) {
    if (!bindings || !out || !SL_SIZED_CHECK(sl_ninja_bindings_counts, out))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_ninja_bindings_counts counts{};
    counts.bindings = static_cast<uint32_t>(bindings->roots.size());
    counts.nodes = bindings->nodes;
    counts.model_addresses = static_cast<uint32_t>(bindings->models.size());
    counts.bound = bindings->bound;
    counts.unbound = bindings->unbound;
    return SL_SIZED_WRITE(sl_ninja_bindings_counts, out, counts) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

} // extern "C"
