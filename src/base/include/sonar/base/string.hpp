// SPDX-License-Identifier: GPL-3.0-or-later
// An owned, NUL-terminated byte string that allocates through sl_mem. Bytes are opaque (UTF-8 by convention) and
// may include NUL; c_str() is only meaningful for text without one. Move-only; copies are explicit (assign)
// because they allocate. Fallible operations follow the failure policy in memory.hpp. Not thread-safe.
#pragma once

#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>

#include <cstddef>
#include <cstring>
#include <string_view>
#include <utility>

namespace sonar {

class String {
  public:
    String() = default;
    ~String() { reset(); }

    String(String&& other) noexcept
        : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)),
          capacity_(std::exchange(other.capacity_, 0)) {}
    String& operator=(String&& other) noexcept {
        if (this != &other) {
            reset();
            data_ = std::exchange(other.data_, nullptr);
            size_ = std::exchange(other.size_, 0);
            capacity_ = std::exchange(other.capacity_, 0);
        }
        return *this;
    }
    String(const String&) = delete;
    String& operator=(const String&) = delete;

    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }
    // Never null: an empty string with no storage returns "".
    const char* c_str() const { return data_ ? data_ : ""; }
    std::string_view view() const { return {c_str(), size_}; }
    operator std::string_view() const { return view(); }

    // Replaces the contents. `text` may point into this string.
    [[nodiscard]] bool assign(std::string_view text) {
        if (text.empty()) {
            clear();
            return true;
        }
        if (data_ && text.size() <= capacity_) {
            if (text.size())
                std::memmove(data_, text.data(), text.size());
            set_size(text.size());
            return true;
        }
        String copy;
        if (!copy.reserve(text.size()))
            return false;
        std::memcpy(copy.data_, text.data(), text.size());
        copy.set_size(text.size());
        swap(copy);
        return true;
    }

    // `text` must not point into this string.
    [[nodiscard]] bool append(std::string_view text) {
        SL_ASSERT(!data_ || text.data() < data_ || text.data() >= data_ + capacity_ + 1);
        if (text.empty())
            return true;
        if (text.size() > SIZE_MAX - 1 - size_)
            return false;
        if ((!data_ || size_ + text.size() > capacity_) && !reserve(grown_capacity(size_ + text.size())))
            return false;
        std::memcpy(data_ + size_, text.data(), text.size());
        set_size(size_ + text.size());
        return true;
    }
    [[nodiscard]] bool push_back(char c) { return append(std::string_view(&c, 1)); }

    // Ensures room for `capacity` bytes plus the terminator.
    [[nodiscard]] bool reserve(size_t capacity) {
        if (capacity <= capacity_ && data_)
            return true;
        if (capacity == SIZE_MAX)
            return false;
        char* block = mem_alloc_array<char>(capacity + 1);
        if (!block)
            return false;
        if (size_)
            std::memcpy(block, data_, size_);
        block[size_] = '\0';
        mem_free_array(data_, capacity_ + 1);
        data_ = block;
        capacity_ = capacity;
        return true;
    }

    // Keeps the storage.
    void clear() {
        if (data_)
            set_size(0);
    }
    void reset() {
        if (data_)
            mem_free_array(data_, capacity_ + 1);
        data_ = nullptr;
        size_ = capacity_ = 0;
    }
    void swap(String& other) noexcept {
        std::swap(data_, other.data_);
        std::swap(size_, other.size_);
        std::swap(capacity_, other.capacity_);
    }

    friend bool operator==(const String& a, std::string_view b) { return a.view() == b; }
    friend bool operator==(const String& a, const String& b) { return a.view() == b.view(); }

  private:
    size_t grown_capacity(size_t needed) const {
        const size_t doubled = capacity_ > SIZE_MAX / 2 ? SIZE_MAX - 1 : capacity_ * 2;
        return needed > doubled ? needed : (doubled < 15 ? 15 : doubled);
    }
    void set_size(size_t size) {
        size_ = size;
        data_[size] = '\0';
    }

    char* data_ = nullptr;
    size_t size_ = 0;
    size_t capacity_ = 0;
};

} // namespace sonar
