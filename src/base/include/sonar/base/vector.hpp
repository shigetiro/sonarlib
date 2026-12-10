// SPDX-License-Identifier: GPL-3.0-or-later
// A growable array that allocates through sl_mem. Move-only; copies are explicit (assign) because they allocate.
// Fallible operations follow the failure policy in memory.hpp. Not thread-safe: one thread at a time per vector.
#pragma once

#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>

#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace sonar {

template <class T>
class Vector {
  public:
    Vector() = default;
    ~Vector() { reset(); }

    Vector(Vector&& other) noexcept : data_(other.data_), size_(other.size_), capacity_(other.capacity_) {
        other.data_ = nullptr;
        other.size_ = other.capacity_ = 0;
    }
    Vector& operator=(Vector&& other) noexcept {
        if (this != &other) {
            reset();
            data_ = std::exchange(other.data_, nullptr);
            size_ = std::exchange(other.size_, 0);
            capacity_ = std::exchange(other.capacity_, 0);
        }
        return *this;
    }
    Vector(const Vector&) = delete;
    Vector& operator=(const Vector&) = delete;

    size_t size() const { return size_; }
    size_t capacity() const { return capacity_; }
    bool empty() const { return size_ == 0; }
    T* data() { return data_; }
    const T* data() const { return data_; }
    T* begin() { return data_; }
    T* end() { return data_ + size_; }
    const T* begin() const { return data_; }
    const T* end() const { return data_ + size_; }

    T& operator[](size_t i) {
        SL_ASSERT(i < size_);
        return data_[i];
    }
    const T& operator[](size_t i) const {
        SL_ASSERT(i < size_);
        return data_[i];
    }
    T& front() { return (*this)[0]; }
    const T& front() const { return (*this)[0]; }
    T& back() { return (*this)[size_ - 1]; }
    const T& back() const { return (*this)[size_ - 1]; }

    // Makes room for `capacity` elements without reallocating. Never shrinks.
    [[nodiscard]] bool reserve(size_t capacity) { return capacity <= capacity_ || reallocate(capacity); }

    // Appends an element built from `args`, which may refer to an element of this vector. Returns it, or nullptr.
    template <class... Args>
    [[nodiscard]] T* emplace_back(Args&&... args) {
        if (size_ < capacity_)
            return ::new (static_cast<void*>(data_ + size_++)) T(std::forward<Args>(args)...);
        // Build the new element in the new block before moving the old ones, while `args` are still valid.
        const size_t capacity = grown_capacity(size_ + 1);
        T* block = capacity ? mem_alloc_array<T>(capacity) : nullptr;
        if (!block)
            return nullptr;
        T* element = ::new (static_cast<void*>(block + size_)) T(std::forward<Args>(args)...);
        adopt(block, capacity);
        ++size_;
        return element;
    }
    [[nodiscard]] bool push_back(const T& value) { return emplace_back(value) != nullptr; }
    [[nodiscard]] bool push_back(T&& value) { return emplace_back(std::move(value)) != nullptr; }

    void pop_back() {
        SL_ASSERT(size_ > 0);
        data_[--size_].~T();
    }

    // Grows with value-initialized elements, or shrinks by destroying the tail.
    [[nodiscard]] bool resize(size_t size) {
        if (size > capacity_ && !reallocate(grown_capacity(size)))
            return false;
        // The new tail is counted apart from size_, which a store of a byte element may alias: counted in size_, the
        // loop would store and reload it at each element, where this one fills the tail in one pass.
        if (size > size_) {
            for (T *p = data_ + size_, *end = data_ + size; p != end; ++p)
                ::new (static_cast<void*>(p)) T();
            size_ = size;
        }
        truncate(size);
        return true;
    }
    // Grows storage without value-initializing new elements (for scratch buffers overwritten immediately).
    [[nodiscard]] bool resize_uninitialized(size_t size) {
        static_assert(std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>,
                      "resize_uninitialized requires trivial element type");
        if (size > capacity_ && !reallocate(grown_capacity(size)))
            return false;
        size_ = size;
        return true;
    }
    // Grows with copies of `value`, which may be an element of this vector, or shrinks by destroying the tail.
    [[nodiscard]] bool resize(size_t size, const T& value) {
        if (size > capacity_) {
            Vector grown;
            if (!grown.reallocate(grown_capacity(size)))
                return false;
            for (size_t i = size_; i < size; ++i)
                ::new (static_cast<void*>(grown.data_ + i)) T(value);
            relocate(grown.data_, data_, size_);
            grown.size_ = size;
            size_ = 0;
            *this = std::move(grown);
            return true;
        }
        if (size > size_) {
            for (T *p = data_ + size_, *end = data_ + size; p != end; ++p)
                ::new (static_cast<void*>(p)) T(value);
            size_ = size;
        }
        truncate(size);
        return true;
    }

    // Replaces the contents with copies of `count` elements, which may lie inside this vector.
    [[nodiscard]] bool assign(const T* items, size_t count) {
        Vector copy;
        if (!copy.reserve(count))
            return false;
        for (size_t i = 0; i < count; ++i)
            ::new (static_cast<void*>(copy.data_ + i)) T(items[i]);
        copy.size_ = count;
        *this = std::move(copy);
        return true;
    }

    // Removes element `index`, keeping the order of the rest.
    void erase(size_t index) {
        SL_ASSERT(index < size_);
        for (size_t i = index + 1; i < size_; ++i)
            data_[i - 1] = std::move(data_[i]);
        pop_back();
    }
    // Removes element `index` by moving the last element into its place: constant time, order not kept.
    void swap_remove(size_t index) {
        SL_ASSERT(index < size_);
        if (index != size_ - 1)
            data_[index] = std::move(data_[size_ - 1]);
        pop_back();
    }

    // Destroys every element and keeps the capacity.
    void clear() { truncate(0); }
    // Destroys every element and frees the storage.
    void reset() {
        clear();
        mem_free_array(data_, capacity_);
        data_ = nullptr;
        capacity_ = 0;
    }

    void swap(Vector& other) noexcept {
        std::swap(data_, other.data_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
    }

  private:
    // A function, not a constant, so Vector<T> can be declared while T is still incomplete.
    static constexpr size_t max_capacity() { return SIZE_MAX / sizeof(T); }

    // Doubling, at least 4, at least `needed`; 0 when `needed` cannot be represented.
    size_t grown_capacity(size_t needed) const {
        if (needed > max_capacity())
            return 0;
        size_t capacity = capacity_ > max_capacity() / 2 ? max_capacity() : capacity_ * 2;
        if (capacity < 4)
            capacity = 4;
        return capacity < needed ? needed : capacity;
    }

    bool reallocate(size_t capacity) {
        T* block = mem_alloc_array<T>(capacity);
        if (!block)
            return false;
        adopt(block, capacity);
        return true;
    }

    // Moves the elements into `block` and frees the old storage.
    void adopt(T* block, size_t capacity) {
        relocate(block, data_, size_);
        mem_free_array(data_, capacity_);
        data_ = block;
        capacity_ = capacity;
    }

    void truncate(size_t size) {
        while (size_ > size)
            data_[--size_].~T();
    }

    T* data_ = nullptr;
    size_t size_ = 0;
    size_t capacity_ = 0;
};

} // namespace sonar
