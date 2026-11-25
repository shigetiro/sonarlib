// SPDX-License-Identifier: GPL-3.0-or-later
// A port's own mount (sl_mount_backend): the file system's calls, passed on to the port's.
#include "fs/mount.hpp"

#include <sonar/log.h>

namespace sonar::fs {
namespace {

class UserFile final : public BackendFile {
  public:
    UserFile(const sl_mount_backend& calls, void* handle, bool writable)
        : calls_(calls), handle_(handle), writable_(writable) {}

    sl_result read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) override {
        size_t count = 0;
        sl_result result = calls_.read(calls_.user, handle_, offset, buffer, size, &count);
        if (result == SL_OK && count > size) {
            SL_ERROR("fs", "a mount backend read %zu bytes for a read of %zu", count, size);
            result = SL_ERROR_IO;
        }
        if (bytes_read)
            *bytes_read = result == SL_OK ? count : 0;
        return result;
    }
    sl_result write_at(uint64_t offset, const void* data, size_t size) override {
        if (!writable_ || !calls_.write)
            return SL_ERROR_UNSUPPORTED;
        return calls_.write(calls_.user, handle_, offset, data, size);
    }
    sl_result size(uint64_t* size) override { return calls_.size(calls_.user, handle_, size); }
    void destroy() override {
        calls_.close(calls_.user, handle_);
        mem_delete(this);
    }

  private:
    // The backend's copy, which outlives its files: a mount with open files cannot be unmounted, and the file
    // system closes its files before its mounts when it stops.
    const sl_mount_backend& calls_;
    void* handle_;
    bool writable_;
};

// The file system's list callback, as the sl_fs_list_fn the port calls.
struct ListBridge {
    BackendListFn fn;
    void* user;

    static int visit(void* self, const char* name, int is_directory) {
        const auto& bridge = *static_cast<const ListBridge*>(self);
        return bridge.fn(bridge.user, name, is_directory != 0) ? 0 : 1;
    }
};

class UserBackend final : public MountBackend {
  public:
    explicit UserBackend(const sl_mount_backend& calls) : calls_(calls) {}

    sl_result open(const char* path, uint32_t flags, BackendFile** out) override {
        void* handle = nullptr;
        const sl_result result = calls_.open(calls_.user, path, flags, &handle);
        if (result != SL_OK)
            return result;
        BackendFile* file = mem_new<UserFile>(calls_, handle, (flags & SL_FS_OPEN_WRITE) != 0);
        if (!file) {
            calls_.close(calls_.user, handle);
            return SL_ERROR_OUT_OF_MEMORY;
        }
        *out = file;
        return SL_OK;
    }
    sl_result stat(const char* path, sl_file_info* info) override { return calls_.stat(calls_.user, path, info); }
    sl_result list(const char* path, BackendListFn fn, void* user) override {
        ListBridge bridge{fn, user};
        return calls_.list(calls_.user, path, &ListBridge::visit, &bridge);
    }
    sl_result remove(const char* path) override {
        return calls_.remove ? calls_.remove(calls_.user, path) : SL_ERROR_UNSUPPORTED;
    }
    sl_result create_directory(const char* path) override {
        return calls_.create_directory ? calls_.create_directory(calls_.user, path) : SL_ERROR_UNSUPPORTED;
    }
    sl_result write_atomic(const char* path, const void* data, size_t size) override {
        return calls_.write_atomic ? calls_.write_atomic(calls_.user, path, data, size) : SL_ERROR_UNSUPPORTED;
    }
    sl_result host_path(const char*, PathBuf&) override { return SL_ERROR_UNSUPPORTED; }
    void destroy() override {
        if (calls_.destroy)
            calls_.destroy(calls_.user);
        mem_delete(this);
    }
    void discard() { mem_delete(this); }

  private:
    sl_mount_backend calls_;
};

} // namespace

sl_result create_user_backend(const sl_mount_backend& calls, MountBackend** out) {
    if (!calls.open || !calls.read || !calls.size || !calls.close || !calls.stat || !calls.list)
        return SL_ERROR_INVALID_ARGUMENT;
    UserBackend* backend = mem_new<UserBackend>(calls);
    if (!backend)
        return SL_ERROR_OUT_OF_MEMORY;
    *out = backend;
    return SL_OK;
}

void discard_user_backend(MountBackend* backend) { static_cast<UserBackend*>(backend)->discard(); }

} // namespace sonar::fs
