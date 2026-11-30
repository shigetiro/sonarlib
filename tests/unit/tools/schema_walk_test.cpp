// SPDX-License-Identifier: GPL-3.0-or-later
// sl_schema_walk (sonar/import_walk.h) through the visitors and type descriptions sl-schema writes from
// schema_walk.schema: console regions built by hand and laid out again in schema_walk.h's structures, each count
// form, each check the walk fails, and each allocation failing in turn; and sl_schema_walk_gaps over regions that
// hold bytes their root does not reach.
#include "schema_walk.schema.h"

#include <sonar/base/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/import_walk.h>

#include "sl_test.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern "C" int sl_test_schema_walk_c(void);

namespace {

constexpr size_t pointer = sizeof(void*);

size_t round_up(size_t v, size_t align) { return (v + align - 1) / align * align; }

// A console region being built: its bytes, big-endian unless a call says otherwise, and its relocation slots.
struct Region {
    std::vector<uint8_t> bytes;
    std::vector<uint32_t> slots;
    std::vector<sl_schema_call> calls;
    uint32_t alignment = 0;
    uint32_t end_alignment = 0;

    explicit Region(size_t size) : bytes(size, 0) {}

    void u8(size_t at, uint8_t v) { bytes.at(at) = v; }
    void be16(size_t at, uint16_t v) {
        bytes.at(at) = static_cast<uint8_t>(v >> 8);
        bytes.at(at + 1) = static_cast<uint8_t>(v);
    }
    void be32(size_t at, uint32_t v) {
        be16(at, static_cast<uint16_t>(v >> 16));
        be16(at + 2, static_cast<uint16_t>(v));
    }
    void le16(size_t at, uint16_t v) {
        bytes.at(at) = static_cast<uint8_t>(v);
        bytes.at(at + 1) = static_cast<uint8_t>(v >> 8);
    }
    void le32(size_t at, uint32_t v) {
        le16(at, static_cast<uint16_t>(v));
        le16(at + 2, static_cast<uint16_t>(v >> 16));
    }
    // A pointer at `at` to the region's byte `to`, which a slot lists.
    void ptr(size_t at, uint32_t to) {
        be32(at, to);
        slots.push_back(static_cast<uint32_t>(at));
    }
    void le_ptr(size_t at, uint32_t to) {
        le32(at, to);
        slots.push_back(static_cast<uint32_t>(at));
    }
    // A string and its NUL at `at`.
    void text(size_t at, const char* s) {
        const size_t size = std::strlen(s) + 1;
        REQUIRE(at + size <= bytes.size());
        std::memcpy(bytes.data() + at, s, size);
    }

    // What sl_schema_walk takes to lay it out from `root`, its slots sorted.
    sl_schema_walk_desc desc(const sl_schema_target& root_target, uint64_t root = 0) {
        std::sort(slots.begin(), slots.end());
        sl_schema_walk_desc d{};
        d.console = bytes.data();
        d.console_size = bytes.size();
        d.slots = slots.data();
        d.slot_count = slots.size();
        d.root = root;
        d.root_target = &root_target;
        d.calls = calls.data();
        d.call_count = calls.size();
        d.alignment = alignment;
        d.end_alignment = end_alignment;
        return d;
    }
};

// The root: `count` structures of `type`.
sl_schema_target root_of(const sl_schema_type& type, uint64_t count = 1) {
    sl_schema_target t{};
    t.kind = SL_SCHEMA_TARGET_STRUCT;
    t.type = &type;
    t.count.kind = SL_SCHEMA_COUNT_CONSTANT;
    t.count.value = count;
    return t;
}

// A walk's result, freed with it.
struct Walked {
    sl_schema_walk_out out{};
    sl_schema_walk_result result;

    explicit Walked(const sl_schema_walk_desc& desc) : result(sl_schema_walk(&desc, &out)) {}
    Walked(const Walked&) = delete;
    Walked& operator=(const Walked&) = delete;
    ~Walked() { sl_schema_walk_free(&out); }

    uint8_t* host() const { return static_cast<uint8_t*>(out.host); }
    // The host slots' offsets.
    std::vector<size_t> slots() const { return std::vector<size_t>(out.slots, out.slots + out.slot_count); }
    // Adds the host bytes' address to each slot, as a port's loader does, and returns the root.
    template <class T>
    T* relocate() {
        for (size_t i = 0; i < out.slot_count; ++i) {
            uintptr_t value = 0;
            std::memcpy(&value, host() + out.slots[i], sizeof value);
            value += reinterpret_cast<uintptr_t>(out.host);
            std::memcpy(host() + out.slots[i], &value, sizeof value);
        }
        return reinterpret_cast<T*>(host() + out.root);
    }
};

// The fill of the gaps a GapWalked keeps.
constexpr uint8_t gap_fill = 0xDD;

// A walk that keeps gaps: its result and its gaps, freed with it.
struct GapWalked {
    sl_schema_walk_out out{};
    sl_schema_walk_gap* gaps = reinterpret_cast<sl_schema_walk_gap*>(this); // a failed walk leaves NULL and 0
    size_t gap_count = 99;
    sl_schema_walk_result result;

    explicit GapWalked(const sl_schema_walk_desc& desc)
        : result(sl_schema_walk_gaps(&desc, gap_fill, &out, &gaps, &gap_count)) {}
    GapWalked(const GapWalked&) = delete;
    GapWalked& operator=(const GapWalked&) = delete;
    ~GapWalked() {
        sl_schema_walk_gaps_free(gaps, gap_count);
        sl_schema_walk_free(&out);
    }

    uint8_t* host() const { return static_cast<uint8_t*>(out.host); }
    std::vector<size_t> slots() const { return std::vector<size_t>(out.slots, out.slots + out.slot_count); }
    // The gaps, one a line: "<console>+<bytes> <host>", in hex.
    std::string gaps_text() const {
        std::string text;
        for (size_t i = 0; i < gap_count; ++i) {
            char line[96];
            std::snprintf(line, sizeof line, "%llx+%llx %zx\n", static_cast<unsigned long long>(gaps[i].console),
                          static_cast<unsigned long long>(gaps[i].size), gaps[i].host);
            text += line;
        }
        return text;
    }
    // Whether each byte of each gap in the copy is the fill.
    bool filled() const {
        for (size_t i = 0; i < gap_count; ++i) {
            for (uint64_t b = 0; b < gaps[i].size; ++b) {
                if (host()[gaps[i].host + b] != gap_fill)
                    return false;
            }
        }
        return true;
    }
    template <class T>
    T* relocate() {
        for (size_t i = 0; i < out.slot_count; ++i) {
            uintptr_t value = 0;
            std::memcpy(&value, host() + out.slots[i], sizeof value);
            value += reinterpret_cast<uintptr_t>(out.host);
            std::memcpy(host() + out.slots[i], &value, sizeof value);
        }
        return reinterpret_cast<T*>(host() + out.root);
    }
};

// A line of GapWalked::gaps_text.
std::string gap_line(uint64_t console, uint64_t size, size_t host) {
    char line[96];
    std::snprintf(line, sizeof line, "%llx+%llx %zx\n", static_cast<unsigned long long>(console),
                  static_cast<unsigned long long>(size), host);
    return line;
}

const char* result_name(sl_schema_walk_result result) {
    switch (result) {
    case SL_SCHEMA_WALK_OK: return "OK";
    case SL_SCHEMA_WALK_UNREACHED_SLOT: return "UNREACHED_SLOT";
    case SL_SCHEMA_WALK_UNLISTED_POINTER: return "UNLISTED_POINTER";
    case SL_SCHEMA_WALK_UNCOVERED_BYTE: return "UNCOVERED_BYTE";
    case SL_SCHEMA_WALK_NULL_SLOT: return "NULL_SLOT";
    case SL_SCHEMA_WALK_NO_TARGET: return "NO_TARGET";
    case SL_SCHEMA_WALK_OUT_OF_RANGE: return "OUT_OF_RANGE";
    case SL_SCHEMA_WALK_OVERLAP: return "OVERLAP";
    case SL_SCHEMA_WALK_UNTERMINATED: return "UNTERMINATED";
    case SL_SCHEMA_WALK_BAD_EXTENT: return "BAD_EXTENT";
    case SL_SCHEMA_WALK_NO_CALL: return "NO_CALL";
    case SL_SCHEMA_WALK_CALL_FAILED: return "CALL_FAILED";
    case SL_SCHEMA_WALK_BAD_SLOTS: return "BAD_SLOTS";
    case SL_SCHEMA_WALK_OUT_OF_MEMORY: return "OUT_OF_MEMORY";
    case SL_SCHEMA_WALK_INVALID_ARGUMENT: return "INVALID_ARGUMENT";
    case SL_SCHEMA_WALK_GAP_EXTENT: return "GAP_EXTENT";
    }
    return "?";
}

// A walk of `desc` as "<RESULT> at <offset> <type> <field>", "-" for a NULL name, after checking that a failed walk
// left nothing else in its result; "OK" when it succeeds.
std::string walked(const sl_schema_walk_desc& desc) {
    Walked walk(desc);
    if (walk.result == SL_SCHEMA_WALK_OK)
        return "OK";
    const sl_schema_walk_out& out = walk.out;
    CHECK(out.host == nullptr);
    CHECK(out.slots == nullptr);
    CHECK(out.objects == nullptr);
    CHECK(out.host_size == 0 && out.host_align == 0 && out.slot_count == 0 && out.root == 0);
    CHECK_EQ(out.object_count, size_t{0});
    char text[160];
    std::snprintf(text, sizeof text, "%s at 0x%llx %s %s", result_name(walk.result),
                  static_cast<unsigned long long>(out.error_offset), out.error_type ? out.error_type : "-",
                  out.error_field ? out.error_field : "-");
    return text;
}

// walked() for a walk that keeps gaps: a failed one lists no gap either.
std::string gap_walked(const sl_schema_walk_desc& desc) {
    GapWalked walk(desc);
    if (walk.result == SL_SCHEMA_WALK_OK)
        return "OK";
    const sl_schema_walk_out& out = walk.out;
    CHECK(out.host == nullptr);
    CHECK(out.slots == nullptr);
    CHECK(out.objects == nullptr);
    CHECK(out.host_size == 0 && out.host_align == 0 && out.slot_count == 0 && out.root == 0);
    CHECK_EQ(out.object_count, size_t{0});
    CHECK(walk.gaps == nullptr);
    CHECK_EQ(walk.gap_count, size_t{0});
    char text[160];
    std::snprintf(text, sizeof text, "%s at 0x%llx %s %s", result_name(walk.result),
                  static_cast<unsigned long long>(out.error_offset), out.error_type ? out.error_type : "-",
                  out.error_field ? out.error_field : "-");
    return text;
}

// A walk's objects, one a line: "<console>+<bytes> <host>+<bytes> <what>", the offsets in hex, <what> a structure's
// name, a scalar's type and order ("u16 be"), "string", or a pointer array's order ("ptr be").
std::string objects_of(const sl_schema_walk_out& out) {
    static const char* const scalars[] = {"u8", "s8", "u16", "s16", "u32", "s32", "u64", "s64", "f32", "f64"};
    std::string text;
    for (size_t i = 0; i < out.object_count; ++i) {
        const sl_schema_walk_object& o = out.objects[i];
        std::string what;
        const char* order = o.order == SL_SCHEMA_ORDER_LITTLE ? " le" : " be";
        switch (o.kind) {
        case SL_SCHEMA_TARGET_STRUCT: what = o.type ? o.type->name : "?"; break;
        case SL_SCHEMA_TARGET_SCALAR: what = std::string(scalars[o.scalar]) + order; break;
        case SL_SCHEMA_TARGET_STRING: what = "string"; break;
        case SL_SCHEMA_TARGET_PTR: what = std::string("ptr") + order; break;
        }
        char line[128];
        std::snprintf(line, sizeof line, "%llx+%llx %zx+%zx %s\n", static_cast<unsigned long long>(o.console),
                      static_cast<unsigned long long>(o.console_size), o.host, o.host_size, what.c_str());
        text += line;
    }
    return text;
}

// A line of objects_of.
std::string object_line(uint64_t console, uint64_t console_size, size_t host, size_t host_size, const char* what) {
    char line[128];
    std::snprintf(line, sizeof line, "%llx+%llx %zx+%zx %s\n", static_cast<unsigned long long>(console),
                  static_cast<unsigned long long>(console_size), host, host_size, what);
    return line;
}

// One ptr field as a visitor reported it, its counts copied.
struct Seen {
    std::string name;
    uint64_t console_offset;
    size_t host_offset;
    sl_schema_policy policy;
    sl_schema_order order;
    const sl_schema_target* target;
    std::vector<uint64_t> counts;
};

// The levels of a target: it and each `next`.
size_t levels(const sl_schema_target* t) {
    size_t n = 0;
    for (; t; t = t->kind == SL_SCHEMA_TARGET_PTR ? t->next : nullptr)
        ++n;
    return n;
}

int record(void* user, const sl_schema_ptr* p) {
    auto& seen = *static_cast<std::vector<Seen>*>(user);
    Seen s{p->name, p->console_offset, p->host_offset, p->policy, p->order, p->target, {}};
    if (p->counts)
        s.counts.assign(p->counts, p->counts + levels(p->target));
    seen.push_back(std::move(s));
    return 1;
}

int stop(void* user, const sl_schema_ptr*) {
    ++*static_cast<int*>(user);
    return 0;
}

// The byte offset of `member` in `object`.
template <class T, class M>
size_t offset_in(const T& object, const M& member) {
    return static_cast<size_t>(reinterpret_cast<const uint8_t*>(&member) - reinterpret_cast<const uint8_t*>(&object));
}

// Two nodes, each the other's next, sharing a leaf, the second's name the first's tail; the first's owner holds a
// value the game would replace.
Region node_tree() {
    Region r(0x38);
    r.be32(0x00, 1);
    r.ptr(0x04, 0x14);
    r.ptr(0x08, 0x28);
    r.ptr(0x0C, 0x30);
    r.be32(0x10, 0x80001234); // owner, policy null: no slot lists it
    r.be32(0x14, 2);
    r.ptr(0x18, 0x00); // a listed 0: the region's first byte
    r.ptr(0x1C, 0x28);
    r.ptr(0x20, 0x32);
    r.be32(0x28, 0x77);
    r.be16(0x2C, 0x1234);
    r.text(0x30, "root"); // 0x35 to 0x37 pad the region's end
    r.end_alignment = 4;
    return r;
}

// Two nodes, each the other's next, and their leaf, among bytes the first node does not reach: between the first
// node and the leaf a third node that points at both, between the leaf and the second node 16 bytes that hold no
// pointer, and after the second node a listed 0 and four zeros.
Region island_region() {
    Region r(0x5C);
    r.be32(0x00, 1);
    r.ptr(0x04, 0x40);
    r.ptr(0x08, 0x28);
    r.be32(0x14, 9); // the node nothing points at
    r.ptr(0x18, 0x00);
    r.ptr(0x1C, 0x28);
    r.be32(0x28, 0x77);
    r.be16(0x2C, 0x1234);
    for (size_t i = 0x30; i < 0x40; ++i)
        r.u8(i, static_cast<uint8_t>(i));
    r.be32(0x40, 2);
    r.ptr(0x44, 0x00);
    r.ptr(0x48, 0x28);
    r.ptr(0x54, 0x00);
    return r;
}

// The `[call byte_count]` function: answers `answer`, or fails, and keeps what it was asked.
struct ByteCount {
    uint64_t answer = 5;
    bool fails = false;
    int calls = 0;
    sl_schema_call_query asked{};
    uint16_t asked_count = 0;

    static int fn(void* user, const sl_schema_call_query* q, uint64_t* n) {
        ByteCount& self = *static_cast<ByteCount*>(user);
        ++self.calls;
        self.asked = *q;
        self.asked_count = q->holder_host ? static_cast<const walk_counts*>(q->holder_host)->count : uint16_t{0};
        if (self.fails)
            return 0;
        *n = self.answer;
        return 1;
    }
};

// Counts and each target: three leaves by count, two u16s, five bytes by a call, and u32s to the region's end.
Region counts_region(ByteCount& byte_count) {
    Region r(0x48);
    r.be16(0x00, 3);
    r.ptr(0x04, 0x18);
    r.ptr(0x08, 0x30);
    r.ptr(0x0C, 0x34);
    r.ptr(0x10, 0x3C);
    for (uint32_t i = 0; i < 3; ++i) {
        r.be32(0x18 + 8 * i, 10 + i);
        r.be16(0x1C + 8 * i, static_cast<uint16_t>(100 + i));
    }
    r.be16(0x30, 0xAAAA);
    r.be16(0x32, 0x5555);
    for (uint8_t i = 0; i < 5; ++i)
        r.u8(0x34 + i, static_cast<uint8_t>(i + 1)); // 0x39 to 0x3B pad to the u32s
    r.be32(0x3C, 0x01020304);
    r.be32(0x40, 5);
    r.be32(0x44, 0xFFFFFFFF);
    r.calls.push_back(sl_schema_call{"byte_count", ByteCount::fn, &byte_count});
    return r;
}

void link(Region& r, size_t at, uint16_t id, uint16_t value, uint32_t bits) {
    r.be16(at, id);
    r.be16(at + 2, value);
    r.be32(at + 4, bits);
}

// Two links whose last ends by its bits: last 0 kind 0x7F, then last 1 kind 2.
Region lists_region() {
    Region r(0x5C);
    r.ptr(0x00, 0x10);
    r.ptr(0x04, 0x28);
    r.ptr(0x08, 0x38);
    r.ptr(0x0C, 0x40);
    link(r, 0x10, 1, 10, 0);
    link(r, 0x18, 2, 20, 0);
    link(r, 0x20, 0xFFFF, 30, 0); // id -1 ends the count
    link(r, 0x28, 5, 50, 0x7F000000);
    link(r, 0x30, 6, 60, 0x82000000);
    r.be16(0x38, 1);
    r.be16(0x3A, 2); // 0x3C's 0 ends the words, 0x3E pads to the table
    r.ptr(0x40, 0x4C);
    r.ptr(0x44, 0x54); // 0x48's unlisted 0 ends the table
    r.be32(0x4C, 7);
    r.be32(0x54, 8);
    return r;
}

// Two arrays of pointers to NULL-ended arrays of pointers to two u32s each, one u32 pair shared.
Region deep_region() {
    Region r(0x34);
    r.be32(0x00, 2);
    r.ptr(0x04, 0x08);
    r.ptr(0x08, 0x10);
    r.ptr(0x0C, 0x1C);
    r.ptr(0x10, 0x24);
    r.ptr(0x14, 0x2C);
    r.ptr(0x1C, 0x2C);
    r.be32(0x24, 1);
    r.be32(0x28, 2);
    r.be32(0x2C, 3);
    r.be32(0x30, 4);
    return r;
}

// A little-endian structure: its count and pointers in its order, its u16s in it too, its leaves big-endian.
Region little_region() {
    Region r(0x20);
    r.le16(0x00, 2);
    r.le_ptr(0x04, 0x0C);
    r.le_ptr(0x08, 0x10);
    r.le16(0x0C, 0x1234);
    r.le16(0x0E, 0xABCD);
    r.be32(0x10, 0x01020304);
    r.be16(0x14, 0x0506);
    r.be32(0x18, 9);
    return r;
}

// Two shapes from the root, a circle and a polygon.
Region shapes_region() {
    Region r(0x28);
    r.u8(0x00, 1);
    r.ptr(0x04, 0x18);
    r.be32(0x08, 7);
    r.u8(0x0C, 2);
    r.be32(0x10, 3);
    r.ptr(0x14, 0x20);
    r.be32(0x18, 0x42);
    r.be16(0x20, 0xFFFF);
    r.be16(0x22, 2);
    r.be16(0x24, 0xFFFD);
    r.end_alignment = 4;
    return r;
}

// A holder's array of ptr fields, its pair sharing a leaf with it, and two names, the second the first's tail.
Region holder_region() {
    Region r(0x40);
    r.ptr(0x00, 0x18);
    r.ptr(0x04, 0x20);
    r.ptr(0x08, 0x18);
    r.ptr(0x0C, 0x28);
    r.ptr(0x10, 0x30);
    r.be32(0x14, 0x99);
    r.be32(0x18, 1);
    r.be32(0x20, 2);
    r.be32(0x28, 3);
    r.ptr(0x30, 0x38);
    r.ptr(0x34, 0x3A);
    r.text(0x38, "zone");
    r.end_alignment = 4;
    return r;
}

// Two leaves, then a string only the third node names, then three nodes: the leaves' extent first takes the
// string's bytes as a third leaf, until the nodes' extent finds the string.
Region extents_region() {
    Region r(0x5C);
    r.ptr(0x00, 0x08);
    r.ptr(0x04, 0x20);
    r.be32(0x08, 1);
    r.be32(0x10, 2);
    r.text(0x18, "strings");
    r.be32(0x20, 11);
    r.be32(0x34, 12);
    r.be32(0x48, 13);
    r.ptr(0x54, 0x18);
    return r;
}

// A pointer to the second of three leaves another pointer counts.
Region inside_region(uint32_t middle) {
    Region r(0x24);
    r.ptr(0x00, middle);
    r.be16(0x04, 3);
    r.ptr(0x08, 0x0C);
    r.be32(0x0C, 1);
    r.be32(0x14, 2);
    r.be32(0x1C, 3);
    return r;
}

struct LeakCheck {
    sl_alloc_stats before = sl_mem_stats();
    ~LeakCheck() {
        const sl_alloc_stats after = sl_mem_stats();
        CHECK_EQ(after.bytes_live, before.bytes_live);
        CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
    }
};

// While alive, fails the allocation numbered `at` from 0 and lets every other through; frees reach the system
// allocator.
struct FailAt {
    uint64_t at;
    uint64_t seen = 0;
    bool failed = false;
    const sl_allocator allocator{alloc, release, this};

    explicit FailAt(uint64_t n) : at(n) { sl_mem_set_allocator(&allocator); }
    FailAt(const FailAt&) = delete;
    FailAt& operator=(const FailAt&) = delete;
    ~FailAt() { sl_mem_set_allocator(nullptr); }

    static void* alloc(void* user, size_t size, size_t align) {
        FailAt& self = *static_cast<FailAt*>(user);
        if (self.seen++ == self.at) {
            self.failed = true;
            return nullptr;
        }
        const sl_allocator* system = sl_allocator_system();
        return system->alloc(system->user, size, align);
    }
    static void release(void*, void* ptr, size_t size, size_t align) {
        const sl_allocator* system = sl_allocator_system();
        system->free(system->user, ptr, size, align);
    }
};

// Walks `desc` with each of its allocations failing in turn: each such walk fails with OUT_OF_MEMORY, its result
// empty and nothing leaked, until one that needs no more allocations succeeds. With `gap_count` the walk keeps
// gaps, and the one that succeeds lists that many.
void check_out_of_memory(const sl_schema_walk_desc& desc, const size_t* gap_count = nullptr) {
    for (uint64_t n = 0;; ++n) {
        REQUIRE(n < 100000);
        LeakCheck leaks;
        sl_schema_walk_out out{};
        sl_schema_walk_gap* gaps = nullptr;
        size_t gaps_listed = 0;
        sl_schema_walk_result result;
        bool failed;
        {
            FailAt fail(n);
            result = gap_count ? sl_schema_walk_gaps(&desc, gap_fill, &out, &gaps, &gaps_listed)
                               : sl_schema_walk(&desc, &out);
            failed = fail.failed;
        }
        if (!failed) {
            CHECK_EQ(result, SL_SCHEMA_WALK_OK);
            CHECK(n > 0);
            if (gap_count)
                CHECK_EQ(gaps_listed, *gap_count);
            sl_schema_walk_gaps_free(gaps, gaps_listed);
            sl_schema_walk_free(&out);
            return;
        }
        CHECK_EQ(result, SL_SCHEMA_WALK_OUT_OF_MEMORY);
        CHECK(out.host == nullptr && out.slots == nullptr && out.slot_count == 0 && out.host_size == 0);
        CHECK(gaps == nullptr);
        CHECK_EQ(gaps_listed, size_t{0});
        sl_schema_walk_free(&out);
    }
}

} // namespace

TEST_CASE("the type descriptions give each structure's console and host sizes, its converter and its visitor") {
    CHECK_EQ(walk_Leaf_type.name, "Leaf");
    CHECK_EQ(walk_Leaf_type.console_size, uint64_t{8});
    CHECK_EQ(walk_Leaf_type.console_align, 4u);
    CHECK_EQ(walk_Leaf_type.host_size, sizeof(walk_leaf));
    CHECK_EQ(walk_Leaf_type.host_align, alignof(walk_leaf));
    CHECK(walk_Leaf_type.from_console != nullptr);
    CHECK(walk_Leaf_type.visit == nullptr); // no ptr field
    CHECK(walk_Link_type.visit == nullptr);
    CHECK_EQ(walk_Node_type.name, "Node");
    CHECK_EQ(walk_Node_type.console_size, uint64_t{WALK_NODE_CONSOLE_SIZE});
    CHECK_EQ(walk_Node_type.host_size, sizeof(walk_node));
    CHECK_EQ(walk_Node_type.host_align, alignof(walk_node));
    CHECK_EQ(walk_Shape_type.console_align, 4u);
    CHECK_EQ(walk_Block_type.console_align, 16u); // its `align`, over its bytes' 1
    CHECK_EQ(walk_Blocks_type.console_align, 4u);
    CHECK_EQ(walk_Holder_type.host_size, sizeof(walk_holder));

    // Through the description: converted, then visited.
    const uint8_t console[WALK_NODE_CONSOLE_SIZE] = {0, 0, 0, 9, 0, 0, 0, 0x14};
    walk_node node;
    walk_Node_type.from_console(&node, console);
    CHECK_EQ(node.id, 9u);
    CHECK_EQ(reinterpret_cast<uintptr_t>(node.next), uintptr_t{0x14});
    std::vector<Seen> seen;
    REQUIRE(walk_Node_type.visit != nullptr);
    CHECK_EQ(walk_Node_type.visit(&node, record, &seen), 1);
    CHECK_EQ(seen.size(), size_t{4});
}

TEST_CASE("the visitors report each ptr field with its offsets, policy, target and counts") {
    std::vector<Seen> seen;
    walk_node node{};
    REQUIRE_EQ(walk_Node_visit(&node, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{4});
    CHECK_EQ(seen[0].name.c_str(), "Node.next");
    CHECK_EQ(seen[0].console_offset, uint64_t{4});
    CHECK_EQ(seen[0].host_offset, offsetof(walk_node, next));
    CHECK_EQ(seen[0].policy, SL_SCHEMA_POLICY_OFFSET);
    CHECK_EQ(seen[0].order, SL_SCHEMA_ORDER_BIG);
    REQUIRE(seen[0].target != nullptr);
    CHECK_EQ(seen[0].target->kind, SL_SCHEMA_TARGET_STRUCT);
    CHECK(seen[0].target->type == &walk_Node_type);
    CHECK(seen[0].counts == std::vector<uint64_t>{1});
    CHECK(seen[1].target->type == &walk_Leaf_type);
    CHECK_EQ(seen[2].name.c_str(), "Node.name");
    CHECK_EQ(seen[2].target->kind, SL_SCHEMA_TARGET_STRING);
    CHECK_EQ(seen[3].name.c_str(), "Node.owner");
    CHECK_EQ(seen[3].console_offset, uint64_t{0x10});
    CHECK_EQ(seen[3].host_offset, offsetof(walk_node, owner));
    CHECK_EQ(seen[3].policy, SL_SCHEMA_POLICY_NULL);
    CHECK(seen[3].target == nullptr);
    CHECK(seen[3].counts.empty());

    // A callback that returns 0 stops the visit.
    int calls = 0;
    CHECK_EQ(walk_Node_visit(&node, stop, &calls), 0);
    CHECK_EQ(calls, 1);

    // Each count form: a member's value, a constant, a call, an extent; and a ptr with no target.
    seen.clear();
    walk_counts counts{};
    counts.count = 7;
    REQUIRE_EQ(walk_Counts_visit(&counts, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{5});
    CHECK_EQ(seen[0].target->count.kind, SL_SCHEMA_COUNT_BY);
    CHECK(seen[0].counts == std::vector<uint64_t>{7});
    CHECK_EQ(seen[1].target->kind, SL_SCHEMA_TARGET_SCALAR);
    CHECK_EQ(seen[1].target->scalar, SL_SCHEMA_SCALAR_U16);
    CHECK_EQ(seen[1].target->count.kind, SL_SCHEMA_COUNT_CONSTANT);
    CHECK_EQ(seen[1].target->count.value, uint64_t{2});
    CHECK(seen[1].counts == std::vector<uint64_t>{2});
    CHECK_EQ(seen[2].target->scalar, SL_SCHEMA_SCALAR_U8);
    CHECK_EQ(seen[2].target->count.kind, SL_SCHEMA_COUNT_CALL);
    CHECK_EQ(seen[2].target->count.call, "byte_count");
    CHECK(seen[2].counts == std::vector<uint64_t>{0});
    CHECK_EQ(seen[3].target->scalar, SL_SCHEMA_SCALAR_U32);
    CHECK_EQ(seen[3].target->count.kind, SL_SCHEMA_COUNT_EXTENT);
    CHECK_EQ(seen[4].name.c_str(), "Counts.raw");
    CHECK_EQ(seen[4].console_offset, uint64_t{0x14});
    CHECK_EQ(seen[4].policy, SL_SCHEMA_POLICY_OFFSET);
    CHECK(seen[4].target == nullptr);

    // Until counts: a signed member, a bits member, a scalar's value, and an array of pointers up to a NULL.
    seen.clear();
    walk_lists lists{};
    REQUIRE_EQ(walk_Lists_visit(&lists, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{4});
    const sl_schema_until& id = seen[0].target->count.until;
    CHECK_EQ(seen[0].target->count.kind, SL_SCHEMA_COUNT_UNTIL);
    CHECK_EQ(id.offset, uint64_t{0});
    CHECK_EQ(id.size, 2);
    CHECK_EQ(id.is_signed, 1);
    CHECK_EQ(id.value, ~uint64_t{0}); // -1
    const sl_schema_until& last = seen[1].target->count.until;
    CHECK_EQ(last.offset, uint64_t{4});
    CHECK_EQ(last.size, 4);
    CHECK_EQ(last.shift, 31);
    CHECK_EQ(last.width, 1);
    CHECK_EQ(last.value, uint64_t{1});
    CHECK_EQ(seen[2].target->kind, SL_SCHEMA_TARGET_SCALAR);
    CHECK_EQ(seen[2].target->count.until.size, 2);
    CHECK_EQ(seen[2].target->count.until.value, uint64_t{0});
    const sl_schema_target* table = seen[3].target;
    CHECK_EQ(table->kind, SL_SCHEMA_TARGET_PTR);
    CHECK_EQ(table->count.until.is_pointer, 1);
    REQUIRE(table->next != nullptr);
    CHECK(table->next->type == &walk_Leaf_type);
    CHECK(seen[3].counts == (std::vector<uint64_t>{0, 1}));

    // Three levels, the last counted by the holder's member.
    seen.clear();
    walk_deep deep{};
    deep.n = 5;
    REQUIRE_EQ(walk_Deep_visit(&deep, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{1});
    CHECK_EQ(levels(seen[0].target), size_t{3});
    CHECK(seen[0].counts == (std::vector<uint64_t>{2, 0, 5}));
    CHECK_EQ(seen[0].target->next->count.kind, SL_SCHEMA_COUNT_UNTIL);
    CHECK_EQ(seen[0].target->next->next->count.kind, SL_SCHEMA_COUNT_BY);

    // A little-endian structure: its pointers and its scalar target in its order.
    seen.clear();
    walk_little little{};
    little.count = 3;
    REQUIRE_EQ(walk_Little_visit(&little, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{2});
    CHECK_EQ(seen[0].order, SL_SCHEMA_ORDER_LITTLE);
    CHECK_EQ(seen[0].target->order, SL_SCHEMA_ORDER_LITTLE);
    CHECK(seen[0].counts == std::vector<uint64_t>{3});
    CHECK_EQ(seen[1].order, SL_SCHEMA_ORDER_LITTLE);
    CHECK_EQ(seen[1].target->count.kind, SL_SCHEMA_COUNT_EXTENT);
}

TEST_CASE("a union's visit reports the pointers of the case its member chose") {
    std::vector<Seen> seen;
    walk_shape shape{};
    shape.kind = 1;
    REQUIRE_EQ(walk_Shape_visit(&shape, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{1});
    CHECK_EQ(seen[0].name.c_str(), "Shape.u.circle.center");
    CHECK_EQ(seen[0].console_offset, uint64_t{4});
    CHECK_EQ(seen[0].host_offset, offset_in(shape, shape.u.circle.center));

    seen.clear();
    shape.kind = 2;
    shape.u.poly.count = 3;
    REQUIRE_EQ(walk_Shape_visit(&shape, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{1});
    CHECK_EQ(seen[0].name.c_str(), "Shape.u.poly.points");
    CHECK_EQ(seen[0].console_offset, uint64_t{8});
    CHECK_EQ(seen[0].host_offset, offset_in(shape, shape.u.poly.points));
    CHECK_EQ(seen[0].target->scalar, SL_SCHEMA_SCALAR_S16);
    CHECK(seen[0].counts == std::vector<uint64_t>{3});

    // A value no case names: the else holds no pointer.
    seen.clear();
    shape.kind = 3;
    REQUIRE_EQ(walk_Shape_visit(&shape, record, &seen), 1);
    CHECK(seen.empty());
}

TEST_CASE("an array of ptr fields, a structure inside and an array of pointers report in field order") {
    std::vector<Seen> seen;
    walk_holder holder{};
    REQUIRE_EQ(walk_Holder_visit(&holder, record, &seen), 1);
    REQUIRE_EQ(seen.size(), size_t{5});
    CHECK_EQ(seen[0].name.c_str(), "Holder.slots");
    CHECK_EQ(seen[0].console_offset, uint64_t{0});
    CHECK_EQ(seen[0].host_offset, offset_in(holder, holder.slots[0]));
    CHECK_EQ(seen[1].name.c_str(), "Holder.slots");
    CHECK_EQ(seen[1].console_offset, uint64_t{4});
    CHECK_EQ(seen[1].host_offset, offset_in(holder, holder.slots[1]));
    CHECK(seen[0].target == seen[1].target);
    // The inner structure's fields, under its own name, at offsets from the outer one.
    CHECK_EQ(seen[2].name.c_str(), "Pair.first");
    CHECK_EQ(seen[2].console_offset, uint64_t{8});
    CHECK_EQ(seen[2].host_offset, offset_in(holder, holder.pair.first));
    CHECK_EQ(seen[3].name.c_str(), "Pair.second");
    CHECK_EQ(seen[3].console_offset, uint64_t{0x0C});
    CHECK_EQ(seen[3].host_offset, offset_in(holder, holder.pair.second));
    CHECK_EQ(seen[4].name.c_str(), "Holder.names");
    CHECK_EQ(seen[4].target->kind, SL_SCHEMA_TARGET_PTR);
    CHECK_EQ(seen[4].target->count.value, uint64_t{2});
    CHECK_EQ(seen[4].target->next->kind, SL_SCHEMA_TARGET_STRING);
    CHECK(seen[4].counts == (std::vector<uint64_t>{2, 1}));
}

TEST_CASE("a walk lays out a tree once for each object: a cycle, a shared target and a string's tail") {
    Region r = node_tree();
    const sl_schema_target root = root_of(walk_Node_type);
    Walked walk(r.desc(root));
    REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
    // The nodes, the leaf, then the string, in the console's order; each pointer a pointer-wide slot.
    const size_t n = sizeof(walk_node);
    CHECK_EQ(walk.out.host_size, 2 * n + sizeof(walk_leaf) + 5);
    CHECK_EQ(walk.out.host_align, alignof(walk_node));
    CHECK_EQ(reinterpret_cast<uintptr_t>(walk.out.host) % alignof(walk_node), uintptr_t{0});
    CHECK_EQ(walk.out.root, size_t{0});
    CHECK(walk.slots() == (std::vector<size_t>{offsetof(walk_node, next), offsetof(walk_node, leaf),
                                               offsetof(walk_node, name), n + offsetof(walk_node, next),
                                               n + offsetof(walk_node, leaf), n + offsetof(walk_node, name)}));

    const walk_node* a = walk.relocate<walk_node>();
    const walk_node* b = a->next;
    CHECK_EQ(a->id, 1u);
    REQUIRE(b == a + 1);
    CHECK_EQ(b->id, 2u);
    CHECK(b->next == a);
    REQUIRE(a->leaf != nullptr);
    CHECK(a->leaf == b->leaf);
    CHECK_EQ(a->leaf->id, 0x77u);
    CHECK_EQ(a->leaf->value, 0x1234);
    CHECK_EQ(a->name, "root");
    CHECK(b->name == a->name + 2);
    CHECK(a->owner == nullptr); // policy null: the game sets it
    CHECK(b->owner == nullptr);

    // Its objects: the two nodes apart, as no pointer reaches inside one, and the string's tail merged into it.
    const size_t leaf = sizeof(walk_leaf);
    CHECK_EQ(objects_of(walk.out), object_line(0x00, 0x14, 0, n, "Node") + object_line(0x14, 0x14, n, n, "Node") +
                                       object_line(0x28, walk_Leaf_type.console_size, 2 * n, leaf, "Leaf") +
                                       object_line(0x30, 5, 2 * n + leaf, 5, "string"));

    // From the second node: the same copy, its root that node.
    {
        Walked from_b(r.desc(root, 0x14));
        REQUIRE_EQ(from_b.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(from_b.out.host_size, walk.out.host_size);
        CHECK_EQ(from_b.out.root, n);
        CHECK(from_b.slots() == walk.slots());
    }

    // Without the end's alignment, its three zeros are bytes no object covers.
    r.end_alignment = 0;
    CHECK_EQ(walked(r.desc(root)).c_str(), "UNCOVERED_BYTE at 0x35 - -");
}

TEST_CASE("each count form counts its target: by a member, a constant, a call and an extent") {
    ByteCount byte_count;
    Region r = counts_region(byte_count);
    const sl_schema_target root = root_of(walk_Counts_type);
    {
        Walked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        const size_t c = sizeof(walk_counts);
        CHECK_EQ(walk.out.host_size, c + 48); // 3 leaves, 2 u16s, 5 bytes, 3 bytes to align, 3 u32s
        CHECK_EQ(walk.out.slot_count, size_t{4});
        const walk_counts* counts = walk.relocate<walk_counts>();
        CHECK_EQ(counts->count, 3);
        CHECK_EQ(counts->items[0].id, 10u);
        CHECK_EQ(counts->items[2].id, 12u);
        CHECK_EQ(counts->items[1].value, 101);
        CHECK_EQ(counts->pair[0], 0xAAAA);
        CHECK_EQ(counts->pair[1], 0x5555);
        const uint8_t bytes[] = {1, 2, 3, 4, 5};
        CHECK(std::memcmp(counts->bytes, bytes, sizeof bytes) == 0);
        CHECK_EQ(counts->rest[0], 0x01020304u);
        CHECK_EQ(counts->rest[1], 5u);
        CHECK_EQ(counts->rest[2], 0xFFFFFFFFu);
        CHECK(counts->raw == nullptr);
        // Its objects: each scalar target at its host alignment, the u32s after 3 bytes that align them.
        const size_t leaves = 3 * sizeof(walk_leaf);
        CHECK_EQ(objects_of(walk.out), object_line(0x00, walk_Counts_type.console_size, 0, c, "Counts") +
                                           object_line(0x18, 0x18, c, leaves, "Leaf") +
                                           object_line(0x30, 4, c + leaves, 4, "u16 be") +
                                           object_line(0x34, 5, c + leaves + 4, 5, "u8 be") +
                                           object_line(0x3C, 0x0C, c + leaves + 12, 0x0C, "u32 be"));
    }
    // What the call was asked.
    CHECK_EQ(byte_count.calls, 1);
    const sl_schema_call_query& q = byte_count.asked;
    CHECK_EQ(q.name, "byte_count");
    CHECK(q.console == r.bytes.data());
    CHECK_EQ(q.console_size, r.bytes.size());
    REQUIRE(q.target != nullptr);
    CHECK_EQ(q.target->count.kind, SL_SCHEMA_COUNT_CALL);
    CHECK_EQ(q.target_offset, uint64_t{0x34});
    CHECK_EQ(q.pointer_offset, uint64_t{0x0C});
    CHECK(q.holder == &walk_Counts_type);
    CHECK_EQ(q.holder_offset, uint64_t{0});
    CHECK_EQ(byte_count.asked_count, 3);

    byte_count.fails = true;
    CHECK_EQ(walked(r.desc(root)).c_str(), "CALL_FAILED at 0x34 u8 Counts.bytes");
    byte_count.fails = false;
    byte_count.answer = 100;
    CHECK_EQ(walked(r.desc(root)).c_str(), "OUT_OF_RANGE at 0x34 u8 Counts.bytes");
    r.calls[0].name = "other";
    CHECK_EQ(walked(r.desc(root)).c_str(), "NO_CALL at 0x34 u8 Counts.bytes");
    r.calls.clear();
    CHECK_EQ(walked(r.desc(root)).c_str(), "NO_CALL at 0x34 u8 Counts.bytes");
}

TEST_CASE("until counts end at their member's value, a bits member's, a scalar's and an unlisted NULL") {
    Region r = lists_region();
    const sl_schema_target root = root_of(walk_Lists_type);
    Walked walk(r.desc(root));
    REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
    CHECK_EQ(walk.out.slot_count, size_t{6});
    const walk_lists* lists = walk.relocate<walk_lists>();
    CHECK_EQ(lists->links[0].id, 1);
    CHECK_EQ(lists->links[1].value, 20);
    CHECK_EQ(lists->links[2].id, -1);
    CHECK_EQ(lists->links[2].value, 30);
    CHECK_EQ(lists->flagged[0].last, 0);
    CHECK_EQ(lists->flagged[0].kind, 0x7F);
    CHECK_EQ(lists->flagged[1].last, 1);
    CHECK_EQ(lists->flagged[1].kind, 2);
    CHECK(lists->flagged == lists->links + 3);
    CHECK_EQ(lists->words[1], 2);
    CHECK_EQ(lists->words[2], 0);
    CHECK(lists->words == reinterpret_cast<const uint16_t*>(lists->flagged + 2));
    REQUIRE(lists->table[0] != nullptr);
    CHECK_EQ(lists->table[0]->id, 7u);
    CHECK_EQ(lists->table[1]->id, 8u);
    CHECK(lists->table[2] == nullptr);

    // A list that reaches the region's end first.
    Region open(0x20);
    open.ptr(0x00, 0x10);
    link(open, 0x10, 1, 0, 0);
    link(open, 0x18, 2, 0, 0);
    CHECK_EQ(walked(open.desc(root)).c_str(), "UNTERMINATED at 0x10 Link Lists.links");
}

TEST_CASE("pointers to pointers become arrays of pointer-wide slots, three levels deep") {
    Region r = deep_region();
    const sl_schema_target root = root_of(walk_Deep_type);
    Walked walk(r.desc(root));
    REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
    // The structure, its two pointers, three and two more, then the two u32 pairs.
    const size_t d = sizeof(walk_deep);
    CHECK_EQ(walk.out.host_size, d + 7 * pointer + 16);
    CHECK(walk.slots() == (std::vector<size_t>{offsetof(walk_deep, grid), d, d + pointer, d + 2 * pointer,
                                               d + 3 * pointer, d + 5 * pointer}));
    const walk_deep* deep = walk.relocate<walk_deep>();
    CHECK_EQ(deep->n, 2u);
    REQUIRE(deep->grid != nullptr && deep->grid[0] != nullptr && deep->grid[1] != nullptr);
    CHECK_EQ(deep->grid[0][0][0], 1u);
    CHECK_EQ(deep->grid[0][0][1], 2u);
    CHECK_EQ(deep->grid[0][1][0], 3u);
    CHECK_EQ(deep->grid[0][1][1], 4u);
    CHECK(deep->grid[0][2] == nullptr);
    CHECK(deep->grid[1][0] == deep->grid[0][1]);
    CHECK(deep->grid[1][1] == nullptr);
}

TEST_CASE("a little-endian structure reads its members, pointers and scalars in its order") {
    Region r = little_region();
    const sl_schema_target root = root_of(walk_Little_type);
    {
        Walked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.out.host_size, sizeof(walk_little) + 4 + 2 * sizeof(walk_leaf));
        const walk_little* little = walk.relocate<walk_little>();
        CHECK_EQ(little->count, 2);
        CHECK_EQ(little->values[0], 0x1234);
        CHECK_EQ(little->values[1], 0xABCD);
        CHECK_EQ(little->more[0].id, 0x01020304u);
        CHECK_EQ(little->more[0].value, 0x0506);
        CHECK_EQ(little->more[1].id, 9u);
    }
    // An extent with no whole element before the region's end.
    Region empty(0x10);
    empty.le16(0x00, 2);
    empty.le_ptr(0x04, 0x0C);
    empty.le_ptr(0x08, 0x10);
    CHECK_EQ(walked(empty.desc(root)).c_str(), "BAD_EXTENT at 0x10 Leaf -");
}

TEST_CASE("a union's pointers are followed by the case each element chose") {
    Region r = shapes_region();
    const sl_schema_target root = root_of(walk_Shape_type, 2);
    {
        Walked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.out.host_size, 2 * sizeof(walk_shape) + sizeof(walk_leaf) + 6);
        const walk_shape* shapes = walk.relocate<walk_shape>();
        CHECK_EQ(shapes[0].kind, 1);
        REQUIRE(shapes[0].u.circle.center != nullptr);
        CHECK_EQ(shapes[0].u.circle.center->id, 0x42u);
        CHECK_EQ(shapes[0].u.circle.radius, 7u);
        CHECK_EQ(shapes[1].kind, 2);
        CHECK_EQ(shapes[1].u.poly.count, 3u);
        CHECK_EQ(shapes[1].u.poly.points[0], -1);
        CHECK_EQ(shapes[1].u.poly.points[1], 2);
        CHECK_EQ(shapes[1].u.poly.points[2], -3);
    }
    // A slot at a member the chosen case does not read as a pointer.
    r.slots.push_back(0x10);
    CHECK_EQ(walked(r.desc(root)).c_str(), "UNREACHED_SLOT at 0x10 - -");
    r.slots.erase(std::find(r.slots.begin(), r.slots.end(), 0x10u));
    // A value no case names: its pointer is not one.
    r.u8(0x0C, 3);
    CHECK_EQ(walked(r.desc(root)).c_str(), "UNREACHED_SLOT at 0x14 - -");
}

TEST_CASE("an array of ptr fields, a structure inside and an array of strings walk with one shared leaf") {
    Region r = holder_region();
    const sl_schema_target root = root_of(walk_Holder_type);
    {
        Walked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.out.slot_count, size_t{7});
        CHECK_EQ(walk.out.host_size, round_up(sizeof(walk_holder) + 3 * sizeof(walk_leaf), pointer) + 2 * pointer + 5);
        const walk_holder* holder = walk.relocate<walk_holder>();
        REQUIRE(holder->slots[0] != nullptr);
        CHECK(holder->slots[0] == holder->pair.first);
        CHECK_EQ(holder->slots[0]->id, 1u);
        CHECK_EQ(holder->slots[1]->id, 2u);
        CHECK_EQ(holder->pair.second->id, 3u);
        CHECK_EQ(holder->names[0], "zone");
        CHECK_EQ(holder->names[1], "ne");
        CHECK_EQ(holder->tag, 0x99u);
    }
    // The names' array over the pair: one slot reached as two pointers.
    r.be32(0x10, 0x08);
    r.slots.erase(std::find(r.slots.begin(), r.slots.end(), 0x30u));
    r.slots.erase(std::find(r.slots.begin(), r.slots.end(), 0x34u));
    CHECK_EQ(walked(r.desc(root)).c_str(), "OVERLAP at 0x8 ptr -");
}

TEST_CASE("an object found later shortens an extent, and the walk starts again") {
    Region r = extents_region();
    const sl_schema_target root = root_of(walk_Extents_type);
    {
        Walked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        // Two leaves, not three: the string's bytes are the string's.
        const size_t nodes = round_up(sizeof(walk_extents) + 2 * sizeof(walk_leaf) + 8, alignof(walk_node));
        CHECK_EQ(walk.out.host_size, nodes + 3 * sizeof(walk_node));
        const walk_extents* extents = walk.relocate<walk_extents>();
        CHECK_EQ(extents->leaves[0].id, 1u);
        CHECK_EQ(extents->leaves[1].id, 2u);
        CHECK(reinterpret_cast<const uint8_t*>(extents->nodes) == walk.host() + nodes);
        CHECK_EQ(extents->nodes[0].id, 11u);
        CHECK_EQ(extents->nodes[2].id, 13u);
        CHECK(extents->nodes[0].name == nullptr);
        CHECK_EQ(extents->nodes[2].name, "strings");
        CHECK(extents->nodes[2].name == reinterpret_cast<const char*>(extents->leaves + 2));
    }
    // An extent whose last bytes make no whole element and are not zero padding.
    Region rest(0x1C);
    rest.ptr(0x00, 0x08);
    rest.be32(0x08, 1);
    rest.be32(0x10, 2);
    rest.u8(0x1B, 1);
    CHECK_EQ(walked(rest.desc(root)).c_str(), "BAD_EXTENT at 0x8 Leaf -");
    // Zeros there are padding only up to the end's alignment: the region ends before the next 16.
    rest.u8(0x1B, 0);
    CHECK_EQ(walked(rest.desc(root)).c_str(), "BAD_EXTENT at 0x8 Leaf -");
    rest.end_alignment = 8;
    CHECK_EQ(walked(rest.desc(root)).c_str(), "BAD_EXTENT at 0x8 Leaf -");
    rest.end_alignment = 16;
    CHECK_EQ(walked(rest.desc(root)).c_str(), "OK");
}

TEST_CASE("a pointer into an array points to its element in the copy; one between elements is an overlap") {
    Region r = inside_region(0x14);
    const sl_schema_target root = root_of(walk_Inside_type);
    {
        Walked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.out.host_size, round_up(sizeof(walk_inside), alignof(walk_leaf)) + 3 * sizeof(walk_leaf));
        const walk_inside* inside = walk.relocate<walk_inside>();
        CHECK_EQ(inside->count, 3);
        CHECK(inside->middle == inside->all + 1);
        CHECK_EQ(inside->middle->id, 2u);
        CHECK_EQ(inside->all[2].id, 3u);
    }
    Region between = inside_region(0x10);
    CHECK_EQ(walked(between.desc(root)).c_str(), "OVERLAP at 0x10 Leaf -");
}

TEST_CASE("the root may be an extent or a string") {
    Region leaves(0x18);
    leaves.be32(0x08, 5);
    sl_schema_target root = root_of(walk_Leaf_type);
    root.count.kind = SL_SCHEMA_COUNT_EXTENT;
    {
        Walked walk(leaves.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.out.host_size, 3 * sizeof(walk_leaf));
        CHECK_EQ(reinterpret_cast<const walk_leaf*>(walk.host())[1].id, 5u);
    }
    Region text(8);
    text.text(0, "abc");
    sl_schema_target string{};
    string.kind = SL_SCHEMA_TARGET_STRING;
    text.end_alignment = 8;
    Walked walk(text.desc(string));
    REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
    CHECK_EQ(walk.out.host_size, size_t{4});
    CHECK_EQ(walk.out.root, size_t{0});
    CHECK_EQ(reinterpret_cast<const char*>(walk.host()), "abc");
}

TEST_CASE("the coverage check names the slot, pointer or byte it fails at") {
    const sl_schema_target node = root_of(walk_Node_type);
    // A slot no ptr field reaches: the second node's id.
    {
        Region r = node_tree();
        r.slots.push_back(0x14);
        CHECK_EQ(walked(r.desc(node)).c_str(), "UNREACHED_SLOT at 0x14 - -");
    }
    // A pointer no slot lists.
    {
        Region r = node_tree();
        r.slots.erase(r.slots.begin());
        CHECK_EQ(walked(r.desc(node)).c_str(), "UNLISTED_POINTER at 0x4 Node Node.next");
    }
    // A slot listing the pointer the game sets.
    {
        Region r = node_tree();
        r.slots.push_back(0x10);
        CHECK_EQ(walked(r.desc(node)).c_str(), "NULL_SLOT at 0x10 Node Node.owner");
    }
    // A slot listing a ptr field with no target.
    {
        ByteCount byte_count;
        Region r = counts_region(byte_count);
        r.slots.push_back(0x14);
        const sl_schema_target counts = root_of(walk_Counts_type);
        CHECK_EQ(walked(r.desc(counts)).c_str(), "NO_TARGET at 0x14 Counts Counts.raw");
    }
    // A leaf over the second node.
    {
        Region r = node_tree();
        r.be32(0x08, 0x18);
        CHECK_EQ(walked(r.desc(node)).c_str(), "OVERLAP at 0x18 Leaf -");
    }
    // Targets and the root past the region's end, whole or in part.
    {
        Region r(0x14);
        r.ptr(0x08, 0x100);
        CHECK_EQ(walked(r.desc(node)).c_str(), "OUT_OF_RANGE at 0x100 Leaf Node.leaf");
        r.be32(0x08, 0x10);
        CHECK_EQ(walked(r.desc(node)).c_str(), "OUT_OF_RANGE at 0x10 Leaf Node.leaf");
        r.slots.clear();
        CHECK_EQ(walked(r.desc(node, 0x100)).c_str(), "OUT_OF_RANGE at 0x100 Node -");
        CHECK_EQ(walked(r.desc(node, 4)).c_str(), "OUT_OF_RANGE at 0x4 Node -");
    }
    // A gap before an object: zeros pad only up to its alignment, or the region's.
    {
        Region r(0x20);
        r.ptr(0x08, 0x18);
        CHECK_EQ(walked(r.desc(node)).c_str(), "UNCOVERED_BYTE at 0x14 - -");
        r.alignment = 8;
        CHECK_EQ(walked(r.desc(node)).c_str(), "OK");
        r.u8(0x15, 1);
        CHECK_EQ(walked(r.desc(node)).c_str(), "UNCOVERED_BYTE at 0x14 - -");
    }
    // A gap before a structure its schema aligns at 16: zeros pad up to its 16, which its bytes alone would not.
    {
        Region r(0x20);
        r.be32(0x00, 1);
        r.ptr(0x04, 0x10);
        r.u8(0x10, 0xAB);
        r.u8(0x1F, 0xCD);
        const sl_schema_target blocks = root_of(walk_Blocks_type);
        CHECK_EQ(walked(r.desc(blocks)).c_str(), "OK");
        r.u8(0x0C, 1);
        CHECK_EQ(walked(r.desc(blocks)).c_str(), "UNCOVERED_BYTE at 0x8 - -");
    }
    // Bytes after the last object: zeros pad only up to the end's alignment.
    {
        Region r(0x18);
        CHECK_EQ(walked(r.desc(node)).c_str(), "UNCOVERED_BYTE at 0x14 - -");
        r.end_alignment = 8;
        CHECK_EQ(walked(r.desc(node)).c_str(), "OK");
        r.u8(0x17, 1);
        CHECK_EQ(walked(r.desc(node)).c_str(), "UNCOVERED_BYTE at 0x14 - -");
    }
    // Slots out of order, closer than 4 bytes, or past the end.
    {
        Region r = node_tree();
        sl_schema_walk_desc desc = r.desc(node);
        const uint32_t unsorted[] = {0x08, 0x04};
        desc.slots = unsorted;
        desc.slot_count = 2;
        CHECK_EQ(walked(desc).c_str(), "BAD_SLOTS at 0x4 - -");
        const uint32_t close[] = {0x04, 0x06};
        desc.slots = close;
        CHECK_EQ(walked(desc).c_str(), "BAD_SLOTS at 0x6 - -");
        const uint32_t past[] = {0x36};
        desc.slots = past;
        desc.slot_count = 1;
        CHECK_EQ(walked(desc).c_str(), "BAD_SLOTS at 0x36 - -");
    }
}

TEST_CASE("a walk refuses what it cannot follow") {
    Region r = node_tree();
    const sl_schema_target node = root_of(walk_Node_type);
    sl_schema_walk_out out{};
    out.host_size = 1;
    CHECK_EQ(sl_schema_walk(nullptr, &out), SL_SCHEMA_WALK_INVALID_ARGUMENT);
    CHECK_EQ(out.host_size, size_t{0});
    sl_schema_walk_desc desc = r.desc(node);
    CHECK_EQ(sl_schema_walk(&desc, nullptr), SL_SCHEMA_WALK_INVALID_ARGUMENT);
    desc.root_target = nullptr;
    CHECK_EQ(walked(desc).c_str(), "INVALID_ARGUMENT at 0x0 - -");
    desc = r.desc(node);
    desc.console = nullptr;
    CHECK_EQ(walked(desc).c_str(), "INVALID_ARGUMENT at 0x0 - -");
    if constexpr (sizeof(size_t) > 4) {
        desc = r.desc(node);
        desc.console_size = static_cast<size_t>((uint64_t{1} << 32) + 1); // read for nothing: refused first
        CHECK_EQ(walked(desc).c_str(), "INVALID_ARGUMENT at 0x0 - -");
    }
    // A root counted by a member: it has no structure to count by.
    sl_schema_target by = root_of(walk_Node_type);
    by.count.kind = SL_SCHEMA_COUNT_BY;
    CHECK_EQ(walked(r.desc(by)).c_str(), "INVALID_ARGUMENT at 0x0 Node -");
    // A target five levels deep, and a structure target without its type.
    sl_schema_target deep[5] = {};
    for (int i = 0; i < 4; ++i) {
        deep[i].kind = SL_SCHEMA_TARGET_PTR;
        deep[i].count.value = 1;
        deep[i].next = &deep[i + 1];
    }
    deep[4].kind = SL_SCHEMA_TARGET_SCALAR;
    deep[4].count.value = 1;
    CHECK_EQ(walked(r.desc(deep[0])).c_str(), "INVALID_ARGUMENT at 0x0 - -");
    // Four levels walk: three pointers in a chain to a byte.
    Region chain(0x10);
    chain.ptr(0x00, 0x04);
    chain.ptr(0x04, 0x08);
    chain.ptr(0x08, 0x0C);
    chain.u8(0x0C, 0x5A);
    chain.end_alignment = 4;
    {
        Walked walk(chain.desc(deep[1]));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.out.host_size, 3 * pointer + 1);
        uint8_t**** root = walk.relocate<uint8_t***>(); // the root's pointer, to the second
        CHECK(reinterpret_cast<unsigned char*>(*root) == walk.host() + pointer);
        CHECK_EQ(****root, 0x5A);
    }
    sl_schema_target untyped = root_of(walk_Node_type);
    untyped.type = nullptr;
    CHECK_EQ(walked(r.desc(untyped)).c_str(), "INVALID_ARGUMENT at 0x0 - -");
}

namespace {

// A structure written by hand whose visitor reports a pointer past its end.
void raw_from_console(void* host, const void* console) { std::memcpy(host, console, 8); }
int raw_visit(const void*, sl_schema_visit_fn fn, void* user) {
    uint64_t counts[SL_SCHEMA_MAX_LEVELS] = {1};
    static const sl_schema_target leaf = root_of(walk_Leaf_type);
    const sl_schema_ptr p{"Raw.past", 6, 0, SL_SCHEMA_POLICY_OFFSET, SL_SCHEMA_ORDER_BIG, &leaf, counts};
    return fn(user, &p);
}
const sl_schema_type raw_type = {"Raw", 8, 4, 16, 8, raw_from_console, raw_visit};

} // namespace

TEST_CASE("a visitor that reports a pointer outside its structure is refused") {
    Region r(8);
    const sl_schema_target root = root_of(raw_type);
    CHECK_EQ(walked(r.desc(root)).c_str(), "INVALID_ARGUMENT at 0x0 Raw Raw.past");
}

TEST_CASE("a walk that keeps gaps lays the bytes its root does not reach between the same objects, filled") {
    Region r = island_region();
    const sl_schema_target root = root_of(walk_Node_type);
    // sl_schema_walk refuses the region at the first slot the root does not reach: the third node's next.
    CHECK_EQ(walked(r.desc(root)).c_str(), "UNREACHED_SLOT at 0x18 - -");

    GapWalked walk(r.desc(root));
    REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
    // The first node, the third node's 0x14 bytes as they are, the leaf, the 16 bytes, the second node at its
    // alignment, and the region's last 8 bytes, whose zeros a slot lists.
    const size_t n = sizeof(walk_node);
    const size_t leaf = round_up(n + 0x14, alignof(walk_leaf));
    const size_t bytes = leaf + sizeof(walk_leaf);
    const size_t second = round_up(bytes + 0x10, alignof(walk_node));
    CHECK_EQ(walk.out.host_size, second + n + 8);
    CHECK_EQ(walk.out.host_align, alignof(walk_node));
    CHECK_EQ(walk.out.root, size_t{0});
    CHECK_EQ(walk.gaps_text(), gap_line(0x14, 0x14, n) + gap_line(0x30, 0x10, bytes) + gap_line(0x54, 8, second + n));
    CHECK(walk.filled());
    CHECK_EQ(objects_of(walk.out), object_line(0x00, 0x14, 0, n, "Node") +
                                       object_line(0x28, 8, leaf, sizeof(walk_leaf), "Leaf") +
                                       object_line(0x40, 0x14, second, n, "Node"));
    // The gaps' three slots are none of the copy's.
    CHECK(walk.slots() ==
          (std::vector<size_t>{offsetof(walk_node, next), offsetof(walk_node, leaf), second + offsetof(walk_node, next),
                               second + offsetof(walk_node, leaf)}));
    // What is not an object or a gap is padding: zeros.
    for (size_t b = bytes + 0x10; b < second; ++b)
        CHECK_EQ(walk.host()[b], 0);

    const walk_node* a = walk.relocate<walk_node>();
    const walk_node* b = a->next;
    CHECK_EQ(a->id, 1u);
    REQUIRE(b == reinterpret_cast<const walk_node*>(walk.host() + second));
    CHECK_EQ(b->id, 2u);
    CHECK(b->next == a);
    REQUIRE(a->leaf == reinterpret_cast<const walk_leaf*>(walk.host() + leaf));
    CHECK(b->leaf == a->leaf);
    CHECK_EQ(a->leaf->id, 0x77u);
    CHECK_EQ(a->leaf->value, 0x1234);
    CHECK(a->name == nullptr);

    // From the node nothing points at, the whole region is reached but its 16 bytes and its end.
    {
        GapWalked whole(r.desc(root, 0x14));
        REQUIRE_EQ(whole.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(whole.out.root, n);
        CHECK_EQ(whole.gap_count, size_t{2});
        CHECK_EQ(whole.out.slot_count, size_t{6});
    }

    // A slot the root does not reach inside an object it does is refused as in sl_schema_walk, by the object's
    // type: the second node's id, and a word that starts in the 16 bytes and ends in the second node.
    r.slots.push_back(0x40);
    CHECK_EQ(gap_walked(r.desc(root)).c_str(), "UNREACHED_SLOT at 0x40 Node -");
    r.slots.erase(std::find(r.slots.begin(), r.slots.end(), 0x40u));
    r.slots.push_back(0x3E);
    CHECK_EQ(gap_walked(r.desc(root)).c_str(), "UNREACHED_SLOT at 0x3e Node -");
    r.slots.erase(std::find(r.slots.begin(), r.slots.end(), 0x3Eu));
    // One that ends where an object starts lies in the gap.
    r.slots.push_back(0x3C);
    CHECK_EQ(gap_walked(r.desc(root)).c_str(), "OK");
}

TEST_CASE("a walk that keeps gaps finds none where sl_schema_walk lays the region out, and gives its copy") {
    Region regions[] = {node_tree(), lists_region(), deep_region(), holder_region(), shapes_region()};
    const sl_schema_target roots[] = {root_of(walk_Node_type), root_of(walk_Lists_type), root_of(walk_Deep_type),
                                      root_of(walk_Holder_type), root_of(walk_Shape_type, 2)};
    for (size_t i = 0; i < std::size(regions); ++i) {
        const sl_schema_walk_desc desc = regions[i].desc(roots[i]);
        Walked strict(desc);
        GapWalked kept(desc);
        REQUIRE_EQ(strict.result, SL_SCHEMA_WALK_OK);
        REQUIRE_EQ(kept.result, SL_SCHEMA_WALK_OK);
        CHECK(kept.gaps == nullptr);
        CHECK_EQ(kept.gap_count, size_t{0});
        REQUIRE_EQ(kept.out.host_size, strict.out.host_size);
        CHECK_EQ(kept.out.host_align, strict.out.host_align);
        CHECK_EQ(kept.out.root, strict.out.root);
        CHECK(std::memcmp(kept.host(), strict.host(), strict.out.host_size) == 0);
        CHECK(kept.slots() == strict.slots());
        CHECK_EQ(objects_of(kept.out), objects_of(strict.out));
    }

    // Zeros that do not pad up to an alignment are a gap: the tree's last three bytes without its end's alignment.
    Region tree = node_tree();
    tree.end_alignment = 0;
    GapWalked walk(tree.desc(roots[0]));
    REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
    CHECK_EQ(walk.gaps_text(), gap_line(0x35, 3, 2 * sizeof(walk_node) + sizeof(walk_leaf) + 5));
    CHECK_EQ(walk.out.host_size, 2 * sizeof(walk_node) + sizeof(walk_leaf) + 8);
    CHECK(walk.filled());
}

TEST_CASE("a pointer to no elements in a gap points to the gap's same byte, and an extent is refused") {
    // A shape whose polygon has no points, its pointer 4 bytes into 16 the walk does not reach.
    Region r(0x1C);
    r.u8(0x00, 2);
    r.ptr(0x08, 0x10);
    for (size_t i = 0x0C; i < 0x1C; ++i)
        r.u8(i, 0xAB);
    const sl_schema_target root = root_of(walk_Shape_type);
    {
        GapWalked walk(r.desc(root));
        REQUIRE_EQ(walk.result, SL_SCHEMA_WALK_OK);
        CHECK_EQ(walk.gaps_text(), gap_line(0x0C, 0x10, sizeof(walk_shape)));
        CHECK_EQ(walk.out.host_size, sizeof(walk_shape) + 0x10);
        const walk_shape* shape = walk.relocate<walk_shape>();
        CHECK_EQ(shape->u.poly.count, 0u);
        CHECK(reinterpret_cast<const uint8_t*>(shape->u.poly.points) == walk.host() + sizeof(walk_shape) + 4);
    }

    // An extent's end is the next object the walk knows, and a gap may lie before it: such a count is refused.
    ByteCount byte_count;
    Region counts = counts_region(byte_count);
    CHECK_EQ(gap_walked(counts.desc(root_of(walk_Counts_type))).c_str(), "GAP_EXTENT at 0x3c u32 Counts.rest");
    Region extents = extents_region();
    CHECK_EQ(gap_walked(extents.desc(root_of(walk_Extents_type))).c_str(), "GAP_EXTENT at 0x8 Leaf Extents.leaves");
    const sl_schema_target leaves = [] {
        sl_schema_target t = root_of(walk_Leaf_type);
        t.count.kind = SL_SCHEMA_COUNT_EXTENT;
        return t;
    }();
    Region two(0x10);
    CHECK_EQ(gap_walked(two.desc(leaves)).c_str(), "GAP_EXTENT at 0x0 Leaf -");
}

TEST_CASE("a walk that keeps gaps needs where to list them") {
    Region r = island_region();
    const sl_schema_target root = root_of(walk_Node_type);
    const sl_schema_walk_desc desc = r.desc(root);
    sl_schema_walk_out out;
    std::memset(&out, 0xFF, sizeof out);
    sl_schema_walk_gap* gaps = reinterpret_cast<sl_schema_walk_gap*>(&out);
    size_t gap_count = 7;
    CHECK_EQ(sl_schema_walk_gaps(&desc, 0, &out, nullptr, &gap_count), SL_SCHEMA_WALK_INVALID_ARGUMENT);
    CHECK(out.host == nullptr && out.slots == nullptr && out.objects == nullptr && out.host_size == 0);
    CHECK_EQ(gap_count, size_t{0});
    CHECK_EQ(sl_schema_walk_gaps(&desc, 0, &out, &gaps, nullptr), SL_SCHEMA_WALK_INVALID_ARGUMENT);
    CHECK(gaps == nullptr);
    gaps = reinterpret_cast<sl_schema_walk_gap*>(&out);
    gap_count = 7;
    CHECK_EQ(sl_schema_walk_gaps(&desc, 0, nullptr, &gaps, &gap_count), SL_SCHEMA_WALK_INVALID_ARGUMENT);
    CHECK(gaps == nullptr);
    CHECK_EQ(gap_count, size_t{0});
    gaps = reinterpret_cast<sl_schema_walk_gap*>(&out);
    gap_count = 7;
    CHECK_EQ(sl_schema_walk_gaps(nullptr, 0, &out, &gaps, &gap_count), SL_SCHEMA_WALK_INVALID_ARGUMENT);
    CHECK(gaps == nullptr);
    CHECK_EQ(gap_count, size_t{0});
    sl_schema_walk_gaps_free(nullptr, 0);
    sl_schema_walk_gaps_free(nullptr, 3);
}

TEST_CASE("each result has a description") {
    std::set<std::string> seen;
    for (int i = SL_SCHEMA_WALK_OK; i <= SL_SCHEMA_WALK_GAP_EXTENT; ++i) {
        const char* text = sl_schema_walk_result_string(static_cast<sl_schema_walk_result>(i));
        REQUIRE(text != nullptr);
        CHECK(std::strcmp(text, "unknown result") != 0);
        CHECK(seen.insert(text).second);
    }
    // A value past the last result, which a C caller may pass, is schema_walk_c.c's: no value of the enumeration's
    // range is left for one here.
    sl_schema_walk_free(nullptr);
    sl_schema_walk_out zeroed{};
    sl_schema_walk_free(&zeroed);
}

TEST_CASE("each allocation a walk makes may fail, and it fails cleanly") {
    ByteCount byte_count;
    Region counts = counts_region(byte_count);
    const sl_schema_target counts_root = root_of(walk_Counts_type);
    check_out_of_memory(counts.desc(counts_root));
    Region extents = extents_region();
    const sl_schema_target extents_root = root_of(walk_Extents_type);
    check_out_of_memory(extents.desc(extents_root));
    Region holder = holder_region();
    const sl_schema_target holder_root = root_of(walk_Holder_type);
    check_out_of_memory(holder.desc(holder_root));
    Region deep = deep_region();
    const sl_schema_target deep_root = root_of(walk_Deep_type);
    check_out_of_memory(deep.desc(deep_root));
    // A walk that keeps gaps: with three, and with none.
    Region island = island_region();
    const sl_schema_target node_root = root_of(walk_Node_type);
    const size_t three = 3;
    check_out_of_memory(island.desc(node_root), &three);
    const size_t zero = 0;
    check_out_of_memory(holder.desc(holder_root), &zero);
}

TEST_CASE("the visitors and the walk build and run as C") { CHECK_EQ(sl_test_schema_walk_c(), 0); }
