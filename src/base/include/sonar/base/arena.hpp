// SPDX-License-Identifier: GPL-3.0-or-later
// A linear (bump) arena: allocation advances an offset through one block, and memory comes back only all at once
// (reset) or back to a mark (reset_to). For scratch memory with a clear lifetime, such as one tick's or one load's
// temporaries; allocating from it never touches the heap. Not related to the game arenas of os.
//
// The block is either the caller's buffer, which the arena never frees, or one block from sl_mem, allocated by
// init and freed by release or the destructor. Not thread-safe: one thread at a time per arena.
#pragma once

#include <sonar/base/alloc.h>
#include <sonar/base/config.h>

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace sonar {

class LinearArena {
  public:
    // A position to return to with reset_to.
    struct Mark {
        size_t offset;
    };

    // Alignment of a block the arena allocates itself: a cache line.
    static constexpr size_t block_align = 64;

    LinearArena() = default;
    // Uses `size` bytes at `buffer`, which must outlive the arena.
    LinearArena(void* buffer, size_t size) { init(buffer, size); }
    ~LinearArena() { release(); }

    LinearArena(LinearArena&& other) noexcept { take(other); }
    LinearArena& operator=(LinearArena&& other) noexcept {
        if (this != &other) {
            release();
            take(other);
        }
        return *this;
    }
    LinearArena(const LinearArena&) = delete;
    LinearArena& operator=(const LinearArena&) = delete;

    // Allocates one block of `capacity` bytes from sl_mem, replacing any previous block. On failure the arena
    // keeps its previous block.
    [[nodiscard]] bool init(size_t capacity) {
        void* block = capacity ? sl_mem_alloc(capacity, block_align) : nullptr;
        if (!block)
            return false;
        release();
        base_ = static_cast<unsigned char*>(block);
        capacity_ = capacity;
        owned_ = true;
        return true;
    }
    // Switches to the caller's buffer, replacing any previous block.
    void init(void* buffer, size_t size) {
        release();
        base_ = static_cast<unsigned char*>(buffer);
        capacity_ = buffer ? size : 0;
    }

    // Frees the block if the arena allocated it; the arena is then empty with no capacity.
    void release() {
        if (owned_)
            sl_mem_free(base_, capacity_, block_align);
        base_ = nullptr;
        capacity_ = used_ = high_water_ = 0;
        owned_ = false;
    }

    // `size` bytes aligned to `align` (a power of two), or nullptr when they don't fit, leaving the arena as it was.
    [[nodiscard]] void* alloc(size_t size, size_t align = alignof(std::max_align_t)) {
        SL_ASSERT(align != 0 && (align & (align - 1)) == 0);
        if (!base_)
            return nullptr;
        const uintptr_t at = reinterpret_cast<uintptr_t>(base_) + used_;
        const size_t padding = static_cast<size_t>((~at + 1) & (align - 1));
        const size_t remaining = capacity_ - used_;
        if (padding > remaining || size > remaining - padding)
            return nullptr;
        void* ptr = base_ + used_ + padding;
        used_ += padding + size;
        if (used_ > high_water_)
            high_water_ = used_;
        return ptr;
    }

    // One T built from `args`. The arena never runs destructors, so T must not need one.
    template <class T, class... Args>
    [[nodiscard]] T* create(Args&&... args) {
        static_assert(std::is_trivially_destructible_v<T>, "arena objects are never destroyed");
        void* ptr = alloc(sizeof(T), alignof(T));
        return ptr ? ::new (ptr) T(std::forward<Args>(args)...) : nullptr;
    }
    // `count` value-initialized Ts (zeroed, for plain types), or nullptr when they don't fit or count is 0.
    template <class T>
    [[nodiscard]] T* create_array(size_t count) {
        static_assert(std::is_trivially_destructible_v<T>, "arena objects are never destroyed");
        if (count == 0 || count > SIZE_MAX / sizeof(T))
            return nullptr;
        void* ptr = alloc(count * sizeof(T), alignof(T));
        if (!ptr)
            return nullptr;
        T* items = static_cast<T*>(ptr);
        for (size_t i = 0; i < count; ++i)
            ::new (static_cast<void*>(items + i)) T();
        return items;
    }

    Mark mark() const { return {used_}; }
    // Frees everything allocated after `mark` was taken. Marks taken after it become invalid.
    void reset_to(Mark mark) {
        SL_ASSERT(mark.offset <= used_);
        if (mark.offset <= used_)
            used_ = mark.offset;
    }
    // Frees everything. The high-water mark is kept.
    void reset() { used_ = 0; }

    size_t used() const { return used_; }
    size_t capacity() const { return capacity_; }
    size_t remaining() const { return capacity_ - used_; }
    // The most bytes in use at once since the block was set, including alignment padding.
    size_t high_water() const { return high_water_; }
    void reset_high_water() { high_water_ = used_; }

  private:
    void take(LinearArena& other) {
        base_ = std::exchange(other.base_, nullptr);
        capacity_ = std::exchange(other.capacity_, 0);
        used_ = std::exchange(other.used_, 0);
        high_water_ = std::exchange(other.high_water_, 0);
        owned_ = std::exchange(other.owned_, false);
    }

    unsigned char* base_ = nullptr;
    size_t capacity_ = 0;
    size_t used_ = 0;
    size_t high_water_ = 0;
    bool owned_ = false;
};

} // namespace sonar
