// SPDX-License-Identifier: GPL-3.0-or-later
// The byte ranges of one device buffer the GPU sink shares between retained meshes: those in use, those free, and those
// given back that the GPU may still read, each with the present after which it is free. It only does the bookkeeping;
// the buffer is the sink's. Game thread.
#pragma once

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::render {

class BufferRanges {
  public:
    static constexpr uint32_t none = UINT32_MAX;

    // Empty, holding capacity bytes.
    explicit BufferRanges(uint32_t capacity);

    // A range of size bytes at a multiple of align, the first that fits from offset 0, after taking back the ranges
    // given back with a present number at most completed. none when none fits, or out of memory.
    uint32_t allocate(uint32_t size, uint32_t align, uint64_t completed);
    // Gives back an allocated range, free once a present numbered `after` or later has completed. A range that
    // cannot be recorded for want of memory is never used again, and logged once.
    void release(uint32_t offset, uint32_t size, uint64_t after);

    uint32_t capacity() const { return capacity_; }
    uint32_t used() const { return used_; } // bytes allocated and not given back

  private:
    struct Range {
        uint32_t offset = 0, size = 0;
    };
    struct Given {
        uint32_t offset = 0, size = 0;
        uint64_t after = 0;
    };

    // Adds a range to the free ones, joined with its neighbors. False, the range lost, when out of memory.
    bool free_range(uint32_t offset, uint32_t size);
    // Puts range at index, moving those from index on up one. False when out of memory.
    bool insert(size_t index, Range range);
    void lost();

    Vector<Range> free_;  // sorted by offset; no two touch
    Vector<Given> given_; // not yet free
    uint32_t capacity_ = 0;
    uint32_t used_ = 0;
    bool logged_ = false;
};

} // namespace sonar::render
