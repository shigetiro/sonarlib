// SPDX-License-Identifier: GPL-3.0-or-later
// The package backend: a mount that shows the files of one package (package_format.hpp), read in place.
#include "fs/mount.hpp"
#include "fs/package_format.hpp"

#include <algorithm>
#include <mutex>
#include <string_view>

namespace sonar::fs {
namespace {

using package::Index;

#if defined(SL_PLATFORM_CONSOLE)
// Small shared LRU decompression cache on low-RAM consoles so opening many LZ4-compressed files concurrently never
// allocates per-file buffers, while keeping concurrent streams (music, tiered SFX, foreground loads) from evicting
// each other on real optical media.
struct SharedBlockCache {
#if defined(SL_PLATFORM_DREAMCAST)
    static constexpr uint32_t kSlots = 2;
#else
    static constexpr uint32_t kSlots = 4;
#endif
    struct Slot {
        ByteBuffer block_buf;
        const Index::File* entry = nullptr;
        uint32_t block = 0;
        size_t size = 0;
        uint32_t stamp = 0;
    };
    std::mutex mutex;
    ByteBuffer comp_buf;
    Slot slots[kSlots];
    uint32_t clock = 0;
};
#endif

class PackageBackendFile final : public BackendFile {
  public:
#if defined(SL_PLATFORM_CONSOLE)
    PackageBackendFile(const HostFile& file, const Index::File& entry, SharedBlockCache& cache)
        : file_(file), entry_(entry), cache_(cache) {}
#else
    PackageBackendFile(const HostFile& file, const Index::File& entry) : file_(file), entry_(entry) {}
#endif
    sl_result init_compressed() {
        if (entry_.flags != package::entry_flag_lz4_blocks)
            return SL_OK;
        return package::read_block_table(file_, entry_, blocks_);
    }
    sl_result read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) override {
        if (offset >= entry_.data_size) {
            if (bytes_read)
                *bytes_read = 0;
            return SL_OK;
        }
        const uint64_t left = entry_.data_size - offset;
        const size_t take = left < size ? static_cast<size_t>(left) : size;
        if (entry_.flags != package::entry_flag_lz4_blocks)
            return file_.read_at(entry_.data_offset + offset, buffer, take, bytes_read);

#if defined(SL_PLATFORM_CONSOLE)
        std::lock_guard lock(cache_.mutex);
        size_t done = 0;
        while (done < take) {
            const uint64_t pos = offset + done;
            const uint32_t blk = static_cast<uint32_t>(pos / blocks_.block_size);
            const size_t in_blk = static_cast<size_t>(pos % blocks_.block_size);
            uint32_t slot_idx = SharedBlockCache::kSlots;
            for (uint32_t i = 0; i < SharedBlockCache::kSlots; ++i) {
                if (cache_.slots[i].entry == &entry_ && cache_.slots[i].block == blk) {
                    slot_idx = i;
                    break;
                }
            }
            if (slot_idx == SharedBlockCache::kSlots) {
                uint32_t victim = 0;
                for (uint32_t i = 0; i < SharedBlockCache::kSlots; ++i) {
                    if (!cache_.slots[i].entry) {
                        victim = i;
                        break;
                    }
                    if (cache_.slots[i].stamp < cache_.slots[victim].stamp)
                        victim = i;
                }
                SharedBlockCache::Slot& slot = cache_.slots[victim];
                if (slot.block_buf.size() < blocks_.block_size && !slot.block_buf.resize(blocks_.block_size)) {
                    if (bytes_read)
                        *bytes_read = done;
                    return SL_ERROR_OUT_OF_MEMORY;
                }
                sl_result result = package::read_block(file_, entry_, blocks_, blk, cache_.comp_buf,
                                                       slot.block_buf.data(), &slot.size);
                if (result != SL_OK) {
                    slot.entry = nullptr;
                    if (bytes_read)
                        *bytes_read = done;
                    return result;
                }
                slot.entry = &entry_;
                slot.block = blk;
                slot_idx = victim;
            }
            SharedBlockCache::Slot& slot = cache_.slots[slot_idx];
            if (++cache_.clock == 0) {
                for (uint32_t i = 0; i < SharedBlockCache::kSlots; ++i)
                    cache_.slots[i].stamp = 0;
                cache_.clock = 1;
            }
            slot.stamp = cache_.clock;
            if (in_blk >= slot.size)
                break;
            const size_t avail = slot.size - in_blk;
            const size_t copy = std::min(take - done, avail);
            std::memcpy(static_cast<uint8_t*>(buffer) + done, slot.block_buf.data() + in_blk, copy);
            done += copy;
        }
#else
        std::lock_guard lock(block_mutex_);
        if (block_buf_.size() < blocks_.block_size && !block_buf_.resize(blocks_.block_size))
            return SL_ERROR_OUT_OF_MEMORY;
        size_t done = 0;
        while (done < take) {
            const uint64_t pos = offset + done;
            const uint32_t blk = static_cast<uint32_t>(pos / blocks_.block_size);
            const size_t in_blk = static_cast<size_t>(pos % blocks_.block_size);
            if (!has_cached_ || cached_block_ != blk) {
                sl_result result =
                    package::read_block(file_, entry_, blocks_, blk, comp_buf_, block_buf_.data(), &cached_size_);
                if (result != SL_OK) {
                    has_cached_ = false;
                    if (bytes_read)
                        *bytes_read = done;
                    return result;
                }
                cached_block_ = blk;
                has_cached_ = true;
            }
            if (in_blk >= cached_size_)
                break;
            const size_t avail = cached_size_ - in_blk;
            const size_t copy = std::min(take - done, avail);
            std::memcpy(static_cast<uint8_t*>(buffer) + done, block_buf_.data() + in_blk, copy);
            done += copy;
        }
#endif
        if (bytes_read)
            *bytes_read = done;
        return SL_OK;
    }
    sl_result write_at(uint64_t, const void*, size_t) override { return SL_ERROR_UNSUPPORTED; }
    sl_result size(uint64_t* size) override {
        *size = entry_.data_size;
        return SL_OK;
    }
    void destroy() override { mem_delete(this); }

  private:
    const HostFile& file_; // the backend's, which outlives its open files
    const Index::File& entry_;
    package::BlockTable blocks_;
#if defined(SL_PLATFORM_CONSOLE)
    SharedBlockCache& cache_;
#else
    std::mutex block_mutex_;
    ByteBuffer block_buf_;
    ByteBuffer comp_buf_;
    uint32_t cached_block_ = 0;
    size_t cached_size_ = 0;
    bool has_cached_ = false;
#endif
};

class PackageBackend final : public MountBackend {
  public:
    explicit PackageBackend(bool case_insensitive) : case_insensitive_(case_insensitive) {}

    sl_result init(const char* path, const char* importer, uint32_t importer_version) {
        const HostKind kind = host_stat(path).kind;
        if (kind != HostKind::file)
            return SL_ERROR_NOT_FOUND;
        sl_result result = file_.open_read(path);
        if (result != SL_OK)
            return result;
        result = package::read_index(file_, importer, importer_version, index_);
        if (result != SL_OK)
            return result;
#if !defined(SL_PLATFORM_CONSOLE)
        if (!checked_.resize(index_.files.size(), Check::unknown))
            return SL_ERROR_OUT_OF_MEMORY;
#endif
        if (!case_insensitive_) {
            if (!table_order_.resize(index_.files.size()))
                return SL_ERROR_OUT_OF_MEMORY;
            for (size_t i = 0; i < table_order_.size(); ++i)
                table_order_[i] = static_cast<uint32_t>(i);
        }
        return SL_OK;
    }

    sl_result open(const char* path, uint32_t flags, BackendFile** out) override {
        if (flags & SL_FS_OPEN_WRITE)
            return SL_ERROR_UNSUPPORTED;
        const size_t size = std::strlen(path);
        const uint32_t* found = find(path, size);
        if (!found)
            return is_directory(path, size) ? SL_ERROR_INVALID_ARGUMENT : SL_ERROR_NOT_FOUND;
        const Index::File& entry = index_.files[*found];
#if !defined(SL_PLATFORM_CONSOLE)
        {
            // The first open checks the data; later ones keep its result.
            std::lock_guard lock(check_mutex_);
            Check& check = checked_[*found];
            if (check == Check::unknown)
                check = package::check_data(file_, entry) == SL_OK ? Check::good : Check::damaged;
            if (check == Check::damaged)
                return SL_ERROR_IO;
        }
#endif
#if defined(SL_PLATFORM_CONSOLE)
        PackageBackendFile* file = mem_new<PackageBackendFile>(file_, entry, block_cache_);
#else
        PackageBackendFile* file = mem_new<PackageBackendFile>(file_, entry);
#endif
        if (!file)
            return SL_ERROR_OUT_OF_MEMORY;
        const sl_result init_result = file->init_compressed();
        if (init_result != SL_OK) {
            file->destroy();
            return init_result;
        }
        *out = file;
        return SL_OK;
    }

    sl_result stat(const char* path, sl_file_info* info) override {
        const size_t size = std::strlen(path);
        if (const uint32_t* found = find(path, size)) {
            info->size = index_.files[*found].data_size;
            info->is_directory = 0;
            return SL_OK;
        }
        if (!is_directory(path, size))
            return SL_ERROR_NOT_FOUND;
        info->size = 0;
        info->is_directory = 1;
        return SL_OK;
    }

    sl_result list(const char* path, BackendListFn fn, void* user) override {
        const size_t size = std::strlen(path);
        if (!is_directory(path, size))
            return SL_ERROR_NOT_FOUND;
        // The paths inside the directory follow each other in the order searched; each gives the name of its first
        // component below the directory, a directory's once.
        const size_t skip = size == 0 ? 0 : size + 1;
        char name[SL_FS_PATH_SIZE];
        size_t previous_size = 0;
        bool any = false;
        for (const uint32_t* at = first_inside(path, size); at != order().end(); ++at) {
            const Index::File& f = index_.files[*at];
            if (size != 0 && !inside(path, size, f))
                break;
            const char* child = f.path + skip;
            const char* slash = static_cast<const char*>(std::memchr(child, '/', f.path_size - skip));
            const size_t child_size = slash ? static_cast<size_t>(slash - child) : f.path_size - skip;
            if (any && package::compare_paths(name, previous_size, child, child_size, case_insensitive_) == 0)
                continue;
            std::memcpy(name, child, child_size);
            name[child_size] = '\0';
            previous_size = child_size;
            any = true;
            if (!fn(user, name, slash != nullptr))
                break;
        }
        return SL_OK;
    }

    sl_result remove(const char*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result create_directory(const char*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result write_atomic(const char*, const void*, size_t) override { return SL_ERROR_UNSUPPORTED; }
    sl_result host_path(const char*, PathBuf&) override { return SL_ERROR_UNSUPPORTED; }
    sl_result left_out(const char* path, sl_fs_left_info* info) override {
        std::lock_guard lock(left_mutex_);
        if (!left_read_) {
            // The first question reads the records; a mount nothing asks never does.
            if (!read_left())
                return SL_ERROR_OUT_OF_MEMORY;
            left_read_ = true;
        }
        const size_t size = std::strlen(path);
        const Left* at = std::lower_bound(left_.begin(), left_.end(), path, [&](const Left& l, const char* p) {
            return package::compare_paths(l.path, l.path_size, p, size, true) < 0;
        });
        if (at == left_.end() || package::compare_paths(at->path, at->path_size, path, size, true) != 0)
            return SL_ERROR_NOT_FOUND;
        info->pending = at->pending ? 1 : 0;
        info->deferred = at->deferred ? 1 : 0;
        const size_t reason_size = std::min(at->reason_size, sizeof info->reason - 1);
        std::memcpy(info->reason, at->reason, reason_size);
        info->reason[reason_size] = '\0';
        return SL_OK;
    }
    bool package_info(PackageInfo& out) const override {
        out = {index_.header.importer, index_.header.importer_version, index_.header.tables_hash};
        return true;
    }

    void destroy() override { mem_delete(this); }

  private:
    enum class Check : uint8_t { unknown, good, damaged };
    // A path the importer left out (sl_import_leave), as the provenance records it.
    struct Left {
        const char* path; // into the index's tables, as its reason is
        size_t path_size;
        const char* reason;
        size_t reason_size;
        bool pending;  // not converted yet: "pending" or "deferred"
        bool deferred; // and the game goes on without it
    };

    // Reads the provenance's "left" lines, which follow its "source" line, into left_ in the folded order of their
    // paths. False when memory runs out.
    bool read_left() {
        left_.clear();
        const char* at = index_.provenance;
        const char* const end = at + index_.provenance_loaded_size;
        for (bool first = true; at < end; first = false) {
            const char* line_end = static_cast<const char*>(std::memchr(at, '\n', static_cast<size_t>(end - at)));
            if (!line_end)
                line_end = end;
            const std::string_view line(at, static_cast<size_t>(line_end - at));
            at = line_end < end ? line_end + 1 : end;
            if (first && line.substr(0, 7) == "source\t")
                continue;
            if (line.substr(0, 5) != "left\t")
                break;
            const size_t path_end = line.find('\t', 5);
            const size_t kind_end = path_end == std::string_view::npos ? path_end : line.find('\t', path_end + 1);
            if (kind_end == std::string_view::npos)
                continue;
            const std::string_view kind = line.substr(path_end + 1, kind_end - path_end - 1);
            if (!left_.push_back(Left{line.data() + 5, path_end - 5, line.data() + kind_end + 1,
                                      line.size() - kind_end - 1, kind == "pending" || kind == "deferred",
                                      kind == "deferred"}))
                return false;
        }
        std::sort(left_.begin(), left_.end(), [](const Left& a, const Left& b) {
            return package::compare_paths(a.path, a.path_size, b.path, b.path_size, true) < 0;
        });
        return true;
    }

    // Files are searched in table order, or in folded order on a case-insensitive mount.
    const Vector<uint32_t>& order() const { return case_insensitive_ ? index_.folded : table_order_; }
    int compare(uint32_t file, const char* path, size_t size) const {
        const Index::File& f = index_.files[file];
        return package::compare_paths(f.path, f.path_size, path, size, case_insensitive_);
    }
    // The first file at or after `path` in the order searched.
    const uint32_t* lower_bound(const char* path, size_t size) const {
        return std::lower_bound(order().begin(), order().end(), path,
                                [&](uint32_t file, const char* p) { return compare(file, p, size) < 0; });
    }

    const uint32_t* find(const char* path, size_t size) const {
        if (size == 0)
            return nullptr;
        const uint32_t* at = lower_bound(path, size);
        return at != order().end() && compare(*at, path, size) == 0 ? at : nullptr;
    }

    bool inside(const char* directory, size_t size, const Index::File& f) const {
        return f.path_size > size && f.path[size] == '/' &&
               package::compare_paths(f.path, size, directory, size, case_insensitive_) == 0;
    }

    // The first file inside a directory in the order searched, or where it would be.
    const uint32_t* first_inside(const char* directory, size_t size) const {
        if (size == 0)
            return order().begin();
        char probe[SL_FS_PATH_SIZE + 1];
        std::memcpy(probe, directory, size);
        probe[size] = '/';
        return lower_bound(probe, size + 1);
    }

    // The root, and every prefix of a file's path.
    bool is_directory(const char* path, size_t size) const {
        if (size == 0)
            return true;
        const uint32_t* at = first_inside(path, size);
        return at != order().end() && inside(path, size, index_.files[*at]);
    }

  private:
    HostFile file_;
    Index index_;
#if defined(SL_PLATFORM_CONSOLE)
    SharedBlockCache block_cache_;
#endif
    Vector<uint32_t> table_order_;
    const bool case_insensitive_;
    std::mutex check_mutex_;
    Vector<Check> checked_;
    std::mutex left_mutex_;
    Vector<Left> left_;
    bool left_read_ = false;
};

} // namespace

sl_result create_package_backend(const char* path, bool case_insensitive, const char* importer,
                                 uint32_t importer_version, MountBackend** out) {
    if (!path || path[0] == '\0')
        return SL_ERROR_INVALID_ARGUMENT;
    PackageBackend* backend = mem_new<PackageBackend>(case_insensitive);
    if (!backend)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result result = backend->init(path, importer, importer_version);
    if (result != SL_OK) {
        backend->destroy();
        return result;
    }
    *out = backend;
    return SL_OK;
}

} // namespace sonar::fs
