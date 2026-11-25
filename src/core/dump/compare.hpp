// SPDX-License-Identifier: GPL-3.0-or-later
// Reading state dumps and comparing two of them variable by variable. sl-dump-compare is a thin command line over this;
// the tests call it directly.
#pragma once

#include "dump/symbols.hpp"

#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::dump {

struct ImageView {
    uint64_t address; // link address
    uint64_t size;
    const uint8_t* bytes;
};

struct HeapRecord {
    uint64_t offset; // from the arena's base
    uint64_t size;
    uint64_t used;
    uint64_t high_water;
    char name[record_name_size + 1];
};

struct ArenaView {
    uint64_t base; // run-time address
    uint64_t size;
    uint64_t stored; // bytes kept; the rest all equal tail
    uint8_t tail;
    uint32_t kind;
    char name[record_name_size + 1];
    uint32_t heap_count;
    const uint8_t* heaps;
    const uint8_t* bytes;

    HeapRecord heap(uint32_t index) const;
};

// A game thread's stack: its range without its bytes.
struct StackView {
    uint64_t low;    // the lowest address, as the host gave it (run-time)
    uint64_t anchor; // above every frame of the thread's game code (run-time)
    uint32_t id;     // os's thread id
    char name[record_name_size + 1];
};

// A dump's contents, pointing into the bytes it was read from, which must outlive it.
struct DumpView {
    uint64_t tick = 0;
    uint64_t load_bias = 0;
    uint64_t image_start = 0;
    uint64_t image_end = 0;
    uint32_t flags = 0;
    uint8_t pointer_size = 0;
    uint8_t build_id[max_build_id] = {};
    uint32_t build_id_size = 0;
    Vector<ImageView> images;
    Vector<ArenaView> arenas;
    Vector<StackView> stacks;

    // The bytes of the image at a link address, or null outside the dump's writable ranges.
    const uint8_t* image_bytes(uint64_t address, uint64_t size) const;
};

bool read_dump(const uint8_t* data, size_t size, DumpView& out, Error& error);
// Whether a dump comes from the build the symbols describe: the same build ID when both have one, and the same
// image layout.
bool check_symbols(const DumpView& dump, const SymbolTable& symbols, Error& error);

struct CompareOptions {
    const char* const* ignore = nullptr; // patterns of variables to skip, as SymbolFilter's
    uint32_t ignore_count = 0;
    bool arenas = true;
};

enum class DifferenceKind : uint8_t {
    bytes,  // the contents differ
    size,   // the variable or arena has another size
    only_a, // the variable is only in dump A's build
    only_b,
    layout, // an arena's heaps are laid out differently
};

struct Difference {
    DifferenceKind kind;
    String name;     // the variable, or "arena 'main'", or "arena 'main' heap 'game'"
    String file;     // a file-local variable's source file
    uint64_t offset; // the first differing byte, from the variable's start
    uint64_t size;   // the variable's size in dump A
    uint64_t count;  // bytes that differ
    String value_a;  // the bytes around the first difference, and what they read as
    String value_b;
};

struct CompareReport {
    Vector<Difference> differences; // variables in dump A's address order, then arenas
    uint64_t variables = 0;
    uint64_t variables_differing = 0;
    uint32_t arenas = 0;
    uint32_t arenas_differing = 0;
    uint64_t tick_a = 0;
    uint64_t tick_b = 0;
    bool same_build = false;
};

// Compares dump A, read with symbols A, to dump B, read with symbols B (the same table when both dumps come from
// one build). Pointers compare by what they point to: the same variable and offset, the same place in the image,
// the same arena and offset, or the same game thread's stack. Into a stack they compare by thread and offset below
// the anchor within one build, and by thread alone across two, as a frame's layout is the compiler's. A pointer
// into the image, an arena or a stack on one side only differs, except equal bits from two processes (two load
// biases) when the other dump holds that place at another address: those are data that looks like a pointer. Any
// other word compares by value. False only for dumps that cannot be compared, such as a pointer size mismatch.
bool compare_dumps(const DumpView& a, const SymbolTable& symbols_a, const DumpView& b, const SymbolTable& symbols_b,
                   const CompareOptions& options, CompareReport& report, Error& error);

// The report as text: the first difference with its values, the differing variables (at most max_listed), then a
// summary line.
[[nodiscard]] bool format_report(const CompareReport& report, uint32_t max_listed, String& out);

} // namespace sonar::dump
