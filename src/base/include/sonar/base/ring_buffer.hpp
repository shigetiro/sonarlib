// SPDX-License-Identifier: GPL-3.0-or-later
// First-in first-out queues of fixed capacity. Storage is allocated once, by init, and never grows, so pushing and
// popping never allocate. Fallible operations follow the failure policy in memory.hpp: a push to a full queue
// returns false and changes nothing.
//
//   RingBuffer<T>  one thread at a time.
//   SpscRing<T>    lock-free, one producer thread and one consumer thread: input from the main thread to the game
//                  thread, audio between the game, audio-frame and device threads.
#pragma once

#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>
#include <utility>

#if defined(SL_COMPILER_MSVC)
#pragma warning(push)
#pragma warning(disable : 4324) // structure was padded due to alignment specifier: SpscRing pads on purpose
#endif

namespace sonar {

template <class T>
class RingBuffer {
  public:
    RingBuffer() = default;
    ~RingBuffer() { reset(); }
    RingBuffer(RingBuffer&& other) noexcept { take(other); }
    RingBuffer& operator=(RingBuffer&& other) noexcept {
        if (this != &other) {
            reset();
            take(other);
        }
        return *this;
    }
    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;

    // Allocates room for `capacity` elements, any count above 0. Discards existing contents. On failure the queue
    // keeps its old storage and contents.
    [[nodiscard]] bool init(size_t capacity) {
        T* block = mem_alloc_array<T>(capacity);
        if (!block)
            return false;
        reset();
        slots_ = block;
        capacity_ = capacity;
        return true;
    }

    // Appends an element built from `args` at the back. Returns it, or nullptr when full.
    template <class... Args>
    [[nodiscard]] T* emplace(Args&&... args) {
        if (size_ == capacity_)
            return nullptr;
        T* element = ::new (static_cast<void*>(slots_ + wrap(head_ + size_))) T(std::forward<Args>(args)...);
        ++size_;
        return element;
    }
    [[nodiscard]] bool push(const T& value) { return emplace(value) != nullptr; }
    [[nodiscard]] bool push(T&& value) { return emplace(std::move(value)) != nullptr; }

    // Moves the front element into `out` and removes it. Returns false when empty.
    [[nodiscard]] bool pop(T& out) {
        if (size_ == 0)
            return false;
        out = std::move(slots_[head_]);
        pop();
        return true;
    }
    // Removes the front element.
    void pop() {
        SL_ASSERT(size_ > 0);
        slots_[head_].~T();
        head_ = wrap(head_ + 1);
        --size_;
    }

    T& front() { return (*this)[0]; }
    const T& front() const { return (*this)[0]; }
    T& back() { return (*this)[size_ - 1]; }
    const T& back() const { return (*this)[size_ - 1]; }
    // Element `i` counting from the front.
    T& operator[](size_t i) {
        SL_ASSERT(i < size_);
        return slots_[wrap(head_ + i)];
    }
    const T& operator[](size_t i) const {
        SL_ASSERT(i < size_);
        return slots_[wrap(head_ + i)];
    }

    size_t size() const { return size_; }
    size_t capacity() const { return capacity_; }
    bool empty() const { return size_ == 0; }
    bool full() const { return size_ == capacity_; }

    // Destroys every element and keeps the storage.
    void clear() {
        while (size_ > 0)
            pop();
        head_ = 0;
    }

  private:
    // Indices handed to wrap are below 2 * capacity, so one subtraction replaces a division.
    size_t wrap(size_t i) const { return i >= capacity_ ? i - capacity_ : i; }

    void reset() {
        clear();
        mem_free_array(slots_, capacity_);
        slots_ = nullptr;
        capacity_ = 0;
    }

    void take(RingBuffer& other) {
        slots_ = std::exchange(other.slots_, nullptr);
        capacity_ = std::exchange(other.capacity_, 0);
        head_ = std::exchange(other.head_, 0);
        size_ = std::exchange(other.size_, 0);
    }

    T* slots_ = nullptr;
    size_t capacity_ = 0;
    size_t head_ = 0;
    size_t size_ = 0;
};

// Lock-free single-producer single-consumer queue. The producer's release store of the write position publishes
// the element it built; the consumer's acquire load sees it. Symmetrically, the consumer's release store of the
// read position hands the slot back. Each side keeps a private copy of the other side's position and reloads it
// only when the queue looks full (or empty), so the shared cache lines are touched rarely.
template <class T>
class SpscRing {
  public:
    static_assert(std::atomic<size_t>::is_always_lock_free);

    SpscRing() = default;
    // Not thread-safe: no producer or consumer may be running.
    ~SpscRing() {
        while (try_pop_discard()) {}
        mem_free_array(slots_, capacity_);
    }
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;

    // Allocates room for `capacity` elements, rounded up to a power of two. Call once, before the producer and
    // consumer threads start. Returns false when out of memory or when already initialized.
    [[nodiscard]] bool init(size_t capacity) {
        if (slots_ || capacity == 0 || capacity > (SIZE_MAX / 2) / sizeof(T))
            return false;
        size_t rounded = 1;
        while (rounded < capacity)
            rounded *= 2;
        slots_ = mem_alloc_array<T>(rounded);
        if (!slots_)
            return false;
        capacity_ = rounded;
        mask_ = rounded - 1;
        return true;
    }

    // Producer thread. Builds an element from `args` at the back. Returns false when full.
    template <class... Args>
    [[nodiscard]] bool try_emplace(Args&&... args) {
        const size_t write = write_.load(std::memory_order_relaxed);
        if (write - producer_read_ >= capacity_) {
            producer_read_ = read_.load(std::memory_order_acquire);
            if (write - producer_read_ >= capacity_)
                return false;
        }
        ::new (static_cast<void*>(slots_ + (write & mask_))) T(std::forward<Args>(args)...);
        write_.store(write + 1, std::memory_order_release);
        return true;
    }
    // Producer thread.
    [[nodiscard]] bool try_push(const T& value) { return try_emplace(value); }
    [[nodiscard]] bool try_push(T&& value) { return try_emplace(std::move(value)); }

    // Consumer thread. The front element, or nullptr when empty; it stays valid until pop.
    T* front() {
        const size_t read = read_.load(std::memory_order_relaxed);
        if (read == consumer_write_) {
            consumer_write_ = write_.load(std::memory_order_acquire);
            if (read == consumer_write_)
                return nullptr;
        }
        return slots_ + (read & mask_);
    }
    // Consumer thread. Removes the front element, which must exist (front returned it).
    void pop() {
        const size_t read = read_.load(std::memory_order_relaxed);
        SL_ASSERT(read != consumer_write_);
        slots_[read & mask_].~T();
        read_.store(read + 1, std::memory_order_release);
    }
    // Consumer thread. Moves the front element into `out` and removes it. Returns false when empty.
    [[nodiscard]] bool try_pop(T& out) {
        T* element = front();
        if (!element)
            return false;
        out = std::move(*element);
        pop();
        return true;
    }

    // Any thread. Exact only when neither side is running; otherwise a snapshot that may already be stale.
    size_t size_approx() const {
        const size_t read = read_.load(std::memory_order_acquire);
        return write_.load(std::memory_order_acquire) - read;
    }
    size_t capacity() const { return capacity_; }

  private:
    // A cache line, so the producer's and the consumer's positions never share one.
    static constexpr size_t line = 64;

    bool try_pop_discard() {
        if (!front())
            return false;
        pop();
        return true;
    }

    T* slots_ = nullptr;
    size_t capacity_ = 0; // 0 until init, which makes every push fail
    size_t mask_ = 0;
    alignas(line) std::atomic<size_t> write_{0}; // written by the producer
    size_t producer_read_ = 0;                   // the producer's copy of read_
    alignas(line) std::atomic<size_t> read_{0};  // written by the consumer
    size_t consumer_write_ = 0;                  // the consumer's copy of write_
};

} // namespace sonar

#if defined(SL_COMPILER_MSVC)
#pragma warning(pop)
#endif
