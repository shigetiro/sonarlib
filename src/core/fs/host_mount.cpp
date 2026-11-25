// SPDX-License-Identifier: GPL-3.0-or-later
// The host-directory backend: a mount that shows a directory of the host.
#include "fs/host_io.hpp"
#include "fs/mount.hpp"

#include <sonar/hash.h>
#include <sonar/base/hash_map.hpp>

#include <mutex>

namespace sonar::fs {
namespace {

class HostBackendFile final : public BackendFile {
  public:
    explicit HostBackendFile(HostFile&& file) : file_(std::move(file)) {}
    sl_result read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) override {
        return file_.read_at(offset, buffer, size, bytes_read);
    }
    sl_result write_at(uint64_t offset, const void* data, size_t size) override {
        return file_.write_at(offset, data, size);
    }
    sl_result size(uint64_t* size) override { return file_.size(size); }
    void destroy() override { mem_delete(this); }

  private:
    HostFile file_;
};

// Finds the directory entry equal to a component under ASCII folding; the byte-wise smallest when several are,
// so the choice does not depend on the order the host lists them in.
struct FoldMatch {
    const char* want;
    size_t want_size;
    PathBuf best;
    bool found = false;

    static bool visit(void* user, const char* name, bool) {
        auto& self = *static_cast<FoldMatch*>(user);
        const size_t size = std::strlen(name);
        if (!equal_folded(name, size, self.want, self.want_size))
            return true;
        if (!self.found || std::strcmp(name, self.best.c_str()) < 0)
            self.found = self.best.assign(name, size);
        return true;
    }
};

class HostBackend final : public MountBackend {
  public:
    explicit HostBackend(bool case_insensitive) : case_insensitive_(case_insensitive) {}

    sl_result init(const char* root, bool create) {
        if (!root_.assign(root))
            return SL_ERROR_INVALID_ARGUMENT;
        // Trailing separators would double up when joining; a lone "/" stays.
        while (root_.size() > 1 && (root_.c_str()[root_.size() - 1] == '/' || root_.c_str()[root_.size() - 1] == '\\'))
            root_.truncate(root_.size() - 1);
        HostKind kind = host_stat(root_.c_str()).kind;
        if (kind == HostKind::missing && create) {
            const sl_result result = host_create_directories(root_.c_str());
            if (result != SL_OK)
                return result;
            kind = host_stat(root_.c_str()).kind;
        }
        return kind == HostKind::directory ? SL_OK : SL_ERROR_NOT_FOUND;
    }

    sl_result open(const char* path, uint32_t flags, BackendFile** out) override {
        PathBuf host;
        const bool write = (flags & SL_FS_OPEN_WRITE) != 0;
        sl_result result = resolve(path, write, host);
        if (result != SL_OK)
            return result;
        HostFile file;
        result = write ? file.open_write(host.c_str()) : file.open_read(host.c_str());
        if (result != SL_OK)
            return result;
        BackendFile* backend_file = mem_new<HostBackendFile>(std::move(file));
        if (!backend_file)
            return SL_ERROR_OUT_OF_MEMORY;
        *out = backend_file;
        return SL_OK;
    }

    sl_result stat(const char* path, sl_file_info* info) override {
        PathBuf host;
        const sl_result result = resolve(path, false, host);
        if (result != SL_OK)
            return result;
        const HostEntry entry = host_stat(host.c_str());
        if (entry.kind == HostKind::missing)
            return SL_ERROR_NOT_FOUND;
        info->size = entry.size;
        info->is_directory = entry.kind == HostKind::directory ? 1u : 0u;
        return SL_OK;
    }

    sl_result list(const char* path, BackendListFn fn, void* user) override {
        PathBuf host;
        const sl_result result = resolve(path, false, host);
        return result == SL_OK ? host_list(host.c_str(), fn, user) : result;
    }

    sl_result remove(const char* path) override {
        PathBuf host;
        const sl_result result = resolve(path, false, host);
        return result == SL_OK ? host_remove(host.c_str()) : result;
    }

    sl_result create_directory(const char* path) override {
        PathBuf host;
        const sl_result result = resolve(path, true, host);
        return result == SL_OK ? host_create_directories(host.c_str()) : result;
    }

    sl_result write_atomic(const char* path, const void* data, size_t size) override {
        PathBuf host;
        const sl_result result = resolve(path, true, host);
        return result == SL_OK ? host_write_atomic(host.c_str(), data, size) : result;
    }

    sl_result host_path(const char* path, PathBuf& out) override { return resolve(path, true, out); }

    void destroy() override { mem_delete(this); }

  private:
    struct CacheEntry {
        ByteBuffer folded;
        ByteBuffer actual;
    };
    // Bounds the cache; it starts over when full.
    static constexpr size_t max_cache_entries = 4096;

    // The host path for `path`. On a case-insensitive mount, a path that does not exist as written is matched
    // component by component. With `allow_missing`, components from the first one that does not exist onward are
    // kept as written (new files and directories); otherwise a missing component is SL_ERROR_NOT_FOUND.
    sl_result resolve(const char* path, bool allow_missing, PathBuf& out) {
        const size_t size = std::strlen(path);
        if (!out.assign(root_.c_str(), root_.size()) || !out.join(path, size))
            return SL_ERROR_INVALID_ARGUMENT;
        if (!case_insensitive_ || size == 0 || host_stat(out.c_str()).kind != HostKind::missing)
            return SL_OK;

        char folded[SL_FS_PATH_SIZE];
        for (size_t i = 0; i < size; ++i)
            folded[i] = fold_ascii(path[i]);
        const uint64_t key = sl_hash_xxh3(folded, size, 0);
        if (lookup_cache(key, folded, size, out))
            return SL_OK;

        PathBuf current;
        if (!current.assign(root_.c_str(), root_.size()))
            return SL_ERROR_INVALID_ARGUMENT;
        const size_t rel_start = root_.size() + 1;
        bool missing = false;
        for (const char* p = path; *p != '\0';) {
            const char* end = p;
            while (*end != '\0' && *end != '/')
                ++end;
            const size_t length = static_cast<size_t>(end - p);
            const size_t before = current.size();
            if (!current.join(p, length))
                return SL_ERROR_INVALID_ARGUMENT;
            if (!missing && host_stat(current.c_str()).kind == HostKind::missing) {
                current.truncate(before);
                FoldMatch match{p, length, {}};
                (void)host_list(current.c_str(), &FoldMatch::visit, &match);
                if (match.found) {
                    if (!current.join(match.best.c_str(), match.best.size()))
                        return SL_ERROR_INVALID_ARGUMENT;
                } else if (allow_missing) {
                    missing = true;
                    if (!current.join(p, length))
                        return SL_ERROR_INVALID_ARGUMENT;
                } else {
                    return SL_ERROR_NOT_FOUND;
                }
            }
            p = *end == '/' ? end + 1 : end;
        }
        if (!missing && current.size() > rel_start)
            store_cache(key, folded, size, current.c_str() + rel_start, current.size() - rel_start);
        return out.assign(current.c_str(), current.size()) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
    }

    // A cached match that still exists.
    bool lookup_cache(uint64_t key, const char* folded, size_t size, PathBuf& out) {
        std::lock_guard lock(cache_mutex_);
        CacheEntry* entry = cache_.find(key);
        if (!entry || entry->folded.size() != size || std::memcmp(entry->folded.data(), folded, size) != 0)
            return false;
        PathBuf candidate;
        if (candidate.assign(root_.c_str(), root_.size()) &&
            candidate.join(reinterpret_cast<const char*>(entry->actual.data()), entry->actual.size()) &&
            host_stat(candidate.c_str()).kind != HostKind::missing) {
            return out.assign(candidate.c_str(), candidate.size());
        }
        cache_.erase(key); // renamed or removed behind our back
        return false;
    }

    void store_cache(uint64_t key, const char* folded, size_t size, const char* actual, size_t actual_size) {
        CacheEntry entry;
        if (!entry.folded.assign(folded, size) || !entry.actual.assign(actual, actual_size))
            return;
        std::lock_guard lock(cache_mutex_);
        if (cache_.size() >= max_cache_entries)
            cache_.clear();
        (void)cache_.insert_or_assign(key, std::move(entry)); // a cache: failing to remember is harmless
    }

    PathBuf root_;
    const bool case_insensitive_;
    std::mutex cache_mutex_;
    HashMap<uint64_t, CacheEntry> cache_;
};

} // namespace

sl_result create_host_backend(const char* root, bool case_insensitive, bool create, MountBackend** out) {
    if (!root || root[0] == '\0')
        return SL_ERROR_INVALID_ARGUMENT;
    HostBackend* backend = mem_new<HostBackend>(case_insensitive);
    if (!backend)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result result = backend->init(root, create);
    if (result != SL_OK) {
        backend->destroy();
        return result;
    }
    *out = backend;
    return SL_OK;
}

} // namespace sonar::fs
