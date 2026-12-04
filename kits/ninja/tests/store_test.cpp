// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's store: a chunk model's bytes as goldens, the read refusing every kind of bad input and every cut, the
// core model made only when the render module runs, and SL_NINJA_COMPILE_ALL_NODES compiling a hidden node's lists.
// kit_ninja_store writes and reads every model the other tests compile.
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "frames.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

std::vector<uint8_t> bytes_of(const sl_ninja_model* model) {
    const size_t size = sl_ninja_model_write(model, nullptr, 0);
    std::vector<uint8_t> bytes(size);
    REQUIRE(size != 0);
    REQUIRE_EQ(sl_ninja_model_write(model, bytes.data(), bytes.size()), size);
    return bytes;
}

// The read of size bytes of data; *out NULL whenever it fails.
sl_result read(const void* data, size_t size) {
    auto* out = reinterpret_cast<sl_ninja_model*>(uintptr_t{1});
    const sl_result r = sl_ninja_model_read(data, size, &out);
    CHECK_EQ(r == SL_OK, out != nullptr);
    sl_ninja_model_release(out);
    return r;
}
sl_result read(const std::vector<uint8_t>& bytes) { return read(bytes.data(), bytes.size()); }

uint64_t fnv(const std::vector<uint8_t>& bytes) {
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint8_t b : bytes)
        h = (h ^ b) * 0x100000001B3ull;
    return h;
}

void put32(std::vector<uint8_t>& bytes, size_t at, uint32_t v) {
    for (size_t i = 0; i < 4; ++i)
        bytes[at + i] = static_cast<uint8_t>(v >> (8 * i));
}

void dump(const char* name, const std::vector<uint8_t>& bytes) {
    std::printf("%s: %zu bytes, fnv %016llx\n", name, bytes.size(), static_cast<unsigned long long>(fnv(bytes)));
    for (size_t i = 0; i < bytes.size(); ++i)
        std::printf("0x%02X,%s", bytes[i], i % 16 == 15 ? "\n" : " ");
    std::printf("\n");
}

// A model with no lists at 0x200, as ninja_c.c compiles it.
struct Empty {
    uint8_t data[8] = {};
    sl_ninja_buffer buffer{data, sizeof data, 0x200};
    sl_ninja_source source{};
    Empty() { source.memory = sl_ninja_buffer_memory, source.user = &buffer; }
};

// The tree of compile_test's walk, its middle node hidden: the root writes slots 0 to 2; the hidden child draws
// them and writes slots 3 to 5; the child's sibling draws 3 to 5.
struct HiddenTree {
    Built b;
    uint32_t root = 0;
    HiddenTree() {
        Image& im = b.image;
        root = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 5, 0, 0);
        const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL | SL_NINJA_EVAL_HIDE, 0, 2);
        const uint32_t sibling = object(im, 0x7);
        set_child(im, root, child);
        set_sibling(im, child, sibling);
        const uint32_t writes = model(im);
        const uint32_t v = im.at();
        vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
        vertices_end(im);
        set_lists(im, writes, v, 0);
        const uint32_t hidden = model(im);
        const uint32_t hv = im.at();
        vertices_29(im, 3, {{0, 0, 1}, {1, 0, 1}, {0, 1, 1}});
        vertices_end(im);
        const uint32_t hp = im.at();
        strips(im, 0x40, 0, {{0, 1, 2}});
        polygons_end(im);
        set_lists(im, hidden, hv, hp);
        const uint32_t draws = model(im);
        const uint32_t p = im.at();
        strips(im, 0x40, 0, {{3, 4, 5}});
        polygons_end(im);
        set_lists(im, draws, 0, p);
        set_model(im, root, writes);
        set_model(im, child, hidden);
        set_model(im, sibling, draws);
    }
};

// Bytes from where a chunk model's terms start: the header, the counts, the nodes, the joint count and the view joint,
// and the terms' count.
size_t terms_at(const sl_ninja_model& m) {
    const size_t n = m.nodes.size();
    return 32 + 100 + 4 + 72 * n + 8 + 4;
}

} // namespace

TEST_CASE("kit ninja: the store writes a model with no lists as these bytes") {
    static const uint8_t golden[] = {
        // header: "SLNM", version, size, kind chunk, flags MODEL, 0, key
        0x53,
        0x4C,
        0x4E,
        0x4D,
        0x05,
        0x00,
        0x00,
        0x00,
        0x54,
        0x01,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x02,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x45,
        0x2D,
        0x86,
        0x66,
        0x55,
        0x46,
        0x54,
        0xE7,
        // the counts' 25 words
        0x01,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        // 1 node
        0x01,
        0x00,
        0x00,
        0x00,
        // the node
        0x07,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x80,
        0x3F,
        0x00,
        0x00,
        0x80,
        0x3F,
        0x00,
        0x00,
        0x80,
        0x3F,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x80,
        0x3F,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x02,
        0x00,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x01,
        0x00,
        0x00,
        0x00,
        // joint count, view joint
        0x01,
        0x00,
        0x00,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        // 0 terms
        0x00,
        0x00,
        0x00,
        0x00,
        // 1 value
        0x01,
        0x00,
        0x00,
        0x00,
        // value 0
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        // 0 strips
        0x00,
        0x00,
        0x00,
        0x00,
        // the end state
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x05,
        0x01,
        0x01,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x00,
        0x00,
        0x00,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x00,
        0x00,
        0x00,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x00,
        0x00,
        0x00,
        0x00,
        0xFF,
        0xFF,
        0xFF,
        0xFF,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        0x00,
        // 0 sections
        0x00,
        0x00,
        0x00,
        0x00,
        // 0 vertices
        0x00,
        0x00,
        0x00,
        0x00,
        // 0 parts
        0x00,
        0x00,
        0x00,
        0x00,
        // 0 indices
        0x00,
        0x00,
        0x00,
        0x00,
        // 0 joint maps
        0x00,
        0x00,
        0x00,
        0x00,
    };
    Empty e;
    Compiled c(&e.source, 0x200, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const std::vector<uint8_t> bytes = bytes_of(c.model);
    const bool same = bytes.size() == sizeof golden && std::memcmp(bytes.data(), golden, sizeof golden) == 0;
    CHECK(same);
    if (!same)
        dump("empty", bytes);
    // The header: "SLNM", the version, the size, a chunk model, its flags, 0, its key.
    REQUIRE(bytes.size() >= 32);
    CHECK_EQ(std::memcmp(bytes.data(), "SLNM", 4), 0);
    CHECK_EQ(bytes[4], sl_ninja_compile_version());
    CHECK_EQ(bytes[8] | bytes[9] << 8, static_cast<int>(bytes.size()));
    CHECK_EQ(bytes[16], static_cast<uint8_t>(SL_NINJA_COMPILE_MODEL));
    uint64_t key = 0;
    for (size_t i = 8; i-- > 0;)
        key = key << 8 | bytes[24 + i];
    CHECK_EQ(key, sl_ninja_model_key(c.model));
}

TEST_CASE("kit ninja: the store writes the square and the tree as bytes of these sizes and hashes") {
    struct Expect {
        const char* name;
        uint32_t flags;
        size_t size;
        uint64_t hash;
    };
    // A change to any of these is a change to the format or to the compile: bump compile_version (compile.hpp).
    static const Expect square[] = {{"square", SL_NINJA_COMPILE_MODEL, 952, 0xeb7c07d6f10b8b84ull}};
    static const Expect tree[] = {{"tree", 0, 848, 0xae46f1e8a11403d2ull},
                                  {"tree motion", SL_NINJA_COMPILE_MOTION, 848, 0x25651524d7302bcdull},
                                  {"tree all nodes", SL_NINJA_COMPILE_ALL_NODES, 1460, 0x9da1cbc0a8cdc36cull}};
    const auto check = [](const Expect& e, const sl_ninja_model* model) {
        const std::vector<uint8_t> bytes = bytes_of(model);
        const bool same = bytes.size() == e.size && fnv(bytes) == e.hash;
        CHECK(same);
        if (!same)
            std::printf("%s: {\"%s\", 0x%x, %zu, 0x%016llxull}\n", e.name, e.name, e.flags, bytes.size(),
                        static_cast<unsigned long long>(fnv(bytes)));
    };
    Built b;
    const uint32_t m = square_model(b.image, 0);
    Compiled c(b.src(), m, square[0].flags);
    REQUIRE_EQ(c.result, SL_OK);
    check(square[0], c.model);
    HiddenTree t;
    for (const Expect& e : tree) {
        Compiled ct(t.b.src(), t.root, e.flags);
        REQUIRE_EQ(ct.result, SL_OK);
        check(e, ct.model);
    }
}

TEST_CASE("kit ninja: the store's write gives its size, and writes nothing to a buffer too small") {
    Built b;
    const uint32_t m = square_model(b.image, 0);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(sl_ninja_model_write(nullptr, nullptr, 0), size_t{0});
    const size_t size = sl_ninja_model_write(c.model, nullptr, 0);
    REQUIRE(size > 32);
    std::vector<uint8_t> bytes(size + 1, 0xAB);
    CHECK_EQ(sl_ninja_model_write(c.model, bytes.data(), size - 1), size);
    for (uint8_t x : bytes)
        CHECK_EQ(x, 0xAB);
    CHECK_EQ(sl_ninja_model_write(c.model, bytes.data(), size + 1), size);
    CHECK_EQ(bytes[size], 0xAB);
    bytes.resize(size);
    CHECK(bytes == bytes_of(c.model));
    CHECK_EQ(read(bytes), SL_OK);
}

TEST_CASE("kit ninja: the store's read makes the core model only while the render module runs") {
    Built b;
    const uint32_t m = square_model(b.image, 0);
    std::vector<uint8_t> bytes;
    {
        Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL); // before the render module: no core model
        REQUIRE_EQ(c.result, SL_OK);
        CHECK_EQ(c.model->model.id, 0u);
        bytes = bytes_of(c.model);
    }
    sl_ninja_model* early = nullptr;
    REQUIRE_EQ(sl_ninja_model_read(bytes.data(), bytes.size(), &early), SL_OK);
    CHECK_EQ(early->model.id, 0u);
    CHECK_EQ(early->mesh_count, 0u);
    CHECK_EQ(early->meshes[0].id, 0u);
    CHECK_EQ(early->sections[0].mesh, 0u); // the sections' meshes are made all the same
    CHECK(bytes_of(early) == bytes);
    {
        Library lib;
        Draw draw;
        sl_ninja_model* late = nullptr;
        REQUIRE_EQ(sl_ninja_model_read(bytes.data(), bytes.size(), &late), SL_OK);
        CHECK(late->model.id != 0);
        CHECK_EQ(late->mesh_count, 1u);
        CHECK(late->meshes[0].id != 0);
        const sl_mat34 matrices[1] = {identity};
        sl_ninja_chunk_desc d{};
        d.matrices = matrices;
        d.matrix_count = 1;
        d.start.texture = -1;
        Frame f(draw.get(), early, d);
        CHECK_EQ(f.result, SL_ERROR_NOT_INITIALIZED);
        Frame g(draw.get(), late, d);
        CHECK_EQ(g.result, SL_OK);
        CHECK_EQ(g.out.sections, 1u);
        CHECK_EQ(g.draws(), 1u);
        sl_ninja_model_release(late);
    }
    sl_ninja_model_release(early);
}

TEST_CASE("kit ninja: the store's read refuses a model cut at any length, or with a byte more") {
    Built b;
    const uint32_t m = square_model(b.image, 0);
    HiddenTree t;
    Compiled square(b.src(), m, SL_NINJA_COMPILE_MODEL);
    Compiled tree(t.b.src(), t.root, SL_NINJA_COMPILE_ALL_NODES);
    REQUIRE_EQ(square.result, SL_OK);
    REQUIRE_EQ(tree.result, SL_OK);
    for (const sl_ninja_model* model : {square.model, tree.model}) {
        std::vector<uint8_t> bytes = bytes_of(model);
        const size_t size = bytes.size();
        uint32_t refused = 0;
        for (size_t n = 0; n < size; ++n) {
            // A copy of exactly n bytes, so that a read past them is a fault the sanitizers see.
            std::vector<uint8_t> cut(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(n));
            const int failures = sonar::test::case_failures();
            CHECK_EQ(read(n == 0 ? bytes.data() : cut.data(), n), SL_ERROR_IO); // an empty vector's data may be NULL
            refused += sonar::test::case_failures() == failures ? 1u : 0u;
        }
        CHECK_EQ(refused, static_cast<uint32_t>(size));
        // The size word the cut's own: still short.
        std::vector<uint8_t> cut(bytes.begin(), bytes.end() - 4);
        put32(cut, 8, static_cast<uint32_t>(cut.size()));
        CHECK_EQ(read(cut), SL_ERROR_IO);
        bytes.push_back(0);
        CHECK_EQ(read(bytes), SL_ERROR_IO);
        put32(bytes, 8, static_cast<uint32_t>(bytes.size()));
        CHECK_EQ(read(bytes), SL_ERROR_IO);
    }
}

TEST_CASE("kit ninja: the store's read refuses a bad header, a wrong version and counts past the bytes") {
    Built b;
    const uint32_t m = square_model(b.image, 0);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const std::vector<uint8_t> good = bytes_of(c.model);
    CHECK_EQ(read(good), SL_OK);
    sl_ninja_model* out = nullptr;
    CHECK_EQ(sl_ninja_model_read(nullptr, good.size(), &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_model_read(good.data(), good.size(), nullptr), SL_ERROR_INVALID_ARGUMENT);
    const auto with = [&](size_t at, uint32_t v) {
        std::vector<uint8_t> bytes = good;
        put32(bytes, at, v);
        return read(bytes);
    };
    CHECK_EQ(with(0, 0x4D4E4C54u), SL_ERROR_IO); // not "SLNM"
    CHECK_EQ(with(0, 0x534C4E4Du), SL_ERROR_IO); // "SLNM" the other way round
    CHECK_EQ(with(4, sl_ninja_compile_version() + 1), SL_ERROR_VERSION_MISMATCH);
    CHECK_EQ(with(4, sl_ninja_compile_version() - 1), SL_ERROR_VERSION_MISMATCH);
    CHECK_EQ(with(8, static_cast<uint32_t>(good.size()) - 1), SL_ERROR_IO);
    CHECK_EQ(with(8, 0), SL_ERROR_IO);
    CHECK_EQ(with(12, 2), SL_ERROR_IO);    // neither a chunk nor a Ginja model
    CHECK_EQ(with(12, 1), SL_ERROR_IO);    // a chunk model read as Ginja's
    CHECK_EQ(with(16, 0x10), SL_ERROR_IO); // a flag no compile has
    CHECK_EQ(with(20, 1), SL_ERROR_IO);    // the reserved word
    // Counts of records the bytes cannot hold: refused before anything is made of them.
    CHECK_EQ(with(132, 0xFFFFFFFFu), SL_ERROR_IO); // the nodes
    CHECK_EQ(with(132, 0), SL_ERROR_IO);
    CHECK_EQ(with(132, 2), SL_ERROR_IO);
    const size_t terms = terms_at(*c.model) - 4;
    CHECK_EQ(with(terms, 0x10000000u), SL_ERROR_IO);
    // A pad byte not 0: the last byte of the first term.
    std::vector<uint8_t> pad = good;
    pad[terms + 4 + 39] = 1;
    CHECK_EQ(read(pad), SL_ERROR_IO);
}

TEST_CASE("kit ninja: the store's read refuses a model whose indices, ranges or values the compile cannot make") {
    Built b;
    const uint32_t m = square_model(b.image, 0);
    HiddenTree t;
    uint32_t outside_bits = 0; // a strip bit no section keeps
    for (uint32_t bit = 1; bit < 0x400 && outside_bits == 0; bit <<= 1)
        if (!(section_state_bits & bit))
            outside_bits = bit;
    REQUIRE(outside_bits != 0);
    struct Bad {
        const char* what;
        bool tree;
        std::function<void(sl_ninja_model&)> change;
    };
    const Bad bad[] = {
        {"a parent after its node", false, [](sl_ninja_model& x) { x.nodes[0].parent = 0; }},
        {"a parent past the nodes", true, [](sl_ninja_model& x) { x.nodes[2].parent = 3; }},
        {"a node flag no compile sets", false, [](sl_ninja_model& x) { x.nodes[0].flags |= 0x80000000u; }},
        {"a section more counted", false, [](sl_ninja_model& x) { ++x.counts.sections; }},
        {"a triangle more counted", false, [](sl_ninja_model& x) { ++x.counts.triangles; }},
        {"a vertex less counted", false, [](sl_ninja_model& x) { --x.counts.vertices; }},
        {"CPU vertices counted", false, [](sl_ninja_model& x) { ++x.counts.cpu_vertices; }},
        {"term vertices counted", false, [](sl_ninja_model& x) { ++x.counts.term_vertices; }},
        {"a section's indices not the list's", false, [](sl_ninja_model& x) { x.sections[0].first_index = 3; }},
        {"a section's vertices past the list", false, [](sl_ninja_model& x) { ++x.sections[0].vertex_count; }},
        {"a section of no strips", false, [](sl_ninja_model& x) { x.sections[0].strip_count = 0; }},
        {"a section's strips past the strips", false, [](sl_ninja_model& x) { x.sections[0].first_strip = 1; }},
        {"a section's node past the nodes", false, [](sl_ninja_model& x) { x.sections[0].node = 1; }},
        {"a section's path past the paths", false, [](sl_ninja_model& x) { x.sections[0].path = Path::ignored; }},
        {"a section bit no section keeps", false,
         [outside_bits](sl_ninja_model& x) { x.sections[0].bits |= outside_bits; }},
        {"a section's wrap past mirror", false, [](sl_ninja_model& x) { x.sections[0].wrap_t = 3; }},
        {"a section's texture past 0x1FFF", false, [](sl_ninja_model& x) { x.sections[0].texture = 0x2000; }},
        {"a section of too many joints", false,
         [](sl_ninja_model& x) { x.sections[0].joint_count = section_joint_limit + 1; }},
        {"an index past its section's vertices", false,
         [](sl_ninja_model& x) { x.indices[0] = x.sections[0].vertex_count; }},
        {"a strip naming no section", false, [](sl_ninja_model& x) { x.strips[0].section = -1; }},
        {"a strip naming a section past the sections", false, [](sl_ninja_model& x) { x.strips[0].section = 1; }},
        {"a strip's blend past its bits", false, [](sl_ninja_model& x) { x.strips[0].blend = 0x4000; }},
        {"a strip's node past the nodes", false, [](sl_ninja_model& x) { x.strips[0].node = 9; }},
        {"the end state naming a section", false, [](sl_ninja_model& x) { x.end.section = 0; }},
        {"a strip with no header in a list", false, [](sl_ninja_model& x) { x.strips[0].header = {}; }},
        {"a strip's list past the nodes", false, [](sl_ninja_model& x) { x.strips[0].material_at.list = 1; }},
        {"a byte in no list", false, [](sl_ninja_model& x) { x.strips[0].texture_at = {none, 4}; }},
        {"a strip's material type of no diffuse colour", false,
         [](sl_ninja_model& x) { x.strips[0].material_type = 18; }},
        {"a strip's blend type of no chunk", false, [](sl_ninja_model& x) { x.strips[0].blend_type = 2; }},
        {"the end state's header in a list", false, [](sl_ninja_model& x) { x.end.header = {0, 0}; }},
        {"a term of no kind", false, [](sl_ninja_model& x) { x.terms[0].kind = static_cast<Kind>(0x24); }},
        {"a term's layout past the layouts", false,
         [](sl_ninja_model& x) { x.terms[0].layout = static_cast<Layout>(3); }},
        {"a term after its earlier term", true, [](sl_ninja_model& x) { x.terms[0].prev = 0; }},
        {"a term's node past the nodes", false, [](sl_ninja_model& x) { x.terms[0].node = 1; }},
        {"value 0 written", false, [](sl_ninja_model& x) { x.values[0].count = 1; }},
        {"a value's term past the terms", false,
         [](sl_ninja_model& x) { x.values[1].last = static_cast<uint32_t>(x.terms.size()); }},
        {"a value's count not its terms'", false, [](sl_ninja_model& x) { ++x.values[1].count; }},
        {"a vertex's value past the values", false,
         [](sl_ninja_model& x) { x.vertices[0].value = static_cast<uint32_t>(x.values.size()); }},
        {"a vertex of no parts", false, [](sl_ninja_model& x) { x.vertices[0].part_count = 0; }},
        {"a vertex's parts not the list's in order", false, [](sl_ninja_model& x) { x.vertices[0].first_part = 1; }},
        {"a part left over", false, [](sl_ninja_model& x) { (void)x.parts.push_back(x.parts[0]); }},
        {"a part's joint past the joints", false, [](sl_ninja_model& x) { x.parts[0].joint = x.joint_count; }},
        {"a part's joint not its section's", true,
         [](sl_ninja_model& x) {
             const Section& s = x.sections[0];
             for (uint32_t j = 0; j < x.joint_count; ++j) {
                 bool mapped = false;
                 for (uint32_t k = 0; k < s.joint_count; ++k)
                     mapped = mapped || x.joint_maps[s.first_joint + k] == j;
                 if (!mapped) {
                     x.parts[x.vertices[s.first_vertex].first_part].joint = j;
                     return;
                 }
             }
             CHECK(false); // every joint is section 0's
         }},
        {"a joint map past the joints", false, [](sl_ninja_model& x) { x.joint_maps[0] = x.joint_count; }},
        {"a joint more", false, [](sl_ninja_model& x) { ++x.joint_count; }},
        {"a view joint not after the nodes", false, [](sl_ninja_model& x) { x.view_joint = 0; }},
        {"a model's walk of three nodes", true, [](sl_ninja_model& x) { x.flags |= SL_NINJA_COMPILE_MODEL; }},
    };
    for (const Bad& x : bad) {
        Compiled c(x.tree ? t.b.src() : b.src(), x.tree ? t.root : m, x.tree ? 0u : SL_NINJA_COMPILE_MODEL);
        REQUIRE_EQ(c.result, SL_OK);
        REQUIRE(c.model->values.size() > 1 && !c.model->terms.empty() && !c.model->vertices.empty());
        CHECK_EQ(read(bytes_of(c.model)), SL_OK);
        x.change(*c.model);
        const int failures = sonar::test::case_failures();
        CHECK_EQ(read(bytes_of(c.model)), SL_ERROR_IO);
        if (sonar::test::case_failures() != failures)
            std::printf("  read: %s\n", x.what);
    }
}

TEST_CASE("kit ninja: the store's read of any one byte changed refuses it or makes a model the draw takes") {
    Library lib;
    Draw draw;
    Texture texture;
    Built b;
    const uint32_t m = square_model(b.image, 0);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const std::vector<uint8_t> good = bytes_of(c.model);
    const std::vector<sl_ninja_draw_texture> textures(0x2000, texture.entry);
    uint32_t read_ok = 0;
    for (size_t i = 0; i < good.size(); ++i) {
        std::vector<uint8_t> bytes = good;
        bytes[i] ^= 0xFF;
        sl_ninja_model* out = nullptr;
        const sl_result r = sl_ninja_model_read(bytes.data(), bytes.size(), &out);
        CHECK(r == SL_OK || r == SL_ERROR_IO || r == SL_ERROR_VERSION_MISMATCH);
        if (r != SL_OK)
            continue;
        ++read_ok;
        const sl_mat34 matrices[1] = {identity};
        sl_ninja_chunk_desc d{};
        d.matrices = matrices;
        d.matrix_count = 1;
        d.textures = textures.data();
        d.texture_count = static_cast<uint32_t>(textures.size());
        d.start.texture = -1;
        Frame f(draw.get(), out, d);
        CHECK_EQ(f.result, SL_OK);
        sl_ninja_model_release(out);
    }
    // The floats, the key, the colours and the addresses take any bits.
    CHECK(read_ok > 0);
    std::printf("store: %u of %zu single-byte changes read\n", read_ok, good.size());
}

TEST_CASE("kit ninja: every node's lists compile under SL_NINJA_COMPILE_ALL_NODES, a hidden node's too") {
    HiddenTree t;
    for (const uint32_t walk : {0u, SL_NINJA_COMPILE_MOTION}) {
        Compiled plain(t.b.src(), t.root, walk);
        Compiled all(t.b.src(), t.root, walk | SL_NINJA_COMPILE_ALL_NODES);
        REQUIRE_EQ(plain.result, SL_OK);
        REQUIRE_EQ(all.result, SL_OK);
        const sl_ninja_model_counts p = plain.counts(), a = all.counts();
        CHECK(sl_ninja_model_key(plain.model) != sl_ninja_model_key(all.model));
        CHECK_EQ(p.nodes, 3u);
        CHECK_EQ(a.nodes, 3u);
        // Without the flag, the sibling's strip alone, its slots never written; with it, the hidden child's strip
        // too, and the sibling's reads of what the hidden child wrote.
        CHECK_EQ(p.sections, 1u);
        CHECK_EQ(p.unwritten_reads, 3u);
        CHECK_EQ(p.hidden_reads, 0u);
        CHECK_EQ(a.sections, 2u);
        CHECK_EQ(a.unwritten_reads, 0u);
        CHECK_EQ(a.hidden_reads, 1u);
        CHECK_EQ(a.triangles, 2u);
        const sl_ninja_model_node* pn = nullptr;
        const sl_ninja_model_node* an = nullptr;
        REQUIRE_EQ(sl_ninja_model_nodes(plain.model, &pn), 3u);
        REQUIRE_EQ(sl_ninja_model_nodes(all.model, &an), 3u);
        CHECK_EQ(pn[1].flags, 0u);
        CHECK_EQ(an[1].flags, SL_NINJA_MODEL_NODE_DRAWN);
        REQUIRE_EQ(all.model->sections.size(), size_t{2});
        CHECK_EQ(all.model->sections[0].node, 1u);
        CHECK_EQ(all.model->sections[1].node, 2u);
    }
    // A broken node's children stay unwalked by the static walk: the flag reads hidden nodes, not broken ones.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7 | SL_NINJA_EVAL_BREAK | SL_NINJA_EVAL_HIDE);
    const uint32_t child = object(im, 0x7);
    set_child(im, root, child);
    set_model(im, root, square_model(im));
    set_model(im, child, square_model(im));
    Compiled c(b.src(), root, SL_NINJA_COMPILE_ALL_NODES);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(sl_ninja_model_nodes(c.model, nullptr), 1u);
    CHECK_EQ(c.counts().sections, 1u);
    // With SL_NINJA_COMPILE_MODEL the flag changes the key alone.
    const uint32_t square = square_model(im);
    Compiled single(b.src(), square, SL_NINJA_COMPILE_MODEL);
    Compiled single_all(b.src(), square, SL_NINJA_COMPILE_MODEL | SL_NINJA_COMPILE_ALL_NODES);
    REQUIRE_EQ(single.result, SL_OK);
    REQUIRE_EQ(single_all.result, SL_OK);
    CHECK(sl_ninja_model_key(single.model) != sl_ninja_model_key(single_all.model));
    sl_ninja_model_counts s = single.counts(), sa = single_all.counts();
    CHECK_EQ(std::memcmp(&s, &sa, sizeof s), 0);
    std::vector<uint8_t> bs = bytes_of(single.model), ba = bytes_of(single_all.model);
    REQUIRE_EQ(bs.size(), ba.size());
    for (size_t i = 16; i < 32; ++i) // the flags and the key
        bs[i] = ba[i] = 0;
    CHECK(bs == ba);
}
