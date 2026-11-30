// SPDX-License-Identifier: GPL-3.0-or-later
// What a mount is made of. A backend answers paths inside one mount: a host directory, a package or a port's own
// calls (sl_mount_backend). The file system calls a backend from any thread, so backends are thread-safe. Paths
// reaching a backend are normalized (parse_virtual_path): no leading or trailing '/', no "." or "..", "" for the
// root.
#pragma once

#include "fs/path.hpp"

namespace sonar::fs {

// An open file of some backend. read_at may run on several threads at once; the rest one thread at a time.
class BackendFile {
  public:
    virtual ~BackendFile() = default;
    virtual sl_result read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) = 0;
    virtual sl_result write_at(uint64_t offset, const void* data, size_t size) = 0;
    virtual sl_result size(uint64_t* size) = 0;
    // Closes the file and frees it.
    virtual void destroy() = 0;
};

using BackendListFn = bool (*)(void* user, const char* name, bool is_directory);

// A package's identity (package_format.hpp), which recordings check (input.h).
struct PackageInfo {
    const char* importer; // NUL-terminated; lives as long as the backend
    uint32_t importer_version;
    uint64_t tables_hash;
};

class MountBackend {
  public:
    virtual ~MountBackend() = default;
    // SL_FS_OPEN_* flags. SL_ERROR_NOT_FOUND when the file does not exist and is not being created.
    virtual sl_result open(const char* path, uint32_t flags, BackendFile** out) = 0;
    virtual sl_result stat(const char* path, sl_file_info* info) = 0;
    virtual sl_result list(const char* path, BackendListFn fn, void* user) = 0;
    virtual sl_result remove(const char* path) = 0;
    virtual sl_result create_directory(const char* path) = 0;
    virtual sl_result write_atomic(const char* path, const void* data, size_t size) = 0;
    // The host path of `path`, for code that needs the host's own operations (the save store's renames).
    // SL_ERROR_UNSUPPORTED for backends that are not host directories.
    virtual sl_result host_path(const char* path, PathBuf& out) = 0;
    // sl_fs_left_out, for a path inside the mount: SL_ERROR_NOT_FOUND from every backend but a package.
    virtual sl_result left_out(const char*, sl_fs_left_info*) { return SL_ERROR_NOT_FOUND; }
    // A package's identity; false for any other backend.
    virtual bool package_info(PackageInfo&) const { return false; }
    // Frees the backend.
    virtual void destroy() = 0;
};

// A host directory. Case-insensitive lookup matches each component under ASCII folding and caches the result.
// SL_ERROR_NOT_FOUND when the directory is missing and `create` is false.
sl_result create_host_backend(const char* root, bool case_insensitive, bool create, MountBackend** out);
// A package file (package_format.hpp), read only. SL_ERROR_NOT_FOUND when the file is missing or a directory,
// SL_ERROR_IO when it is damaged, SL_ERROR_VERSION_MISMATCH when it is from a newer format, another ABI, or another
// importer id or version than the ones given.
sl_result create_package_backend(const char* path, bool case_insensitive, const char* importer,
                                 uint32_t importer_version, MountBackend** out);
// A port's own calls (sl_mount_backend), copied. SL_ERROR_INVALID_ARGUMENT when a required call is NULL. Its destroy()
// calls the port's destroy; discard_user_backend frees one that was never mounted without calling it.
sl_result create_user_backend(const sl_mount_backend& calls, MountBackend** out);
void discard_user_backend(MountBackend* backend);

} // namespace sonar::fs
