// SPDX-License-Identifier: GPL-3.0-or-later
// The host's file operations, with POSIX and Windows implementations. Paths are UTF-8 and may use '/'. Every
// function is safe on any thread; a HostFile is used by one thread at a time except for read_at, which is
// positional and may run on several threads at once.
#pragma once

#include "fs/path.hpp"

namespace sonar::fs {

class HostFile {
  public:
    HostFile() = default;
    ~HostFile() { close(); }
    HostFile(HostFile&& other) noexcept : handle_(std::exchange(other.handle_, closed)) {}
    HostFile& operator=(HostFile&& other) noexcept {
        if (this != &other) {
            close();
            handle_ = std::exchange(other.handle_, closed);
        }
        return *this;
    }
    HostFile(const HostFile&) = delete;
    HostFile& operator=(const HostFile&) = delete;

    // Opens an existing file for reading.
    sl_result open_read(const char* path);
    // Creates the file, or truncates it, for reading and writing.
    sl_result open_write(const char* path);
    bool is_open() const { return handle_ != closed; }

    // Reads up to `size` bytes at `offset`, fewer only at the end of the file.
    sl_result read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) const;
    // Writes every byte or fails.
    sl_result write_at(uint64_t offset, const void* data, size_t size) const;
    sl_result size(uint64_t* size) const;
    // Flushes the file's data and size to the disk.
    sl_result sync() const;
    void close();

  private:
    // A POSIX descriptor or a Windows HANDLE.
    static constexpr intptr_t closed = -1;
    intptr_t handle_ = closed;
};

enum class HostKind { missing, file, directory };

struct HostEntry {
    HostKind kind;
    uint64_t size;
};

HostEntry host_stat(const char* path);
// Renames `from` over `to`, replacing it atomically, and on Windows writes the change through to the disk.
sl_result host_rename(const char* from, const char* to);
// Removes a file. SL_ERROR_NOT_FOUND when it does not exist.
sl_result host_remove(const char* path);
// Creates a directory and every missing parent.
sl_result host_create_directories(const char* path);
// Makes a directory's entries (a rename into it) durable. Nothing to do on Windows.
sl_result host_sync_directory(const char* path);

// Calls fn for each entry other than "." and "..", in the host's order; fn returns false to stop.
using HostListFn = bool (*)(void* user, const char* name, bool is_directory);
sl_result host_list(const char* path, HostListFn fn, void* user);

// Reads a whole file.
sl_result host_read_file(const char* path, ByteBuffer& out);
// Creates or truncates a file, writes `size` bytes and flushes them to the disk. Not atomic by itself.
sl_result host_write_file_synced(const char* path, const void* data, size_t size);
// Replaces a file atomically: "<path>.tmp", flushed, renamed over `path`, then the directory flushed.
sl_result host_write_atomic(const char* path, const void* data, size_t size);

// The environment variable, or nullptr when unset. Not thread-safe against setenv.
const char* host_getenv(const char* name);

} // namespace sonar::fs
