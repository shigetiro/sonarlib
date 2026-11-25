// SPDX-License-Identifier: GPL-3.0-or-later
// What a state dump reads from the arenas: each live arena and the heaps registered in it, read under the arenas' lock
// so none is destroyed or moved meanwhile.
#pragma once

#include <sonar/mem.h>

#include <cstddef>
#include <cstdint>

namespace sonar::mem {

struct ArenaView {
    const unsigned char* base;
    size_t size;
    sl_mem_arena_kind kind;
    const char* name;
};

struct HeapView {
    size_t offset; // from the arena's base
    size_t size;
    size_t used;
    size_t high_water;
    const char* name;
};

// For each live arena in slot order: arena(), then heap() for each heap registered in it, then end(). A false
// return stops the visit.
class ArenaVisitor {
  public:
    virtual bool arena(const ArenaView& arena) = 0;
    virtual bool heap(const HeapView& heap) = 0;
    virtual bool end() = 0;

  protected:
    ~ArenaVisitor() = default;
};

// Calls the visitor with the arenas' lock held: it must not call sl_mem_arena_* or sl_mem_heap_*. Returns false when
// the visitor stopped.
// Any thread.
bool visit_arenas(ArenaVisitor& visitor);

} // namespace sonar::mem
