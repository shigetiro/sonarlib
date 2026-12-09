// SPDX-License-Identifier: GPL-3.0-or-later
// A growable run of bytes with 16-byte alignment: file contents, save containers, migrated sections, anything a
// later reader may view as aligned structures.
#pragma once

#include <sonar/base/memory.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace sonar {

// Bytes in one block from sl_mem. Move-only. Fallible operations follow the failure policy in memory.hpp. Any thread,
// one at a time per buffer.
class ByteBuffer {
  public:
    static constexpr size_t alignment = 16;

    ByteBuffer() = default;
    ~ByteBuffer() { reset(); }
    ByteBuffer(ByteBuffer&& other) noexcept
        : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)),
          capacity_(std::exchange(other.capacity_, 0)) {}
    ByteBuffer& operator=(ByteBuffer&& other) noexcept {
        if (this != &other) {
            reset();
            data_ = std::exchange(other.data_, nullptr);
            size_ = std::exchange(other.size_, 0);
            capacity_ = std::exchange(other.capacity_, 0);
        }
        return *this;
    }
    ByteBuffer(const ByteBuffer&) = delete;
    ByteBuffer& operator=(const ByteBuffer&) = delete;

    uint8_t* data() { return data_; }
    const uint8_t* data() const { return data_; }
    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }

    // Grows or shrinks, keeping the first bytes; new bytes are zero.
    [[nodiscard]] bool resize(size_t size) {
        if (size > capacity_) {
            // One-shot allocation of a fresh large buffer uses the exact requested size to avoid up to 2x power-of-two
            // over-allocation; subsequent growth still doubles geometrically.
            size_t capacity = (capacity_ == 0 && size >= 4096) ? size : (capacity_ < 64 ? 64 : capacity_);
            while (capacity < size)
                capacity = capacity > SIZE_MAX / 2 ? size : capacity * 2;
            auto* block = static_cast<uint8_t*>(sl_mem_alloc(capacity, alignment));
            if (!block)
                return false;
            if (size_)
                std::memcpy(block, data_, size_);
            sl_mem_free(data_, capacity_, alignment);
            data_ = block;
            capacity_ = capacity;
        }
        if (size > size_)
            std::memset(data_ + size_, 0, size - size_);
        size_ = size;
        return true;
    }
    [[nodiscard]] bool assign(const void* data, size_t size) {
        if (!resize(size))
            return false;
        if (size)
            std::memcpy(data_, data, size);
        return true;
    }
    [[nodiscard]] bool append(const void* data, size_t size) {
        const size_t at = size_;
        if (size > SIZE_MAX - at || !resize(at + size))
            return false;
        if (size)
            std::memcpy(data_ + at, data, size);
        return true;
    }
    void clear() { size_ = 0; }
    void reset() {
        sl_mem_free(data_, capacity_, alignment);
        data_ = nullptr;
        size_ = capacity_ = 0;
    }

  private:
    uint8_t* data_ = nullptr;
    size_t size_ = 0;
    size_t capacity_ = 0;
};

} // namespace sonar
