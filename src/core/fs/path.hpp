// SPDX-License-Identifier: GPL-3.0-or-later
// Virtual paths and host path buffers.
#pragma once

#include <sonar/fs.h>

#include <sonar/base/byte_buffer.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <utility>

namespace sonar::fs {

inline constexpr size_t max_mount_name = 31;
// Longest host path in bytes, including the NUL.
inline constexpr size_t max_host_path = 4096;

// A parsed virtual path: the mount name and the normalized path inside it, without leading or trailing '/'; ""
// is the mount's root.
struct VirtualPath {
    char mount[max_mount_name + 1];
    char rel[SL_FS_PATH_SIZE];
    size_t rel_size;
};

// Splits and normalizes "<mount>:<path>" (fs.h, Virtual paths). Any thread.
sl_result parse_virtual_path(const char* path, VirtualPath& out);
bool valid_mount_name(const char* name);

constexpr char fold_ascii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }
bool equal_folded(const char* a, size_t a_size, const char* b, size_t b_size);

// A host path in a fixed buffer, so building paths never allocates. Components are joined with '/', which every
// supported host accepts.
class PathBuf {
  public:
    PathBuf() { data_[0] = '\0'; }
    const char* c_str() const { return data_; }
    char* data() { return data_; }
    size_t size() const { return size_; }
    bool empty() const { return size_ == 0; }

    [[nodiscard]] bool assign(const char* text) { return assign(text, std::strlen(text)); }
    [[nodiscard]] bool assign(const char* text, size_t size) {
        if (size >= max_host_path)
            return false;
        std::memmove(data_, text, size);
        size_ = size;
        data_[size_] = '\0';
        return true;
    }
    // Appends raw bytes.
    [[nodiscard]] bool append_raw(const char* text, size_t size) {
        if (size >= max_host_path - size_)
            return false;
        std::memcpy(data_ + size_, text, size);
        size_ += size;
        data_[size_] = '\0';
        return true;
    }
    [[nodiscard]] bool append_raw(const char* text) { return append_raw(text, std::strlen(text)); }
    // Appends a '/' unless the path is empty or already ends with a separator, then the component(s). An empty
    // component appends nothing.
    [[nodiscard]] bool join(const char* part, size_t size) {
        if (size == 0)
            return true;
        if (size_ > 0 && data_[size_ - 1] != '/' && data_[size_ - 1] != '\\' && !append_raw("/", 1))
            return false;
        return append_raw(part, size);
    }
    [[nodiscard]] bool join(const char* part) { return join(part, std::strlen(part)); }
    void truncate(size_t size) {
        if (size < size_) {
            size_ = size;
            data_[size_] = '\0';
        }
    }

  private:
    char data_[max_host_path];
    size_t size_ = 0;
};

} // namespace sonar::fs
