// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's import pieces: chunk lists sized and put in the host's order, read back by the kit as the console's
// bytes are read, and POF0 tables read into slots and written back.
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "read.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

size_t list_size(const std::vector<uint8_t>& b, sl_ninja_list kind, sl_result expect = SL_OK) {
    size_t out = 12345;
    CHECK_EQ(sl_ninja_chunk_list_size(b.data(), b.size(), kind, &out), expect);
    return out;
}

// A record of a type the console's draw skips: its position, then words or 16-bit pairs.
void record(Image& im, int floats, std::vector<uint32_t> words, std::vector<uint16_t> halves = {}) {
    for (int i = 0; i < floats; ++i)
        im.f32(0.5f + static_cast<float>(i));
    for (uint32_t w : words)
        im.u32(w);
    for (uint16_t h : halves)
        im.u16(h);
}

// Bytes of a list, with each chunk's offset as it was written.
struct Marked : Image {
    std::vector<size_t> starts;
    void mark() { starts.push_back(b.size()); }
};

// A vertex list of every type Ninja defines, each record's 16-bit pairs written as pairs: what the console reads,
// and the types it skips.
void every_vertex_type(Marked& im) {
    im.mark(), vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}});
    im.mark(), vertices_2c(im, 0, 2, {{{2, 0, 0}, 128, 0}, {{2, 1, 0}, -64, 1}});
    im.mark(), vertices_23(im, 4, {{0, 1, 0}}, 0x80102030u);
    im.mark(), vertices_2a(im, 5, {{1, 1, 0}}, 255.0f);
    im.mark(), chunk_header(im, 0x20, 6, 1, 4), record(im, 3, {0x3F800000u});
    im.mark(), chunk_header(im, 0x21, 6, 1, 8), record(im, 8, {});
    im.mark(), chunk_header(im, 0x22, 6, 2, 3), record(im, 3, {}), record(im, 3, {});
    im.mark(), chunk_header(im, 0x24, 6, 1, 4), record(im, 3, {0x11223344u});
    im.mark(), chunk_header(im, 0x25, 6, 1, 4), record(im, 3, {}, {0x0100, 0x0007});
    im.mark(), chunk_header(im, 0x26, 6, 2, 4), record(im, 3, {}, {0xF800, 0x07E0}),
        record(im, 3, {}, {0x001F, 0x1234});
    im.mark(), chunk_header(im, 0x27, 6, 1, 4), record(im, 3, {}, {0xF0F0, 0x07E0});
    im.mark(), chunk_header(im, 0x28, 6, 1, 4), record(im, 3, {}, {0x8000, 0x4000});
    im.mark(), chunk_header(im, 0x2B, 6, 1, 7), record(im, 6, {0xA1B2C3D4u});
    im.mark(), chunk_header(im, 0x2D, 6, 1, 7), record(im, 6, {}, {0x1111, 0x2222});
    im.mark(), chunk_header(im, 0x2E, 6, 1, 7), record(im, 6, {}, {0x3333, 0x4444});
    im.mark(), chunk_header(im, 0x2F, 6, 1, 7), record(im, 6, {}, {0x5555, 0x6666});
    im.mark(), chunk_header(im, 0x30, 6, 1, 4), record(im, 3, {0x3FF003FFu});
    im.mark(), chunk_header(im, 0x31, 6, 1, 5), record(im, 3, {0x3FF003FFu, 0xFF00FF00u});
    im.mark(), chunk_header(im, 0x32, 6, 1, 5), record(im, 3, {0x3FF003FFu, 0x00000001u});
    // Words past a chunk's records, which the length holds: 32-bit, even after a type with pairs.
    im.mark();
    im.u32(0x2Cu | (1u + 7u + 2u) << 16);
    im.u32(7 | 1u << 16);
    record(im, 6, {}, {0x0100, 0x0003});
    im.u32(0xDEADBEEFu), im.u32(0x01020304u);
    // A chunk of no records.
    im.mark();
    im.u32(0x29u | 1u << 16);
    im.u32(9);
    im.mark(), im.u32(0x123400FFu); // the end: its low byte
}

// A polygon list of every chunk kind Ninja defines.
void every_polygon_type(Marked& im) {
    for (uint32_t type : {0u, 1u, 2u, 3u})
        im.mark(), im.u16(type | 0x1200u);
    im.mark(), im.u16(0x08 | 0x2000), im.u16(0x0123); // texture
    im.mark(), im.u16(0x09), im.u16(0x0456);          // its second form
    im.mark(), im.u16(0x10), im.u16(0);               // a material chunk of no data
    im.mark(), im.u16(0x11 | 0x0500), im.u16(2), im.u16(0x2030), im.u16(0x8010);
    im.mark(), im.u16(0x17), im.u16(6);
    for (int i = 0; i < 6; ++i)
        im.u16(0x0101u * static_cast<uint32_t>(i + 1));
    im.mark(), im.u16(0x1F), im.u16(1), im.u16(0xBEEF);
    im.mark(), im.u16(0x38), im.u16(3), im.u16(1), im.u16(0), im.u16(1); // volumes: their 16-bit words
    im.mark(), im.u16(0x39), im.u16(0);
    im.mark(), im.u16(0x3A), im.u16(1), im.u16(0x7FFF);
    im.mark(), strips(im, 0x40, 0, {{0, 1, 2}});
    im.mark(), strips(im, 0x41, 0x40, {{0, 10, 20, 1, 30, 40, 2, 50, 60}}, 3);
    for (uint32_t type = 0x42; type <= 0x4B; ++type)
        im.mark(), strips(im, type, 0, {{0, 1, 2, 3}});
    im.mark(), im.u16(0x04 | 3u << 8); // cache: the list goes on
    im.mark(), strips(im, 0x40, 0, {{3, 2, 1}});
    im.mark(), im.u16(0x05 | 3u << 8); // draw
    im.mark(), im.u16(0x00FF);
}

Marked built(bool host, void (*build)(Marked&)) {
    Marked im;
    im.host = host;
    build(im);
    return im;
}

} // namespace

TEST_CASE("kit ninja: a chunk list's size is its chunks up to and including its end") {
    const Marked v = built(false, every_vertex_type);
    CHECK_EQ(list_size(v.b, SL_NINJA_LIST_VERTEX), v.b.size());
    const Marked p = built(false, every_polygon_type);
    CHECK_EQ(list_size(p.b, SL_NINJA_LIST_POLYGON), p.b.size());

    // Bytes after the end are not the list's.
    std::vector<uint8_t> padded = p.b;
    padded.insert(padded.end(), {0x00, 0xFF, 0x12, 0x34});
    CHECK_EQ(list_size(padded, SL_NINJA_LIST_POLYGON), p.b.size());
    // A list that is only its end; a vertex end of any flags and length.
    CHECK_EQ(list_size({0x00, 0xFF}, SL_NINJA_LIST_POLYGON), size_t{2});
    CHECK_EQ(list_size({0x00, 0x00, 0x00, 0xFF}, SL_NINJA_LIST_VERTEX), size_t{4});
    CHECK_EQ(list_size({0xFF, 0xFF, 0xFF, 0xFF, 0x00}, SL_NINJA_LIST_VERTEX), size_t{4});

    // A strip of size 0 is 4 bytes: the draw reads the next word as its strips' count, then steps back onto it.
    Image s;
    s.u16(0x40), s.u16(0), s.u16(0x00FF);
    CHECK_EQ(list_size(s.b, SL_NINJA_LIST_POLYGON), size_t{6});
    // The vertex list's length, not its count, steps to the next chunk.
    Image l;
    l.u32(0x22u | 5u << 16), l.u32(1u << 16), l.f32(0), l.f32(0), l.f32(0), l.u32(0), l.u32(0xFF);
    CHECK_EQ(list_size(l.b, SL_NINJA_LIST_VERTEX), size_t{28});
}

TEST_CASE("kit ninja: a list cut short anywhere is refused at the chunk it cuts") {
    for (const sl_ninja_list kind : {SL_NINJA_LIST_VERTEX, SL_NINJA_LIST_POLYGON}) {
        const Marked im = built(false, kind == SL_NINJA_LIST_VERTEX ? every_vertex_type : every_polygon_type);
        const std::vector<size_t>& starts = im.starts;
        REQUIRE(starts.size() > 20);
        for (size_t n = 0; n < im.b.size(); ++n) {
            size_t out = 0;
            CHECK_EQ(sl_ninja_chunk_list_size(im.b.data(), n, kind, &out), SL_ERROR_INVALID_ARGUMENT);
            // The chunk the cut falls in, or the one that would start at it.
            size_t chunk = 0;
            for (size_t s : starts)
                if (s <= n)
                    chunk = s;
            CHECK_EQ(out, chunk);
        }
    }
}

TEST_CASE("kit ninja: a list's size refuses bad arguments, types Ninja does not define and broken chunks") {
    const uint8_t end[4] = {0, 0, 0, 0xFF};
    size_t out = 7;
    CHECK_EQ(sl_ninja_chunk_list_size(end, 4, SL_NINJA_LIST_VERTEX, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_chunk_list_size(nullptr, 4, SL_NINJA_LIST_VERTEX, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out, size_t{0});
    out = 7;
    CHECK_EQ(sl_ninja_chunk_list_size(nullptr, 0, SL_NINJA_LIST_VERTEX, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out, size_t{0});
    // A kind of neither list is refused in ninja_c.c, where C can pass one.
    CHECK_EQ(sl_ninja_chunk_list_to_host(nullptr, 4, SL_NINJA_LIST_VERTEX, &out), SL_ERROR_INVALID_ARGUMENT);

    // Vertex types outside 32 to 50, after a chunk that is fine: refused at their offset.
    for (uint32_t type : {0x00u, 0x01u, 0x1Fu, 0x33u, 0x37u, 0x40u, 0xFEu}) {
        Image im;
        vertices_29(im, 0, {{0, 0, 0}});
        const size_t at = im.b.size();
        chunk_header(im, type, 0, 1, 1);
        im.u32(0);
        vertices_end(im);
        out = 0;
        CHECK_EQ(sl_ninja_chunk_list_size(im.b.data(), im.b.size(), SL_NINJA_LIST_VERTEX, &out), SL_ERROR_UNSUPPORTED);
        CHECK_EQ(out, at);
    }
    // A vertex chunk whose length does not hold its info word, or its records.
    for (uint32_t length : {0u, 6u}) {
        Image im;
        im.u32(0x29u | length << 16);
        im.u32(1u << 16);
        for (int i = 0; i < 6; ++i)
            im.f32(0);
        vertices_end(im);
        CHECK_EQ(list_size(im.b, SL_NINJA_LIST_VERTEX, SL_ERROR_INVALID_ARGUMENT), size_t{0});
    }

    // Polygon types Ninja does not define, in each of the draw's ranges, and 0xFF with flags.
    for (uint32_t header : {0x06u, 0x07u, 0x0Au, 0x0Fu, 0x20u, 0x37u, 0x3Bu, 0x3Fu, 0x4Cu, 0xFEu, 0x01FFu}) {
        Image im;
        im.u16(0x01);
        im.u16(header), im.u16(0), im.u16(0), im.u16(0x00FF);
        out = 0;
        CHECK_EQ(sl_ninja_chunk_list_size(im.b.data(), im.b.size(), SL_NINJA_LIST_POLYGON, &out), SL_ERROR_UNSUPPORTED);
        CHECK_EQ(out, size_t{2});
    }
    // A material or volume chunk of a negative size.
    for (uint32_t type : {0x11u, 0x38u}) {
        Image im;
        im.u16(type), im.u16(0xFFFE), im.u16(0x00FF);
        CHECK_EQ(list_size(im.b, SL_NINJA_LIST_POLYGON, SL_ERROR_INVALID_ARGUMENT), size_t{0});
    }
    // No end before the buffer's: one byte short of it.
    const uint8_t no_end[3] = {0x00, 0x01, 0x00};
    out = 7;
    CHECK_EQ(sl_ninja_chunk_list_size(no_end, 3, SL_NINJA_LIST_POLYGON, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out, size_t{2});
}

TEST_CASE("kit ninja: a list put in the host's order is the list written in the host's order") {
    for (const sl_ninja_list kind : {SL_NINJA_LIST_VERTEX, SL_NINJA_LIST_POLYGON}) {
        void (*build)(Marked&) = kind == SL_NINJA_LIST_VERTEX ? every_vertex_type : every_polygon_type;
        Marked console = built(false, build);
        const Marked host = built(true, build);
        REQUIRE_EQ(console.b.size(), host.b.size());
        CHECK(console.b != host.b);
        // Bytes after the list stay.
        console.b.insert(console.b.end(), {0x12, 0x34, 0x56, 0x78});
        size_t out = 0;
        CHECK_EQ(sl_ninja_chunk_list_to_host(console.b.data(), console.b.size(), kind, &out), SL_OK);
        CHECK_EQ(out, host.b.size());
        CHECK(std::memcmp(console.b.data(), host.b.data(), host.b.size()) == 0);
        CHECK_EQ(console.b[host.b.size()], 0x12);
        CHECK_EQ(console.b[host.b.size() + 3], 0x78);
        // out may be NULL.
        Marked again = built(false, build);
        CHECK_EQ(sl_ninja_chunk_list_to_host(again.b.data(), again.b.size(), kind, nullptr), SL_OK);
        CHECK(again.b == host.b);
    }

    // A list refused is left as it was: a vertex chunk Ninja does not define at the end, a broken strip.
    Marked v;
    every_vertex_type(v);
    v.b.resize(v.b.size() - 4);
    chunk_header(v, 0x40, 0, 0, 1);
    vertices_end(v);
    const std::vector<uint8_t> v_before = v.b;
    size_t out = 0;
    CHECK_EQ(sl_ninja_chunk_list_to_host(v.b.data(), v.b.size(), SL_NINJA_LIST_VERTEX, &out), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(out, v_before.size() - 12);
    CHECK(v.b == v_before);
    Marked p;
    every_polygon_type(p);
    p.b.resize(p.b.size() - 2);
    p.u16(0x40), p.u16(100);
    const std::vector<uint8_t> p_before = p.b;
    CHECK_EQ(sl_ninja_chunk_list_to_host(p.b.data(), p.b.size(), SL_NINJA_LIST_POLYGON, &out),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(out, p_before.size() - 4);
    CHECK(p.b == p_before);

    // A list need not be aligned.
    std::vector<uint8_t> odd(1);
    const Marked c = built(false, every_polygon_type);
    odd.insert(odd.end(), c.b.begin(), c.b.end());
    CHECK_EQ(sl_ninja_chunk_list_to_host(odd.data() + 1, c.b.size(), SL_NINJA_LIST_POLYGON, &out), SL_OK);
    CHECK(std::memcmp(odd.data() + 1, built(true, every_polygon_type).b.data(), c.b.size()) == 0);
}

namespace {

// A tree of three nodes whose lists hold every chunk the console's draw reads, and two it skips: the root writes
// slots and caches a polygon list, its child adds weighted writes and draws the cache, and the child's sibling has
// a colour list.
struct Tree {
    uint32_t root = 0;
    std::vector<uint32_t> words;                           // addresses of objects' and models' 32-bit words
    std::vector<std::pair<uint32_t, sl_ninja_list>> lists; // each list's address
};

Tree tree(Image& im) {
    Tree t;
    auto words = [&](uint32_t at, uint32_t n) {
        for (uint32_t i = 0; i < n; ++i)
            t.words.push_back(at + 4 * i);
    };
    t.root = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 1, 0);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 1, 0, 0);
    const uint32_t sibling = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 0, 2);
    words(t.root, 14), words(child, 14), words(sibling, 14);
    set_child(im, t.root, child);
    set_sibling(im, child, sibling);

    const uint32_t m0 = model(im);
    words(m0, 2);
    const uint32_t v0 = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
    vertices_2c(im, 0, 3, {{{2, 0, 0}, 128, 0}, {{2, 1, 0}, 64, 1}, {{2, 2, 0}, 256, 2}});
    chunk_header(im, 0x22, 6, 1, 3), record(im, 3, {}); // skipped
    vertices_end(im);
    const uint32_t p0 = im.at();
    im.u16(0x01 | 0x1200);
    im.u16(0x11 | 0x0500), im.u16(2), im.u16(0x2030), im.u16(0x8010);
    strips(im, 0x40, 0, {{0, 1, 2}});
    im.u16(0x04 | 3u << 8); // the rest is cached
    im.u16(0x08 | 0x4000), im.u16(0x0123);
    strips(im, 0x41, 0, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3);
    polygons_end(im);
    set_lists(im, m0, v0, p0);
    set_model(im, t.root, m0);

    const uint32_t m1 = model(im);
    words(m1, 2);
    const uint32_t v1 = im.at();
    vertices_2c(im, 2, 3, {{{1, 0, 0}, 128, 0}, {{1, 1, 0}, 192, 1}});
    vertices_2a(im, 6, {{0, 0, 1}, {1, 0, 1}, {0, 1, 1}}, 200.0f);
    chunk_header(im, 0x26, 9, 1, 4), record(im, 3, {}, {0xF800, 0x07E0}); // skipped
    vertices_end(im);
    const uint32_t p1 = im.at();
    im.u16(0x05 | 3u << 8); // draws the root's cache
    im.u16(0x38), im.u16(0);
    strips(im, 0x42, 0, {{6, 0, 0, 7, 4096, 0, 8, 0, 4096}}, 3);
    strips(im, 0x40, 0x01, {{3, 4, 5}});
    polygons_end(im);
    set_lists(im, m1, v1, p1);
    set_model(im, child, m1);

    const uint32_t m2 = model(im);
    words(m2, 2);
    const uint32_t v2 = im.at();
    vertices_23(im, 10, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 0x80102030u);
    vertices_end(im);
    const uint32_t p2 = im.at();
    strips(im, 0x42, 0, {{10, 0, 0, 11, 4096, 0, 12, 0, 4096}}, 3);
    polygons_end(im);
    set_lists(im, m2, v2, p2);
    set_model(im, sibling, m2);

    t.lists = {{v0, SL_NINJA_LIST_VERTEX},  {p0, SL_NINJA_LIST_POLYGON}, {v1, SL_NINJA_LIST_VERTEX},
               {p1, SL_NINJA_LIST_POLYGON}, {v2, SL_NINJA_LIST_VERTEX},  {p2, SL_NINJA_LIST_POLYGON}};
    return t;
}

// The console's bytes of a tree in the host's order: objects' and models' words swapped, and each list put in order
// by the kit.
void tree_to_host(Image& im, const Tree& t) {
    for (uint32_t at : t.words) {
        uint8_t* p = im.b.data() + (at - im.base);
        const uint32_t v = be32(p);
        std::memcpy(p, &v, 4);
    }
    for (const auto& [at, kind] : t.lists) {
        const size_t offset = at - im.base;
        REQUIRE_EQ(sl_ninja_chunk_list_to_host(im.b.data() + offset, im.b.size() - offset, kind, nullptr), SL_OK);
    }
}

bool same_floats(const float* a, const float* b, size_t n) { return std::memcmp(a, b, n * sizeof(float)) == 0; }

// Everything a draw of the model reads, compared.
void check_same(const sl_ninja_model& a, const sl_ninja_model& b) {
    CHECK_EQ(a.key, b.key);
    CHECK_EQ(a.flags, b.flags);
    CHECK(std::memcmp(&a.counts, &b.counts, sizeof a.counts) == 0);
    REQUIRE_EQ(a.nodes.size(), b.nodes.size());
    for (size_t i = 0; i < a.nodes.size(); ++i) {
        CHECK(std::memcmp(&a.nodes[i].node, &b.nodes[i].node, sizeof a.nodes[i].node) == 0);
        CHECK_EQ(a.nodes[i].address, b.nodes[i].address);
        CHECK_EQ(a.nodes[i].model, b.nodes[i].model);
        CHECK_EQ(a.nodes[i].parent, b.nodes[i].parent);
        CHECK_EQ(a.nodes[i].flags, b.nodes[i].flags);
    }
    CHECK_EQ(a.joint_count, b.joint_count);
    CHECK_EQ(a.view_joint, b.view_joint);
    CHECK_EQ(a.vertex_size, b.vertex_size);
    REQUIRE_EQ(a.terms.size(), b.terms.size());
    for (size_t i = 0; i < a.terms.size(); ++i) {
        const Term &x = a.terms[i], &y = b.terms[i];
        CHECK(x.node == y.node && x.prev == y.prev && x.kind == y.kind && x.layout == y.layout && x.add == y.add);
        CHECK(same_floats(&x.weight, &y.weight, 1) && same_floats(x.position, y.position, 3) &&
              same_floats(x.normal, y.normal, 3));
    }
    REQUIRE_EQ(a.values.size(), b.values.size());
    for (size_t i = 0; i < a.values.size(); ++i)
        CHECK(a.values[i].last == b.values[i].last && a.values[i].count == b.values[i].count &&
              a.values[i].slot == b.values[i].slot && a.values[i].unwritten_base == b.values[i].unwritten_base);
    auto same_strip = [](const Strip& x, const Strip& y) {
        return x.node == y.node && x.wire == y.wire && x.path == y.path && x.blend == y.blend &&
               std::memcmp(x.material, y.material, 4) == 0 && x.texture == y.texture && x.wrap_s == y.wrap_s &&
               x.wrap_t == y.wrap_t && x.bits == y.bits && x.first_run == y.first_run && x.run_count == y.run_count &&
               x.section == y.section;
    };
    REQUIRE_EQ(a.strips.size(), b.strips.size());
    for (size_t i = 0; i < a.strips.size(); ++i)
        CHECK(same_strip(a.strips[i], b.strips[i]));
    CHECK(same_strip(a.end, b.end));
    REQUIRE_EQ(a.sections.size(), b.sections.size());
    for (size_t i = 0; i < a.sections.size(); ++i) {
        const Section &x = a.sections[i], &y = b.sections[i];
        CHECK(x.node == y.node && x.path == y.path && x.wire == y.wire && x.blend == y.blend &&
              std::memcmp(x.material, y.material, 4) == 0 && x.texture == y.texture && x.wrap_s == y.wrap_s &&
              x.wrap_t == y.wrap_t && x.bits == y.bits && x.first_strip == y.first_strip &&
              x.strip_count == y.strip_count && x.first_vertex == y.first_vertex && x.vertex_count == y.vertex_count &&
              x.first_index == y.first_index && x.index_count == y.index_count && x.first_joint == y.first_joint &&
              x.joint_count == y.joint_count && x.mesh_first == y.mesh_first);
    }
    REQUIRE_EQ(a.vertices.size(), b.vertices.size());
    for (size_t i = 0; i < a.vertices.size(); ++i) {
        const Vertex &x = a.vertices[i], &y = b.vertices[i];
        CHECK(x.value == y.value && std::memcmp(x.colour, y.colour, 4) == 0 && same_floats(x.uv, y.uv, 2) &&
              x.place == y.place && same_floats(x.position, y.position, 3) && same_floats(x.normal, y.normal, 3) &&
              std::memcmp(x.joints, y.joints, sizeof x.joints) == 0 && same_floats(x.weights, y.weights, 4) &&
              x.joint_count == y.joint_count && std::memcmp(x.local_joints, y.local_joints, 4) == 0);
    }
    REQUIRE_EQ(a.indices.size(), b.indices.size());
    for (size_t i = 0; i < a.indices.size(); ++i)
        CHECK_EQ(a.indices[i], b.indices[i]);
    REQUIRE_EQ(a.joint_maps.size(), b.joint_maps.size());
    for (size_t i = 0; i < a.joint_maps.size(); ++i)
        CHECK_EQ(a.joint_maps[i], b.joint_maps[i]);
    REQUIRE_EQ(a.rest.size(), b.rest.size());
    for (size_t i = 0; i < a.rest.size(); ++i)
        CHECK(std::memcmp(&a.rest[i], &b.rest[i], sizeof a.rest[i]) == 0);
}

} // namespace

TEST_CASE("kit ninja: a tree put in the host's order compiles to the model of the console's bytes") {
    Built console;
    const Tree t = tree(console.image);
    Built host;
    host.image = console.image;
    tree_to_host(host.image, t);
    host.image.host = true;
    // The bytes a host-order writer gives.
    Built written(true);
    tree(written.image);
    CHECK(host.image.b == written.image.b);

    for (const uint32_t flags : {0u, SL_NINJA_COMPILE_MOTION}) {
        Compiled a(console.src(), t.root, flags);
        Compiled b(host.src(), t.root, flags);
        REQUIRE_EQ(a.result, SL_OK);
        REQUIRE_EQ(b.result, SL_OK);
        const sl_ninja_model_counts n = a.counts();
        // The tree drew what it holds: every node, weighted and coloured vertices, the cache, the skipped chunks.
        CHECK_EQ(n.nodes, 3u);
        CHECK_EQ(n.sections, 5u);
        CHECK_EQ(n.ignored_vertex_chunks, 2u);
        CHECK_EQ(n.volume_chunks, 1u);
        CHECK_EQ(n.uncached_draws, 0u);
        CHECK_EQ(n.unreadable, 0u);
        CHECK(n.vertices >= 12u);
        check_same(*a.model, *b.model);
    }
}

TEST_CASE("kit ninja: a weighted record's last word in 32-bit order reads another weight and slot") {
    // Why type 44's last word is two 16-bit words: swapped as one, the weight and slot trade places.
    Built console;
    const Tree t = tree(console.image);
    Built host;
    host.image = console.image;
    tree_to_host(host.image, t);
    host.image.host = true;
    Built wrong;
    wrong.image = host.image;
    const uint32_t v0 = t.lists[0].first - wrong.image.base;
    const uint32_t record0 = v0 + 4 * (1 + 1 + 6 * 3) + 8; // past the 0x29 chunk and the 0x2C chunk's words
    uint8_t* w = wrong.image.b.data() + record0 + 0x18;
    uint16_t h[2];
    std::memcpy(h, w, 4);
    const uint32_t as_word = static_cast<uint32_t>(h[0]) << 16 | h[1]; // the console's word
    std::memcpy(w, &as_word, 4);
    Compiled a(host.src(), t.root, 0);
    Compiled b(wrong.src(), t.root, 0);
    REQUIRE_EQ(a.result, SL_OK);
    REQUIRE_EQ(b.result, SL_OK);
    CHECK(sl_ninja_model_key(a.model) != sl_ninja_model_key(b.model));
    const Term& term = b.model->terms[3]; // the 0x2C chunk's first record
    CHECK_EQ(term.weight, 0.0f);          // its slot, 0, read as the weight
    CHECK_EQ(a.model->terms[3].weight, 0.5f);
}

namespace {

std::vector<uint8_t> pof0(std::initializer_list<uint8_t> table, uint32_t size = UINT32_MAX) {
    std::vector<uint8_t> b = {'P', 'O', 'F', '0'};
    const uint32_t n = size == UINT32_MAX ? static_cast<uint32_t>(table.size()) : size;
    for (int k = 0; k < 4; ++k)
        b.push_back(static_cast<uint8_t>(n >> (8 * k)));
    b.insert(b.end(), table);
    return b;
}

std::vector<uint32_t> read_slots(const std::vector<uint8_t>& b, sl_result expect = SL_OK) {
    uint32_t count = 99;
    CHECK_EQ(sl_ninja_pof0_read(b.data(), b.size(), nullptr, 0, &count), expect);
    if (expect != SL_OK) {
        CHECK_EQ(count, 0u);
        return {};
    }
    std::vector<uint32_t> s(count + 1, 0xAAAAAAAAu);
    uint32_t again = 0;
    CHECK_EQ(sl_ninja_pof0_read(b.data(), b.size(), s.data(), count, &again), SL_OK);
    CHECK_EQ(again, count);
    CHECK_EQ(s[count], 0xAAAAAAAAu); // nothing past capacity
    s.resize(count);
    return s;
}

std::vector<uint8_t> write_slots(const std::vector<uint32_t>& s) {
    size_t size = 0;
    REQUIRE_EQ(sl_ninja_pof0_write(s.data(), static_cast<uint32_t>(s.size()), nullptr, 0, &size), SL_OK);
    std::vector<uint8_t> b(size + 1, 0xAA);
    size_t again = 0;
    REQUIRE_EQ(sl_ninja_pof0_write(s.data(), static_cast<uint32_t>(s.size()), b.data(), size, &again), SL_OK);
    CHECK_EQ(again, size);
    CHECK_EQ(b[size], 0xAA);
    b.resize(size);
    return b;
}

} // namespace

TEST_CASE("kit ninja: a POF0 table's entries read as the loaders read them") {
    using V = std::vector<uint32_t>;
    // One byte, a step of 1 to 63 words; the first step from the data's start; a first step of 0 is slot 0.
    CHECK(read_slots(pof0({0x41, 0x42, 0x7F})) == V({4, 12, 12 + 4 * 63}));
    CHECK(read_slots(pof0({0x40, 0x41})) == V({0, 4}));
    // Two bytes, 14 bits; four bytes, 30 bits, big-endian.
    CHECK(read_slots(pof0({0x80, 0x40, 0xBF, 0xFF})) == V({4 * 0x40, 4 * 0x40 + 4 * 0x3FFF}));
    CHECK(read_slots(pof0({0xC0, 0x00, 0x40, 0x00, 0xC1, 0x02, 0x03, 0x04})) ==
          V({4 * 0x4000, 4 * 0x4000 + 4 * 0x01020304}));
    // A longer entry than the step needs reads the same.
    CHECK(read_slots(pof0({0x80, 0x01, 0xC0, 0x00, 0x00, 0x01})) == V({4, 8}));
    // Bytes whose top bits are 0 are skipped wherever they are, not only at the end.
    CHECK(read_slots(pof0({0x00, 0x41, 0x3F, 0x01, 0x41, 0x00, 0x00})) == V({4, 8}));
    // The largest slot.
    CHECK(read_slots(pof0({0xFF, 0xFF, 0xFF, 0xFF})) == V({0xFFFFFFFCu}));
    // An empty table; bytes after the table are not read.
    CHECK(read_slots(pof0({})).empty());
    std::vector<uint8_t> after = pof0({0x41});
    after.push_back(0x41);
    CHECK(read_slots(after) == V({4}));

    // Fewer slots than the table holds: the first ones, and the count.
    const std::vector<uint8_t> three = pof0({0x41, 0x41, 0x41, 0x00});
    uint32_t slots[2] = {0, 0};
    uint32_t count = 0;
    CHECK_EQ(sl_ninja_pof0_read(three.data(), three.size(), slots, 2, &count), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(count, 3u);
    CHECK_EQ(slots[0], 4u);
    CHECK_EQ(slots[1], 8u);
}

TEST_CASE("kit ninja: a POF0 table that is short, of another tag or that relocates twice is refused") {
    uint32_t count = 5;
    const std::vector<uint8_t> ok = pof0({0x41});
    CHECK_EQ(sl_ninja_pof0_read(ok.data(), ok.size(), nullptr, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_pof0_read(nullptr, 9, nullptr, 0, &count), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(count, 0u);
    for (size_t n = 0; n < 8; ++n) {
        count = 5;
        CHECK_EQ(sl_ninja_pof0_read(ok.data(), n, nullptr, 0, &count), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(count, 0u);
    }
    std::vector<uint8_t> tag = ok;
    tag[3] = '1';
    read_slots(tag, SL_ERROR_INVALID_ARGUMENT);
    tag = ok;
    tag[0] = 'p';
    read_slots(tag, SL_ERROR_INVALID_ARGUMENT);
    // A table past the data.
    read_slots(pof0({0x41}, 2), SL_ERROR_INVALID_ARGUMENT);
    read_slots(pof0({0x41}, 0xFFFFFFFFu - 1), SL_ERROR_INVALID_ARGUMENT);
    // Entries cut short at the table's end, whatever follows it.
    for (const auto& t : {pof0({0x80}), pof0({0xC0}), pof0({0xC0, 0x00}), pof0({0xC0, 0x00, 0x00}), pof0({0x41, 0x81}),
                          pof0({0x41, 0xC1, 0x00, 0x00})}) {
        std::vector<uint8_t> more = t;
        more.insert(more.end(), {0x00, 0x00, 0x00});
        read_slots(t, SL_ERROR_INVALID_ARGUMENT);
        read_slots(more, SL_ERROR_INVALID_ARGUMENT);
    }
    // A step of 0 after the first, in every length.
    read_slots(pof0({0x41, 0x40}), SL_ERROR_INVALID_ARGUMENT);
    read_slots(pof0({0x40, 0x80, 0x00}), SL_ERROR_INVALID_ARGUMENT);
    read_slots(pof0({0x41, 0xC0, 0x00, 0x00, 0x00}), SL_ERROR_INVALID_ARGUMENT);
    // A slot past 32 bits.
    read_slots(pof0({0xFF, 0xFF, 0xFF, 0xFF, 0x41}), SL_ERROR_INVALID_ARGUMENT);
    read_slots(pof0({0xFF, 0xFF, 0xFF, 0xF0, 0xBF, 0xFF}), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("kit ninja: a POF0 table is written in its shortest entries and read back") {
    using B = std::vector<uint8_t>;
    // Each step in the shortest entry that holds it, at each length's edges; zeros to a multiple of 4.
    CHECK(write_slots({}) == pof0({}));
    CHECK(write_slots({0}) == pof0({0x40, 0, 0, 0}));
    CHECK(write_slots({4, 8 + 4 * 62}) == pof0({0x41, 0x7F, 0, 0}));
    CHECK(write_slots({4 * 0x40}) == pof0({0x80, 0x40, 0, 0}));
    CHECK(write_slots({4 * 0x3FFF, 4 * 0x3FFF + 4 * 0x4000}) == pof0({0xBF, 0xFF, 0xC0, 0x00, 0x40, 0x00, 0, 0}));
    CHECK(write_slots({0xFFFFFFFCu}) == pof0({0xFF, 0xFF, 0xFF, 0xFF}));
    CHECK(write_slots({4, 8, 12, 16}) == pof0({0x41, 0x41, 0x41, 0x41}));
    CHECK(write_slots({4, 8, 12, 16, 20}) == pof0({0x41, 0x41, 0x41, 0x41, 0x41, 0, 0, 0}));

    // Round trips: slots read back, and a table in the shortest form written back byte for byte.
    uint32_t seed = 1;
    auto next = [&seed]() { return seed = seed * 1664525u + 1013904223u; };
    for (int round = 0; round < 200; ++round) {
        std::vector<uint32_t> s;
        uint64_t at = (next() % 3 == 0) ? 0 : 4 * (1 + next() % 100);
        const uint32_t n = next() % 64;
        for (uint32_t i = 0; i < n && at <= 0xFFFFFFFCu; ++i) {
            s.push_back(static_cast<uint32_t>(at));
            const uint32_t kind = next() % 8;
            at += 4ull * (kind < 5 ? 1 + next() % 0x3F : kind < 7 ? 1 + next() % 0x3FFF : 1 + next() % 0x3FFFFF);
        }
        const B table = write_slots(s);
        CHECK_EQ(table.size() % 4, size_t{0});
        CHECK(read_slots(table) == s);
        CHECK(write_slots(read_slots(table)) == table);
    }
}

TEST_CASE("kit ninja: a POF0 write refuses slots out of order, unaligned, and a buffer too small") {
    const uint32_t ok[2] = {4, 8};
    size_t size = 9;
    uint8_t out[16] = {};
    CHECK_EQ(sl_ninja_pof0_write(ok, 2, out, sizeof out, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_pof0_write(nullptr, 2, out, sizeof out, &size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(size, size_t{0});
    CHECK_EQ(sl_ninja_pof0_write(nullptr, 0, out, sizeof out, &size), SL_OK);
    CHECK_EQ(size, size_t{8});
    for (const auto& bad : {std::vector<uint32_t>{4, 4}, {8, 4}, {2}, {4, 6}, {0, 0}, {4, 8, 7}}) {
        size = 9;
        std::memset(out, 0x55, sizeof out);
        CHECK_EQ(sl_ninja_pof0_write(bad.data(), static_cast<uint32_t>(bad.size()), out, sizeof out, &size),
                 SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(size, size_t{0});
        CHECK_EQ(out[0], 0x55);
    }
    // A buffer one byte short: the size still given, nothing written.
    std::memset(out, 0x55, sizeof out);
    CHECK_EQ(sl_ninja_pof0_write(ok, 2, out, 11, &size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(size, size_t{12});
    CHECK_EQ(out[0], 0x55);
    CHECK_EQ(sl_ninja_pof0_write(ok, 2, out, 12, &size), SL_OK);
    CHECK_EQ(out[8], 0x41);
}
