// SPDX-License-Identifier: GPL-3.0-or-later
// Objects addressed by generational ids, the storage behind the public C handles.
//
// An id packs a 20-bit slot index (bits 0-19) and a 12-bit generation (bits 20-31). Generations run 1 to 4095 and
// never 0, so no id the pool hands out is 0, and the zero handle is always invalid. Destroying an object advances
// its slot's generation, so every id issued for the old object becomes stale and get() returns nullptr for it.
//
// Generation wrap. After 4095 the generation returns to 1, skipping 0. A stale id is therefore only guaranteed
// to be detected until its slot has been reused 4095 more times; at exactly that point it names the slot's
// current object again. Freed slots are reused first-in first-out, so a slot comes back only after every slot
// freed before it, which spreads reuse over the whole pool. Retiring a slot when its generation wraps was
// rejected: a pool that churns tens of thousands of objects a second, such as particles, would use up its 2^20
// slots within a day.
//
// Storage is pages of PageSize slots, allocated as the pool grows and kept until it is destroyed, so an object
// never moves: pointers from get() stay valid until that object is destroyed. Fallible operations follow the
// failure policy in memory.hpp. Not thread-safe: one thread at a time per pool.
#pragma once

#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <concepts>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

#if defined(SL_COMPILER_MSVC)
#pragma warning(push)
#pragma warning(disable : 4324) // structure was padded due to alignment specifier: Slot follows T's alignment
#endif

namespace sonar {

inline constexpr uint32_t handle_index_bits = 20;
inline constexpr uint32_t handle_generation_bits = 12;
inline constexpr uint32_t handle_max_slots = 1u << handle_index_bits;
inline constexpr uint32_t handle_index_mask = handle_max_slots - 1;
inline constexpr uint32_t handle_max_generation = (1u << handle_generation_bits) - 1;

constexpr uint32_t handle_index(uint32_t id) { return id & handle_index_mask; }
constexpr uint32_t handle_generation(uint32_t id) { return id >> handle_index_bits; }
constexpr uint32_t handle_make_id(uint32_t index, uint32_t generation) {
    return (generation << handle_index_bits) | index;
}
// The generation that follows `generation`: 1 after 4095, never 0.
constexpr uint32_t handle_next_generation(uint32_t generation) {
    return generation == handle_max_generation ? 1 : generation + 1;
}

// A public C handle: `typedef struct { uint32_t id; } sl_mesh;`.
template <class H>
concept CHandle = std::is_standard_layout_v<H> && std::is_trivially_copyable_v<H> && sizeof(H) == sizeof(uint32_t) &&
                  std::same_as<decltype(H::id), uint32_t>;

// Wraps an id into a C handle, and back.
template <CHandle H>
constexpr H to_handle(uint32_t id) {
    H handle{};
    handle.id = id;
    return handle;
}
template <CHandle H>
constexpr uint32_t handle_id(H handle) {
    return handle.id;
}

template <class T, uint32_t PageSize = 256>
class HandlePool {
    static_assert(PageSize > 0 && (PageSize & (PageSize - 1)) == 0 && PageSize <= handle_max_slots,
                  "PageSize must be a power of two no larger than handle_max_slots");

  public:
    // At most `max_slots` objects live at once, clamped to handle_max_slots (2^20).
    explicit HandlePool(uint32_t max_slots = handle_max_slots)
        : max_slots_(max_slots < handle_max_slots ? max_slots : handle_max_slots) {}
    ~HandlePool() { reset(); }

    HandlePool(HandlePool&& other) noexcept { take(other); }
    HandlePool& operator=(HandlePool&& other) noexcept {
        if (this != &other) {
            reset();
            take(other);
        }
        return *this;
    }
    HandlePool(const HandlePool&) = delete;
    HandlePool& operator=(const HandlePool&) = delete;

    // Builds an object from `args` and returns its id, or 0 when the pool is full or out of memory.
    template <class... Args>
    [[nodiscard]] uint32_t create(Args&&... args) {
        uint32_t index;
        if (free_head_ != none) {
            index = free_head_;
            free_head_ = slot(index).next_free;
            if (free_head_ == none)
                free_tail_ = none;
        } else {
            if (slot_count_ == max_slots_)
                return 0;
            if (slot_count_ % PageSize == 0 && !add_page())
                return 0;
            index = slot_count_++;
            slot(index).generation = 1;
        }
        Slot& s = slot(index);
        ::new (static_cast<void*>(s.storage)) T(std::forward<Args>(args)...);
        s.live = true;
        ++live_count_;
        return handle_make_id(index, s.generation);
    }

    // The object `id` names, or nullptr when the id is 0 or stale.
    T* get(uint32_t id) {
        Slot* s = find(id);
        return s ? object(*s) : nullptr;
    }
    const T* get(uint32_t id) const { return const_cast<HandlePool*>(this)->get(id); }
    bool valid(uint32_t id) const { return const_cast<HandlePool*>(this)->find(id) != nullptr; }

    // Destroys the object and makes `id` stale. Returns false, changing nothing, when `id` is already invalid.
    bool destroy(uint32_t id) {
        Slot* s = find(id);
        if (!s)
            return false;
        release(*s, handle_index(id));
        return true;
    }

    template <CHandle H>
    T* get(H handle) {
        return get(handle.id);
    }
    template <CHandle H>
    const T* get(H handle) const {
        return get(handle.id);
    }
    template <CHandle H>
    bool valid(H handle) const {
        return valid(handle.id);
    }
    template <CHandle H>
    bool destroy(H handle) {
        return destroy(handle.id);
    }

    // Calls fn(id, object) for every live object, in slot order. fn must not create or destroy.
    template <class Fn>
    void for_each(Fn&& fn) {
        for (uint32_t i = 0; i < slot_count_; ++i)
            if (Slot& s = slot(i); s.live)
                fn(handle_make_id(i, s.generation), *object(s));
    }
    template <class Fn>
    void for_each(Fn&& fn) const {
        for (uint32_t i = 0; i < slot_count_; ++i)
            if (const Slot& s = slot(i); s.live)
                fn(handle_make_id(i, s.generation), *object(s));
    }

    // Destroys every object, making every id stale. Keeps the pages.
    void clear() {
        for (uint32_t i = 0; i < slot_count_; ++i)
            if (Slot& s = slot(i); s.live)
                release(s, i);
    }

    uint32_t size() const { return live_count_; }
    bool empty() const { return live_count_ == 0; }
    // Slots ever used: the high-water mark of live objects.
    uint32_t slot_count() const { return slot_count_; }
    uint32_t max_slots() const { return max_slots_; }

  private:
    static constexpr uint32_t none = UINT32_MAX;

    struct Slot {
        alignas(T) unsigned char storage[sizeof(T)];
        uint32_t generation;
        uint32_t next_free;
        bool live;
    };

    static T* object(Slot& s) { return std::launder(reinterpret_cast<T*>(s.storage)); }
    static const T* object(const Slot& s) { return std::launder(reinterpret_cast<const T*>(s.storage)); }

    Slot& slot(uint32_t index) { return pages_[index / PageSize][index % PageSize]; }
    const Slot& slot(uint32_t index) const { return pages_[index / PageSize][index % PageSize]; }

    Slot* find(uint32_t id) {
        const uint32_t index = handle_index(id);
        if (id == 0 || index >= slot_count_)
            return nullptr;
        Slot& s = slot(index);
        return s.live && s.generation == handle_generation(id) ? &s : nullptr;
    }

    bool add_page() {
        if (!pages_.reserve(pages_.size() + 1))
            return false;
        Slot* page = mem_alloc_array<Slot>(PageSize);
        if (!page)
            return false;
        (void)pages_.push_back(page); // cannot fail after the reserve
        return true;
    }

    // Destroys the object, advances the generation and appends the slot to the free list.
    void release(Slot& s, uint32_t index) {
        object(s)->~T();
        s.live = false;
        s.generation = handle_next_generation(s.generation);
        s.next_free = none;
        if (free_tail_ == none)
            free_head_ = index;
        else
            slot(free_tail_).next_free = index;
        free_tail_ = index;
        --live_count_;
    }

    void reset() {
        clear();
        for (Slot* page : pages_)
            mem_free_array(page, PageSize);
        pages_.reset();
        slot_count_ = 0;
        free_head_ = free_tail_ = none;
    }

    void take(HandlePool& other) {
        pages_ = std::move(other.pages_);
        slot_count_ = std::exchange(other.slot_count_, 0);
        live_count_ = std::exchange(other.live_count_, 0);
        free_head_ = std::exchange(other.free_head_, none);
        free_tail_ = std::exchange(other.free_tail_, none);
        max_slots_ = other.max_slots_;
    }

    Vector<Slot*> pages_;
    uint32_t slot_count_ = 0;
    uint32_t live_count_ = 0;
    uint32_t free_head_ = none;
    uint32_t free_tail_ = none;
    uint32_t max_slots_ = handle_max_slots;
};

} // namespace sonar

#if defined(SL_COMPILER_MSVC)
#pragma warning(pop)
#endif
