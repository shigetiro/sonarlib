// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/buffer_ranges.hpp"

#include <sonar/log.h>
#include <sonar/base/config.h>

namespace sonar::render {

BufferRanges::BufferRanges(uint32_t capacity) : capacity_(capacity) {
    if (capacity && !free_.push_back({0, capacity}))
        lost();
}

uint32_t BufferRanges::allocate(uint32_t size, uint32_t align, uint64_t completed) {
    for (size_t i = 0; i < given_.size();) {
        if (given_[i].after <= completed) {
            if (!free_range(given_[i].offset, given_[i].size))
                lost();
            given_.swap_remove(i);
        } else {
            ++i;
        }
    }
    if (size == 0 || align == 0)
        return none;
    for (size_t i = 0; i < free_.size(); ++i) {
        const Range r = free_[i];
        const uint64_t start = (uint64_t{r.offset} + align - 1) / align * align;
        const uint64_t end = start + size;
        if (end > uint64_t{r.offset} + r.size)
            continue;
        const Range head{r.offset, static_cast<uint32_t>(start - r.offset)};
        const Range tail{static_cast<uint32_t>(end), static_cast<uint32_t>(uint64_t{r.offset} + r.size - end)};
        if (head.size && tail.size) {
            if (!insert(i + 1, tail))
                return none;
            free_[i] = head;
        } else if (head.size) {
            free_[i] = head;
        } else if (tail.size) {
            free_[i] = tail;
        } else {
            free_.erase(i);
        }
        used_ += size;
        return static_cast<uint32_t>(start);
    }
    return none;
}

void BufferRanges::release(uint32_t offset, uint32_t size, uint64_t after) {
    SL_ASSERT(size <= used_);
    used_ -= size;
    if (!given_.push_back({offset, size, after}))
        lost();
}

bool BufferRanges::free_range(uint32_t offset, uint32_t size) {
    size_t i = 0;
    while (i < free_.size() && free_[i].offset < offset)
        ++i;
    const bool joins_before = i > 0 && free_[i - 1].offset + free_[i - 1].size == offset;
    const bool joins_after = i < free_.size() && offset + size == free_[i].offset;
    if (joins_before && joins_after) {
        free_[i - 1].size += size + free_[i].size;
        free_.erase(i);
    } else if (joins_before) {
        free_[i - 1].size += size;
    } else if (joins_after) {
        free_[i].offset = offset;
        free_[i].size += size;
    } else {
        return insert(i, {offset, size});
    }
    return true;
}

bool BufferRanges::insert(size_t index, Range range) {
    if (!free_.push_back(range))
        return false;
    for (size_t i = free_.size() - 1; i > index; --i)
        free_[i] = free_[i - 1];
    free_[index] = range;
    return true;
}

void BufferRanges::lost() {
    if (!logged_)
        SL_WARN("render", "out of memory: a range of a shared mesh buffer is not used again");
    logged_ = true;
}

} // namespace sonar::render
