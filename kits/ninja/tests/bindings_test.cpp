// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's bindings: roots bound to compiled models and found by root and walk, trees found by their inner nodes,
// nodes found by their models' addresses and counted over every binding, binds refused whole, and unbinds by range
// taking exactly the roots inside it, in their order, whatever order they were bound in.
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "sl_test.hpp"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

using namespace ninja_test;

namespace {

// A tree of three nodes, root, child and the child's sibling, no lists: three nodes in the compiled model.
struct Tree {
    Built b;
    uint32_t root = 0;
    sl_ninja_model* model = nullptr;
    Tree() {
        Image& im = b.image;
        root = object(im, 0x7);
        const uint32_t child = object(im, 0x7);
        const uint32_t sibling = object(im, 0x7);
        set_child(im, root, child);
        set_sibling(im, child, sibling);
        REQUIRE_EQ(sl_ninja_compile_chunk(b.src(), root, SL_NINJA_COMPILE_ALL_NODES, &model), SL_OK);
        REQUIRE_EQ(sl_ninja_model_nodes(model, nullptr), 3u);
    }
    ~Tree() { sl_ninja_model_release(model); }
};

sl_ninja_binding_desc desc_of(uint64_t root, const sl_ninja_model* model, const sl_ninja_binding_node* nodes,
                              uint32_t count, uint32_t walk = 0) {
    sl_ninja_binding_desc d{};
    d.root = root;
    d.walk = walk;
    d.model = model;
    d.nodes = nodes;
    d.node_count = count;
    return d;
}

sl_ninja_bindings_counts counts_of(const sl_ninja_bindings* table) {
    sl_ninja_bindings_counts c{};
    REQUIRE_EQ(sl_ninja_bindings_get_counts(table, &c), SL_OK);
    return c;
}

struct Unbound {
    std::vector<uint64_t> roots;
    std::vector<void*> users;
};
void collect(const sl_ninja_binding* binding, void* context) {
    auto* u = static_cast<Unbound*>(context);
    u->roots.push_back(binding->root);
    u->users.push_back(binding->user);
}

} // namespace

TEST_CASE("bindings find a root by its walk and its nodes by their models' addresses") {
    Tree tree;
    sl_ninja_bindings* table = sl_ninja_bindings_create();
    REQUIRE(table);
    // Given out of order, a model address drawn by two nodes.
    const sl_ninja_binding_node nodes[] = {{0x9000, 2, 0}, {0x8000, 0, 0}, {0x9000, 1, 0}};
    int user = 0;
    sl_ninja_binding_desc d = desc_of(0x1000, tree.model, nodes, 3);
    d.user = &user;
    const sl_ninja_binding* bound = nullptr;
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &d, &bound), SL_OK);
    REQUIRE(bound);
    CHECK_EQ(bound->root, 0x1000u);
    CHECK_EQ(bound->model, tree.model);
    CHECK_EQ(bound->walk, 0u);
    CHECK_EQ(bound->user, static_cast<void*>(&user));
    REQUIRE_EQ(bound->node_count, 3u);
    CHECK_EQ(bound->nodes[0].model, 0x8000u);
    CHECK_EQ(bound->nodes[1].model, 0x9000u);
    CHECK_EQ(bound->nodes[1].index, 1u);
    CHECK_EQ(bound->nodes[2].index, 2u);

    CHECK_EQ(sl_ninja_bindings_find(table, 0x1000, 0), bound);
    CHECK(sl_ninja_bindings_find(table, 0x1000, SL_NINJA_COMPILE_MOTION) == nullptr);
    CHECK(sl_ninja_bindings_find(table, 0x1001, 0) == nullptr);
    CHECK(sl_ninja_bindings_find(nullptr, 0x1000, 0) == nullptr);

    uint32_t first = 99;
    CHECK_EQ(sl_ninja_binding_find_node(bound, 0x9000, &first), 2u);
    CHECK_EQ(first, 1u);
    CHECK_EQ(sl_ninja_binding_find_node(bound, 0x8000, &first), 1u);
    CHECK_EQ(first, 0u);
    first = 99;
    CHECK_EQ(sl_ninja_binding_find_node(bound, 0x8800, &first), 0u);
    CHECK_EQ(first, 0u);
    CHECK_EQ(sl_ninja_binding_find_node(bound, 0x9000, nullptr), 2u);
    CHECK_EQ(sl_ninja_binding_find_node(nullptr, 0x9000, &first), 0u);

    // The same root under the motion walk is a second binding; its nodes add to the models' counts.
    const sl_ninja_binding_node motion[] = {{0x9000, 0, 0}};
    d = desc_of(0x1000, tree.model, motion, 1, SL_NINJA_COMPILE_MOTION);
    const sl_ninja_binding* second = nullptr;
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &d, &second), SL_OK);
    CHECK(second != bound);
    CHECK_EQ(sl_ninja_bindings_find(table, 0x1000, SL_NINJA_COMPILE_MOTION), second);
    CHECK_EQ(sl_ninja_bindings_find(table, 0x1000, 0), bound);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x9000), 3u);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x8000), 1u);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x8001), 0u);
    CHECK_EQ(sl_ninja_bindings_model_count(nullptr, 0x9000), 0u);

    const sl_ninja_bindings_counts c = counts_of(table);
    CHECK_EQ(c.bindings, 2u);
    CHECK_EQ(c.nodes, 4u);
    CHECK_EQ(c.model_addresses, 2u);
    CHECK_EQ(c.bound, 2u);
    CHECK_EQ(c.unbound, 0u);
    sl_ninja_bindings_destroy(table);
    sl_ninja_bindings_destroy(nullptr);
}

TEST_CASE("bindings refuse a bad bind whole and a root bound twice") {
    Tree tree;
    sl_ninja_bindings* table = sl_ninja_bindings_create();
    REQUIRE(table);
    const sl_ninja_binding_node good[] = {{0x8000, 0, 0}, {0x8100, 2, 0}};
    const sl_ninja_binding_node past[] = {{0x8000, 0, 0}, {0x8100, 3, 0}};
    const sl_ninja_binding_node zero[] = {{0, 0, 0}};
    const sl_ninja_binding_node reserved[] = {{0x8000, 0, 1}};
    const sl_ninja_binding* out = reinterpret_cast<const sl_ninja_binding*>(uintptr_t{1});

    sl_ninja_binding_desc d = desc_of(0x1000, tree.model, past, 2);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK(out == nullptr);
    d = desc_of(0x1000, tree.model, zero, 1);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, tree.model, reserved, 1);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, tree.model, nullptr, 1);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, nullptr, good, 2);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0, tree.model, good, 2);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, tree.model, good, 2, SL_NINJA_COMPILE_ALL_NODES);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, tree.model, good, 2);
    d.reserved = 1;
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, tree.model, good, 2);
    d.struct_size = 4;
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_bindings_bind(nullptr, &d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    d = desc_of(0x1000, tree.model, good, 2);
    CHECK_EQ(sl_ninja_bindings_bind(table, nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_bindings_counts c = counts_of(table);
    CHECK_EQ(c.bindings, 0u);
    CHECK_EQ(c.nodes, 0u);
    CHECK_EQ(c.model_addresses, 0u);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x8000), 0u);

    // No nodes is a binding too: a root found, no model address counted.
    d = desc_of(0x2000, tree.model, nullptr, 0, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_OK);
    REQUIRE_EQ(sl_ninja_bindings_bind(table, (d = desc_of(0x1000, tree.model, good, 2), &d), nullptr), SL_OK);
    CHECK_EQ(sl_ninja_bindings_bind(table, &d, &out), SL_ERROR_BUSY);
    CHECK(out == nullptr);
    c = counts_of(table);
    CHECK_EQ(c.bindings, 2u);
    CHECK_EQ(c.nodes, 2u);
    CHECK_EQ(c.bound, 2u);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x8100), 1u);

    sl_ninja_bindings_counts small{};
    small.struct_size = 4;
    CHECK_EQ(sl_ninja_bindings_get_counts(table, &small), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_bindings_get_counts(table, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_bindings_get_counts(nullptr, &c), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_bindings_destroy(table);
}

TEST_CASE("bindings unbind exactly the roots in a range, in their order") {
    Tree tree;
    sl_ninja_bindings* table = sl_ninja_bindings_create();
    REQUIRE(table);
    // Roots bound out of order, each with a node at its own model address and one at a shared one.
    const uint64_t roots[] = {0x5000, 0x1000, 0x3000, 0x2FFF, 0x4000, 0x3FFF, 0xFFFFFFFFFFFFFFF0ull};
    std::vector<std::vector<sl_ninja_binding_node>> nodes;
    for (uint64_t root : roots)
        nodes.push_back({{root + 0x100, 0, 0}, {0x7777, 1, 0}});
    for (size_t i = 0; i < std::size(roots); ++i) {
        sl_ninja_binding_desc d = desc_of(roots[i], tree.model, nodes[i].data(), 2);
        d.user = reinterpret_cast<void*>(uintptr_t{i + 1});
        REQUIRE_EQ(sl_ninja_bindings_bind(table, &d, nullptr), SL_OK);
    }
    // And the motion walk at 0x3000.
    sl_ninja_binding_desc motion = desc_of(0x3000, tree.model, nullptr, 0, SL_NINJA_COMPILE_MOTION);
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &motion, nullptr), SL_OK);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x7777), 7u);

    Unbound u;
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0x3000, 0, collect, &u), 0u);
    CHECK_EQ(sl_ninja_bindings_unbind(nullptr, 0x3000, 0x1000, collect, &u), 0u);
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0x1001, 0x1FFE, collect, &u), 0u); // ends at 0x2FFE
    CHECK(u.roots.empty());

    // [0x2FFF, 0x4000): 0x2FFF, both walks at 0x3000 and 0x3FFF; not 0x4000.
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0x2FFF, 0x1001, collect, &u), 4u);
    REQUIRE_EQ(u.roots.size(), 4u);
    CHECK_EQ(u.roots[0], 0x2FFFu);
    CHECK_EQ(u.roots[1], 0x3000u);
    CHECK_EQ(u.roots[2], 0x3000u);
    CHECK_EQ(u.roots[3], 0x3FFFu);
    CHECK_EQ(u.users[0], reinterpret_cast<void*>(uintptr_t{4}));
    CHECK(sl_ninja_bindings_find(table, 0x3000, 0) == nullptr);
    CHECK(sl_ninja_bindings_find(table, 0x3000, SL_NINJA_COMPILE_MOTION) == nullptr);
    CHECK(sl_ninja_bindings_find(table, 0x4000, 0) != nullptr);
    CHECK(sl_ninja_bindings_find(table, 0x1000, 0) != nullptr);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x7777), 4u);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x3100), 0u);
    CHECK_EQ(sl_ninja_bindings_model_count(table, 0x4100), 1u);

    // A range past the address space's end ends there; no callback is fine.
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0xFFFFFFFFFFFFFF00ull, 0x1000, nullptr, nullptr), 1u);
    CHECK(sl_ninja_bindings_find(table, 0xFFFFFFFFFFFFFFF0ull, 0) == nullptr);

    // Bound again where it was unbound.
    sl_ninja_binding_desc again = desc_of(0x3000, tree.model, nodes[2].data(), 2);
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &again, nullptr), SL_OK);
    sl_ninja_bindings_counts c = counts_of(table);
    CHECK_EQ(c.bindings, 4u);
    CHECK_EQ(c.nodes, 8u);
    CHECK_EQ(c.model_addresses, 5u);
    CHECK_EQ(c.bound, 9u);
    CHECK_EQ(c.unbound, 5u);

    // Everything.
    u = {};
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0, UINT64_MAX, collect, &u), 4u);
    REQUIRE_EQ(u.roots.size(), 4u);
    CHECK_EQ(u.roots[0], 0x1000u);
    CHECK_EQ(u.roots[1], 0x3000u);
    CHECK_EQ(u.roots[2], 0x4000u);
    CHECK_EQ(u.roots[3], 0x5000u);
    c = counts_of(table);
    CHECK_EQ(c.bindings, 0u);
    CHECK_EQ(c.nodes, 0u);
    CHECK_EQ(c.model_addresses, 0u);
    CHECK_EQ(c.unbound, 9u);
    sl_ninja_bindings_destroy(table);
}

TEST_CASE("bindings find a tree by an inner node under its walk while a tree that holds it is bound") {
    Tree tree;
    sl_ninja_bindings* table = sl_ninja_bindings_create();
    REQUIRE(table);
    const sl_ninja_binding_node nodes[] = {{0x8000, 0, 0}};
    // Given out of order and one twice: each counts once.
    const uint64_t inner[] = {0x1100, 0x1080, 0x1100};
    sl_ninja_binding_desc d = desc_of(0x1000, tree.model, nodes, 1);
    d.inner = inner;
    d.inner_count = 3;
    const sl_ninja_binding* still = nullptr;
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &d, &still), SL_OK);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, 0) == still);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1100, 0) == still);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1000, 0) == nullptr); // the root is found by sl_ninja_bindings_find
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, SL_NINJA_COMPILE_MOTION) == nullptr);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, SL_NINJA_COMPILE_MODEL) == nullptr);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, SL_NINJA_COMPILE_ALL_NODES) == nullptr);
    CHECK(sl_ninja_bindings_find_inner(nullptr, 0x1080, 0) == nullptr);

    // The same tree under the motion walk, and a tree bound later that holds 0x1100 as well.
    d.walk = SL_NINJA_COMPILE_MOTION;
    const sl_ninja_binding* motion = nullptr;
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &d, &motion), SL_OK);
    const uint64_t shared[] = {0x1100};
    sl_ninja_binding_desc later = desc_of(0x2000, tree.model, nullptr, 0);
    later.inner = shared;
    later.inner_count = 1;
    const sl_ninja_binding* other = nullptr;
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &later, &other), SL_OK);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, SL_NINJA_COMPILE_MOTION) == motion);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, 0) == still);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1100, 0) == still);

    // Refused whole: NULL inner nodes with a count, one at 0, inner nodes under the model walk, reserved2.
    const uint64_t zero[] = {0x3080, 0};
    sl_ninja_binding_desc bad = desc_of(0x3000, tree.model, nullptr, 0);
    bad.inner_count = 1;
    CHECK_EQ(sl_ninja_bindings_bind(table, &bad, nullptr), SL_ERROR_INVALID_ARGUMENT);
    bad.inner = zero;
    bad.inner_count = 2;
    CHECK_EQ(sl_ninja_bindings_bind(table, &bad, nullptr), SL_ERROR_INVALID_ARGUMENT);
    bad.inner_count = 1;
    bad.walk = SL_NINJA_COMPILE_MODEL;
    CHECK_EQ(sl_ninja_bindings_bind(table, &bad, nullptr), SL_ERROR_INVALID_ARGUMENT);
    bad.walk = 0;
    bad.reserved2 = 1;
    CHECK_EQ(sl_ninja_bindings_bind(table, &bad, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK(sl_ninja_bindings_find_inner(table, 0x3080, 0) == nullptr);
    CHECK_EQ(counts_of(table).bindings, 3u);

    // A desc of the size before the inner nodes binds none.
    bad.reserved2 = 0;
    bad.struct_size = static_cast<uint32_t>(offsetof(sl_ninja_binding_desc, inner));
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &bad, nullptr), SL_OK);
    CHECK(sl_ninja_bindings_find(table, 0x3000, 0) != nullptr);
    CHECK(sl_ninja_bindings_find_inner(table, 0x3080, 0) == nullptr);

    // The first tree unbound: its inner nodes go under both walks, and the one the later tree holds is found there.
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0x1000, 1, nullptr, nullptr), 2u);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, 0) == nullptr);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1080, SL_NINJA_COMPILE_MOTION) == nullptr);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1100, 0) == other);
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0x2000, 1, nullptr, nullptr), 1u);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1100, 0) == nullptr);

    // Both holders unbound by one range, the first bound passing its node to the other on the way.
    REQUIRE_EQ(sl_ninja_bindings_bind(table, (d.walk = 0, &d), nullptr), SL_OK);
    REQUIRE_EQ(sl_ninja_bindings_bind(table, &later, nullptr), SL_OK);
    CHECK_EQ(sl_ninja_bindings_unbind(table, 0x1000, 0x1001, nullptr, nullptr), 2u);
    CHECK(sl_ninja_bindings_find_inner(table, 0x1100, 0) == nullptr);
    sl_ninja_bindings_destroy(table);
}
