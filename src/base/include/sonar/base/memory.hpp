// Typed allocation through sl_mem, shared by the containers, and the containers' failure policy.
//
// Failure policy. Containers never throw, never abort and never call new or malloc. Every operation that may
// allocate, or that can fail because a fixed capacity is full, is [[nodiscard]] and reports failure as false, a
// null pointer or a zero id, leaving the container exactly as it was. Library code sizes its containers when
// objects are created (reserve, init), so growth during a frame is never needed (architecture.md, Memory).
#pragma once

#include <sonar/base/alloc.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>

namespace sonar {

// Uninitialized storage for `count` objects of T, or nullptr on overflow or when the allocator fails. Any thread.
template <class T>
T* mem_alloc_array(size_t count) {
    if (count == 0 || count > SIZE_MAX / sizeof(T))
        return nullptr;
    return static_cast<T*>(sl_mem_alloc(count * sizeof(T), alignof(T)));
}

// Frees storage from mem_alloc_array with the same count. The objects must already be destroyed. Any thread.
template <class T>
void mem_free_array(T* ptr, size_t count) {
    if (ptr)
        sl_mem_free(ptr, count * sizeof(T), alignof(T));
}

// Moves `count` objects from `from` into uninitialized `to` and destroys the originals. The ranges don't overlap.
template <class T>
void relocate(T* to, T* from, size_t count) {
    if constexpr (std::is_trivially_copyable_v<T>) {
        if (count)
            std::memcpy(static_cast<void*>(to), static_cast<const void*>(from), count * sizeof(T));
    } else {
        for (size_t i = 0; i < count; ++i) {
            ::new (static_cast<void*>(to + i)) T(std::move(from[i]));
            from[i].~T();
        }
    }
}

} // namespace sonar
