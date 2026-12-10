// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/save_store.hpp"

#include "fs/host_io.hpp"
#if defined(SL_PLATFORM_DREAMCAST)
#include "fs/package_lz4.hpp"
#include <dc/maple.h>
#include <dc/maple/vmu.h>
#include <dc/vmufs.h>
#include <sonar/endian.h>
#include <sonar/hash.h>
#endif

#include <sonar/log.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace sonar::fs {
namespace {

constexpr char extension[] = ".slsave";
constexpr uint32_t default_backups = 2;

// A host directory.
class HostStorage final : public SaveStorage {
  public:
    explicit HostStorage(const PathBuf& dir) : dir_(dir) {}

    sl_result read(const char* name, ByteBuffer& out) override {
        PathBuf path;
        return at(name, path) ? host_read_file(path.c_str(), out) : SL_ERROR_INVALID_ARGUMENT;
    }
    sl_result write_synced(const char* name, const void* data, size_t size) override {
        PathBuf path;
        return at(name, path) ? host_write_file_synced(path.c_str(), data, size) : SL_ERROR_INVALID_ARGUMENT;
    }
    sl_result rename(const char* from, const char* to) override {
        PathBuf from_path;
        PathBuf to_path;
        if (!at(from, from_path) || !at(to, to_path))
            return SL_ERROR_INVALID_ARGUMENT;
        return host_rename(from_path.c_str(), to_path.c_str());
    }
    sl_result remove(const char* name) override {
        PathBuf path;
        return at(name, path) ? host_remove(path.c_str()) : SL_ERROR_INVALID_ARGUMENT;
    }
    sl_result list(bool (*fn)(void* user, const char* name), void* user) override {
        struct Adapter {
            bool (*fn)(void*, const char*);
            void* user;
            static bool visit(void* self, const char* name, bool is_directory) {
                auto& a = *static_cast<Adapter*>(self);
                return is_directory || a.fn(a.user, name);
            }
        } adapter{fn, user};
        return host_list(dir_.c_str(), &Adapter::visit, &adapter);
    }
    sl_result sync() override { return host_sync_directory(dir_.c_str()); }
    void destroy() override { mem_delete(this); }

  private:
    bool at(const char* name, PathBuf& out) const { return out.assign(dir_.c_str(), dir_.size()) && out.join(name); }

    PathBuf dir_;
};

// Files in memory, for deterministic mode and tests.
class MemoryStorage final : public SaveStorage {
  public:
    sl_result read(const char* name, ByteBuffer& out) override {
        const File* file = find(name);
        if (!file)
            return SL_ERROR_NOT_FOUND;
        return out.assign(file->bytes.data(), file->bytes.size()) ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
    }
    sl_result write_synced(const char* name, const void* data, size_t size) override {
        File* file = find(name);
        if (!file) {
            const size_t length = std::strlen(name);
            if (length >= sizeof file->name)
                return SL_ERROR_INVALID_ARGUMENT;
            file = files_.emplace_back();
            if (!file)
                return SL_ERROR_OUT_OF_MEMORY;
            std::memcpy(file->name, name, length + 1);
        }
        return file->bytes.assign(data, size) ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
    }
    sl_result rename(const char* from, const char* to) override {
        File* source = find(from);
        if (!source)
            return SL_ERROR_NOT_FOUND;
        if (File* target = find(to)) {
            target->bytes = std::move(source->bytes);
            files_.erase(static_cast<size_t>(source - files_.data()));
            return SL_OK;
        }
        const size_t length = std::strlen(to);
        if (length >= sizeof source->name)
            return SL_ERROR_INVALID_ARGUMENT;
        std::memcpy(source->name, to, length + 1);
        return SL_OK;
    }
    sl_result remove(const char* name) override {
        File* file = find(name);
        if (!file)
            return SL_ERROR_NOT_FOUND;
        files_.erase(static_cast<size_t>(file - files_.data()));
        return SL_OK;
    }
    sl_result list(bool (*fn)(void* user, const char* name), void* user) override {
        for (const File& file : files_) {
            if (!fn(user, file.name))
                break;
        }
        return SL_OK;
    }
    sl_result sync() override { return SL_OK; }
    void destroy() override { mem_delete(this); }

  private:
    struct File {
        char name[SL_SAVE_NAME_MAX_LEN + 16];
        ByteBuffer bytes;
    };

    File* find(const char* name) {
        for (File& file : files_) {
            if (std::strcmp(file.name, name) == 0)
                return &file;
        }
        return nullptr;
    }

    Vector<File> files_;
};

#if defined(SL_PLATFORM_DREAMCAST)
// Persistent Sega Dreamcast VMU storage (/vmu/a1, /vmu/a2, ...): writes standard VMS-packaged files directly via
// KOS's low-level vmufs + 512-byte block I/O with LZ4 compression for compressible saves and zero-copy 512-byte
// streaming for large encrypted saves, spanning across all attached VMUs without ever allocating a duplicate 90+ KiB
// heap copy inside fs_vmu.
class DreamcastVmuStorage final : public SaveStorage {
  public:
    explicit DreamcastVmuStorage(const char* root) { std::snprintf(root_, sizeof root_, "%s", root); }

    sl_result read(const char* name, ByteBuffer& out) override {
        if (!name || !name[0])
            return SL_ERROR_INVALID_ARGUMENT;
        if (pending_tmp_valid_ && std::strcmp(name, pending_tmp_name_) == 0) {
            if (!out.resize(pending_tmp_raw_size_))
                return SL_ERROR_OUT_OF_MEMORY;
            if (pending_tmp_raw_size_ == 0)
                return SL_OK;
            if (pending_tmp_compressed_)
                return package::lz4_decompress_block(pending_tmp_data_.data(), pending_tmp_data_.size(), out.data(),
                                                     pending_tmp_raw_size_)
                           ? SL_OK
                           : SL_ERROR_IO;
            std::memcpy(out.data(), pending_tmp_data_.data(), pending_tmp_raw_size_);
            return SL_OK;
        }
        maple_device_t* devs[8];
        const int vmu_count = enum_vmu_devs(devs);
        char short_name[16];
        make_vmu_short_name(name, short_name, sizeof short_name);
        char orig_name[SL_SAVE_NAME_MAX_LEN + 32];
        sl_result r = SL_ERROR_NOT_FOUND;
        for (int i = 0; i < vmu_count; ++i) {
            r = read_vmu_blocks(devs[i], short_name, orig_name, sizeof orig_name, &out);
            if (r != SL_ERROR_NOT_FOUND)
                break;
        }
        return r;
    }

    sl_result write_synced(const char* name, const void* data, size_t size) override {
        if (!name || !name[0])
            return SL_ERROR_INVALID_ARGUMENT;
        const size_t nlen = std::strlen(name);
        if (nlen >= 4 && std::strcmp(name + nlen - 4, ".tmp") == 0) {
            if (nlen >= sizeof pending_tmp_name_ || size > 0x7FFFFFFFu)
                return SL_ERROR_INVALID_ARGUMENT;
            clear_pending();
            pending_tmp_raw_size_ = size;
            pending_tmp_compressed_ = false;
            if (size > 0) {
                // Compress immediately while staging .tmp so we keep VMU footprint minimal and avoid holding a second
                // uncompressed copy alongside SaveStore::write()'s encoded buffer. Escalate through compact buffer
                // sizes so sparse or partially-empty GameCube saves (e.g. 90 KiB PSO saves) shrink to a handful of
                // 512-byte VMU blocks, falling back to direct streaming only if incompressible or tight on RAM.
                const size_t max_comp = std::min(package::lz4_compress_bound(size), size > 512 ? size - 512 : size);
                const size_t tries[4] = {std::min(max_comp, size_t{16384}), std::min(max_comp, size_t{32768}),
                                         std::min(max_comp, size_t{65536}), max_comp};
                for (int t = 0; t < 4 && !pending_tmp_compressed_; ++t) {
                    if (tries[t] == 0 || (t > 0 && tries[t] == tries[t - 1]))
                        continue;
                    ByteBuffer comp;
                    if (!comp.resize(tries[t]))
                        break;
                    const size_t csize =
                        package::lz4_compress_block(static_cast<const uint8_t*>(data), size, comp.data(), tries[t]);
                    if (csize > 0 && csize < size) {
                        if (tries[t] - csize <= 4096) {
                            (void)comp.resize(csize);
                            pending_tmp_data_ = std::move(comp);
                        } else if (!pending_tmp_data_.assign(comp.data(), csize)) {
                            return SL_ERROR_OUT_OF_MEMORY;
                        }
                        pending_tmp_compressed_ = true;
                    }
                }
                if (!pending_tmp_compressed_) {
                    if (size <= 32768) {
                        if (!pending_tmp_data_.assign(data, size))
                            return SL_ERROR_OUT_OF_MEMORY;
                    } else {
                        char target[SL_SAVE_NAME_MAX_LEN + 32];
                        std::memcpy(target, name, nlen - 4);
                        target[nlen - 4] = '\0';
                        const sl_result r =
                            write_vmu_stream(target, static_cast<const uint8_t*>(data), size, size, false);
                        if (r != SL_OK)
                            return r;
                        pending_tmp_direct_written_ = true;
                    }
                }
            }
            std::memcpy(pending_tmp_name_, name, nlen + 1);
            pending_tmp_valid_ = true;
            return SL_OK;
        }
        return write_vmu_file(name, data, size);
    }

    sl_result rename(const char* from, const char* to) override {
        if (!from || !to || !from[0] || !to[0])
            return SL_ERROR_INVALID_ARGUMENT;
        if (pending_tmp_valid_ && std::strcmp(from, pending_tmp_name_) == 0) {
            if (pending_tmp_direct_written_) {
                clear_pending();
                return SL_OK;
            }
            ByteBuffer staged = std::move(pending_tmp_data_);
            const size_t raw_sz = pending_tmp_raw_size_;
            const bool comp = pending_tmp_compressed_;
            clear_pending();
            return write_vmu_stream(to, staged.data(), staged.size(), raw_sz, comp);
        }
        ByteBuffer bytes;
        sl_result r = read(from, bytes);
        if (r != SL_OK)
            return r;
        r = write_vmu_file(to, bytes.data(), bytes.size());
        if (r != SL_OK)
            return r;
        (void)remove(from);
        return SL_OK;
    }

    sl_result remove(const char* name) override {
        if (!name || !name[0])
            return SL_ERROR_INVALID_ARGUMENT;
        if (pending_tmp_valid_ && std::strcmp(name, pending_tmp_name_) == 0) {
            clear_pending();
            return SL_OK;
        }
        maple_device_t* devs[8];
        const int vmu_count = enum_vmu_devs(devs);
        char short_name[16];
        make_vmu_short_name(name, short_name, sizeof short_name);
        bool removed = false;
        for (int i = 0; i < vmu_count; ++i) {
            if (vmu_dev_has_entry(devs[i], short_name) && vmufs_delete(devs[i], short_name) == 0)
                removed = true;
        }
        return removed ? SL_OK : SL_ERROR_NOT_FOUND;
    }

    sl_result list(bool (*fn)(void* user, const char* name), void* user) override {
        maple_device_t* devs[8];
        const int vmu_count = enum_vmu_devs(devs);
        ByteBuffer names_buf;
        Vector<size_t> offsets;
        for (int i = 0; i < vmu_count; ++i) {
            maple_device_t* dev = devs[i];
            vmufs_mutex_lock();
            vmu_root_t root{};
            vmu_dir_t* dir = nullptr;
            uint16_t* fat = nullptr;
            if (vmufs_root_read(dev, &root) == 0) {
                const int dir_bytes = vmufs_dir_blocks(&root);
                const int fat_bytes = vmufs_fat_blocks(&root);
                dir = static_cast<vmu_dir_t*>(std::malloc(static_cast<size_t>(dir_bytes)));
                fat = static_cast<uint16_t*>(std::malloc(static_cast<size_t>(fat_bytes)));
                if (dir && fat && vmufs_dir_read(dev, &root, dir) == 0 && vmufs_fat_read(dev, &root, fat) == 0) {
                    const size_t entry_count = static_cast<size_t>(dir_bytes) / sizeof(vmu_dir_t);
                    for (size_t j = 0; j < entry_count; ++j) {
                        if (dir[j].filetype == 0 || std::memcmp(dir[j].filename, "SL_", 3) != 0)
                            continue;
                        char orig_name[SL_SAVE_NAME_MAX_LEN + 32];
                        if (read_vmu_entry_locked(dev, root, fat, dir[j], orig_name, sizeof orig_name, nullptr) !=
                            SL_OK)
                            continue;
                        const size_t off = names_buf.size();
                        if (names_buf.append(orig_name, std::strlen(orig_name) + 1))
                            (void)offsets.push_back(off);
                    }
                }
            }
            std::free(fat);
            std::free(dir);
            vmufs_mutex_unlock();
        }
        const char* base = reinterpret_cast<const char*>(names_buf.data());
        for (size_t off : offsets) {
            if (!fn(user, base + off))
                break;
        }
        return SL_OK;
    }

    sl_result read_prefix(const char* name, void* out, size_t cap, size_t* out_got) override {
        if (!name || !name[0] || !out || !out_got)
            return SL_ERROR_INVALID_ARGUMENT;
        *out_got = 0;
        maple_device_t* devs[8];
        const int vmu_count = enum_vmu_devs(devs);
        char short_name[16];
        make_vmu_short_name(name, short_name, sizeof short_name);
        for (int i = 0; i < vmu_count; ++i) {
            vmufs_mutex_lock();
            vmu_root_t root{};
            vmu_dir_t* dir = nullptr;
            uint16_t* fat = nullptr;
            sl_result r = SL_ERROR_NOT_FOUND;
            if (vmufs_root_read(devs[i], &root) == 0) {
                const int dir_bytes = vmufs_dir_blocks(&root);
                const int fat_bytes = vmufs_fat_blocks(&root);
                dir = static_cast<vmu_dir_t*>(std::malloc(static_cast<size_t>(dir_bytes)));
                fat = static_cast<uint16_t*>(std::malloc(static_cast<size_t>(fat_bytes)));
                if (dir && fat && vmufs_dir_read(devs[i], &root, dir) == 0 &&
                    vmufs_fat_read(devs[i], &root, fat) == 0) {
                    const int idx = vmufs_dir_find(&root, dir, short_name);
                    if (idx >= 0) {
                        const vmu_dir_t& ent = dir[idx];
                        const size_t total = size_t{ent.filesize} * 512u;
                        BlockReader reader{devs[i], fat, root.blk_cnt, ent.firstblk, ent.filesize, 512, {}};
                        uint8_t vms_hdr[128];
                        if (total >= 138 && reader.read(vms_hdr, sizeof vms_hdr)) {
                            const uint16_t icon_cnt = static_cast<uint16_t>(vms_hdr[0x40]) |
                                                      static_cast<uint16_t>(static_cast<uint16_t>(vms_hdr[0x41]) << 8);
                            const uint32_t data_len = static_cast<uint32_t>(vms_hdr[0x48]) |
                                                      (static_cast<uint32_t>(vms_hdr[0x49]) << 8) |
                                                      (static_cast<uint32_t>(vms_hdr[0x4A]) << 16) |
                                                      (static_cast<uint32_t>(vms_hdr[0x4B]) << 24);
                            const size_t icon_bytes = size_t{icon_cnt} * 512u;
                            uint8_t slvm_hdr[10];
                            if (data_len >= 10 && 128u + icon_bytes + size_t{data_len} <= total &&
                                (icon_bytes == 0 || reader.skip(icon_bytes)) &&
                                reader.read(slvm_hdr, sizeof slvm_hdr) && std::memcmp(slvm_hdr, slvm_magic, 4) == 0) {
                                const uint32_t raw_word = static_cast<uint32_t>(slvm_hdr[4]) |
                                                          (static_cast<uint32_t>(slvm_hdr[5]) << 8) |
                                                          (static_cast<uint32_t>(slvm_hdr[6]) << 16) |
                                                          (static_cast<uint32_t>(slvm_hdr[7]) << 24);
                                const bool compressed = (raw_word & flag_lz4) != 0;
                                const uint32_t orig_size = raw_word & ~flag_lz4;
                                const uint16_t name_len =
                                    static_cast<uint16_t>(slvm_hdr[8]) |
                                    static_cast<uint16_t>(static_cast<uint16_t>(slvm_hdr[9]) << 8);
                                if (size_t{10} + name_len <= size_t{data_len} && reader.skip(name_len)) {
                                    const size_t want = std::min(cap, static_cast<size_t>(orig_size));
                                    if (want == 0) {
                                        *out_got = 0;
                                        r = SL_OK;
                                    } else if (!compressed) {
                                        if (reader.read(out, want)) {
                                            *out_got = want;
                                            r = SL_OK;
                                        } else {
                                            r = SL_ERROR_IO;
                                        }
                                    } else {
                                        const size_t body_len = size_t{data_len} - (size_t{10} + name_len);
                                        uint8_t comp_buf[512];
                                        const size_t chunk = std::min(body_len, sizeof comp_buf);
                                        if (chunk > 0 && reader.read(comp_buf, chunk)) {
                                            const size_t got = package::lz4_decompress_prefix(
                                                comp_buf, chunk, static_cast<uint8_t*>(out), want);
                                            if (got == want || (got > 0 && chunk < body_len)) {
                                                *out_got = got;
                                                r = SL_OK;
                                            } else {
                                                r = SL_ERROR_IO;
                                            }
                                        } else {
                                            r = SL_ERROR_IO;
                                        }
                                    }
                                } else {
                                    r = SL_ERROR_IO;
                                }
                            }
                        }
                    }
                }
            }
            std::free(fat);
            std::free(dir);
            vmufs_mutex_unlock();
            if (r != SL_ERROR_NOT_FOUND)
                return r;
        }
        return SL_ERROR_NOT_FOUND;
    }

    sl_result write_two_parts(const char* name, const void* p0, size_t l0, const void* p1, size_t l1) override {
        if (!name || !name[0] || (!p0 && l0) || (!p1 && l1))
            return SL_ERROR_INVALID_ARGUMENT;
        const size_t raw_size = l0 + l1;
        if (raw_size > 0 && raw_size <= 0x7FFFFFFFu) {
            // Assemble into a transient contiguous buffer so LZ4 can compress GameCube saves (e.g. 64-90 KiB PSO
            // files) down to ~10-25 KiB before writing to the 200-block Maple VMU, then drop the uncompressed buffer
            // immediately. Fall back to uncompressed streaming only if RAM is too tight or the data is incompressible.
            ByteBuffer joined;
            if (joined.resize(raw_size)) {
                if (l0 > 0)
                    std::memcpy(joined.data(), p0, l0);
                if (l1 > 0)
                    std::memcpy(joined.data() + l0, p1, l1);
                const size_t max_comp =
                    std::min(package::lz4_compress_bound(raw_size), raw_size > 512 ? raw_size - 512 : raw_size);
                const size_t tries[4] = {std::min(max_comp, size_t{16384}), std::min(max_comp, size_t{32768}),
                                         std::min(max_comp, size_t{65536}), max_comp};
                for (int t = 0; t < 4; ++t) {
                    if (tries[t] == 0 || (t > 0 && tries[t] == tries[t - 1]))
                        continue;
                    ByteBuffer comp;
                    if (!comp.resize(tries[t]))
                        break;
                    const size_t csize = package::lz4_compress_block(joined.data(), raw_size, comp.data(), tries[t]);
                    if (csize > 0 && csize < raw_size) {
                        joined = ByteBuffer{};
                        return write_vmu_stream(name, comp.data(), csize, raw_size, true);
                    }
                }
            }
        }
        return write_vmu_stream_parts(name, static_cast<const uint8_t*>(p0), l0, static_cast<const uint8_t*>(p1), l1,
                                      raw_size, false);
    }

    sl_result sync() override { return SL_OK; }
    void destroy() override { mem_delete(this); }

  private:
    static constexpr uint8_t slvm_magic[4] = {'S', 'L', 'V', 'M'};
    static constexpr uint32_t flag_lz4 = 0x80000000u;

    struct BlockReader {
        maple_device_t* dev;
        const uint16_t* fat;
        uint16_t blk_cnt;
        uint16_t cur_blk;
        int blks_left;
        size_t pos_in_blk;
        uint8_t buf[512];

        bool advance_block(bool load_data) {
            if (blks_left <= 0 || cur_blk >= blk_cnt)
                return false;
            if (load_data && vmu_block_read(dev, cur_blk, buf) != 0)
                return false;
            cur_blk = fat[cur_blk];
            --blks_left;
            pos_in_blk = 0;
            return true;
        }

        bool skip(size_t n) {
            while (n > 0) {
                if (pos_in_blk < 512) {
                    const size_t take = std::min(n, size_t{512} - pos_in_blk);
                    pos_in_blk += take;
                    n -= take;
                } else if (n >= 512) {
                    if (!advance_block(false))
                        return false;
                    pos_in_blk = 512;
                    n -= 512;
                } else {
                    if (!advance_block(true))
                        return false;
                }
            }
            return true;
        }

        bool read(void* dst, size_t n) {
            auto* out = static_cast<uint8_t*>(dst);
            while (n > 0) {
                if (pos_in_blk >= 512) {
                    if (!advance_block(true))
                        return false;
                }
                const size_t take = std::min(n, size_t{512} - pos_in_blk);
                std::memcpy(out, buf + pos_in_blk, take);
                out += take;
                pos_in_blk += take;
                n -= take;
            }
            return true;
        }
    };

    void clear_pending() {
        pending_tmp_valid_ = false;
        pending_tmp_compressed_ = false;
        pending_tmp_direct_written_ = false;
        pending_tmp_raw_size_ = 0;
        pending_tmp_name_[0] = '\0';
        pending_tmp_data_ = ByteBuffer{};
    }

    int enum_vmu_devs(maple_device_t* out[8]) const {
        int count = 0;
        if (root_[0] == '/' && std::strncmp(root_, "/vmu/", 5) == 0 && root_[5] >= 'a' && root_[5] <= 'd' &&
            root_[6] >= '0' && root_[6] <= '5') {
            if (maple_device_t* pref = maple_enum_dev(root_[5] - 'a', root_[6] - '0')) {
                if (pref->info.functions & MAPLE_FUNC_MEMCARD)
                    out[count++] = pref;
            }
        }
        for (int idx = 0; idx < 8 && count < 8; ++idx) {
            maple_device_t* vmu = maple_enum_type(idx, MAPLE_FUNC_MEMCARD);
            if (!vmu)
                break;
            bool seen = false;
            for (int j = 0; j < count; ++j) {
                if (out[j] == vmu) {
                    seen = true;
                    break;
                }
            }
            if (!seen)
                out[count++] = vmu;
        }
        return count;
    }

    static void make_vmu_short_name(const char* name, char* out, size_t cap) {
        uint32_t h = 2166136261u;
        for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p; ++p)
            h = (h ^ *p) * 16777619u;
        std::snprintf(out, cap, "SL_%08X", static_cast<unsigned>(h));
    }

    static bool vmu_dev_has_entry(maple_device_t* dev, const char* short_name) {
        vmufs_mutex_lock();
        vmu_root_t root{};
        bool found = false;
        if (vmufs_root_read(dev, &root) == 0) {
            const int dir_bytes = vmufs_dir_blocks(&root);
            if (auto* dir = static_cast<vmu_dir_t*>(std::malloc(static_cast<size_t>(dir_bytes)))) {
                if (vmufs_dir_read(dev, &root, dir) == 0)
                    found = vmufs_dir_find(&root, dir, short_name) >= 0;
                std::free(dir);
            }
        }
        vmufs_mutex_unlock();
        return found;
    }

    static sl_result read_vmu_entry_locked(maple_device_t* dev, const vmu_root_t& root, const uint16_t* fat,
                                           const vmu_dir_t& ent, char* name_out, size_t name_cap,
                                           ByteBuffer* payload_out) {
        const size_t total = size_t{ent.filesize} * 512u;
        if (total < 138)
            return SL_ERROR_IO;
        BlockReader reader{dev, fat, root.blk_cnt, ent.firstblk, ent.filesize, 512, {}};
        uint8_t vms_hdr[128];
        if (!reader.read(vms_hdr, sizeof vms_hdr))
            return SL_ERROR_IO;
        const uint16_t icon_cnt =
            static_cast<uint16_t>(vms_hdr[0x40]) | static_cast<uint16_t>(static_cast<uint16_t>(vms_hdr[0x41]) << 8);
        const uint32_t data_len = static_cast<uint32_t>(vms_hdr[0x48]) | (static_cast<uint32_t>(vms_hdr[0x49]) << 8) |
                                  (static_cast<uint32_t>(vms_hdr[0x4A]) << 16) |
                                  (static_cast<uint32_t>(vms_hdr[0x4B]) << 24);
        const size_t icon_bytes = size_t{icon_cnt} * 512u;
        const size_t data_off = 128u + icon_bytes;
        if (data_len < 10 || data_off + size_t{data_len} > total)
            return SL_ERROR_IO;
        if (icon_bytes > 0 && !reader.skip(icon_bytes))
            return SL_ERROR_IO;
        uint8_t slvm_hdr[10];
        if (!reader.read(slvm_hdr, sizeof slvm_hdr) || std::memcmp(slvm_hdr, slvm_magic, 4) != 0)
            return SL_ERROR_IO;
        const uint32_t raw_word = static_cast<uint32_t>(slvm_hdr[4]) | (static_cast<uint32_t>(slvm_hdr[5]) << 8) |
                                  (static_cast<uint32_t>(slvm_hdr[6]) << 16) |
                                  (static_cast<uint32_t>(slvm_hdr[7]) << 24);
        const bool compressed = (raw_word & flag_lz4) != 0;
        const uint32_t orig_size = raw_word & ~flag_lz4;
        const uint16_t name_len =
            static_cast<uint16_t>(slvm_hdr[8]) | static_cast<uint16_t>(static_cast<uint16_t>(slvm_hdr[9]) << 8);
        if (size_t{10} + name_len > size_t{data_len} || name_len == 0 || name_len >= name_cap)
            return SL_ERROR_IO;
        if (!reader.read(name_out, name_len))
            return SL_ERROR_IO;
        name_out[name_len] = '\0';
        if (!payload_out)
            return SL_OK;
        const size_t body_len = size_t{data_len} - (size_t{10} + name_len);
        if (orig_size == 0) {
            payload_out->clear();
            return SL_OK;
        }
        if (compressed) {
            ByteBuffer comp;
            if (!comp.resize(body_len))
                return SL_ERROR_OUT_OF_MEMORY;
            if (!reader.read(comp.data(), body_len))
                return SL_ERROR_IO;
            if (!payload_out->resize(orig_size))
                return SL_ERROR_OUT_OF_MEMORY;
            if (!package::lz4_decompress_block(comp.data(), body_len, payload_out->data(), orig_size)) {
                payload_out->clear();
                return SL_ERROR_IO;
            }
            return SL_OK;
        }
        if (body_len != orig_size)
            return SL_ERROR_IO;
        if (!payload_out->resize(orig_size))
            return SL_ERROR_OUT_OF_MEMORY;
        if (!reader.read(payload_out->data(), orig_size)) {
            payload_out->clear();
            return SL_ERROR_IO;
        }
        return SL_OK;
    }

    static sl_result read_vmu_blocks(maple_device_t* dev, const char* short_name, char* name_out, size_t name_cap,
                                     ByteBuffer* payload_out) {
        vmufs_mutex_lock();
        vmu_root_t root{};
        vmu_dir_t* dir = nullptr;
        uint16_t* fat = nullptr;
        sl_result r = SL_ERROR_IO;
        if (vmufs_root_read(dev, &root) == 0) {
            const int dir_bytes = vmufs_dir_blocks(&root);
            const int fat_bytes = vmufs_fat_blocks(&root);
            dir = static_cast<vmu_dir_t*>(std::malloc(static_cast<size_t>(dir_bytes)));
            fat = static_cast<uint16_t*>(std::malloc(static_cast<size_t>(fat_bytes)));
            if (!dir || !fat) {
                r = SL_ERROR_OUT_OF_MEMORY;
            } else if (vmufs_dir_read(dev, &root, dir) == 0 && vmufs_fat_read(dev, &root, fat) == 0) {
                const int idx = vmufs_dir_find(&root, dir, short_name);
                if (idx < 0)
                    r = SL_ERROR_NOT_FOUND;
                else
                    r = read_vmu_entry_locked(dev, root, fat, dir[idx], name_out, name_cap, payload_out);
            }
        }
        std::free(fat);
        std::free(dir);
        vmufs_mutex_unlock();
        return r;
    }

    static void copy_four_slices(size_t offset, uint8_t* dst, size_t len, const uint8_t* s0, size_t l0,
                                 const uint8_t* s1, size_t l1, const uint8_t* s2, size_t l2, const uint8_t* s3,
                                 size_t l3) {
        std::memset(dst, 0, len);
        const uint8_t* ptrs[4] = {s0, s1, s2, s3};
        const size_t lens[4] = {l0, l1, l2, l3};
        size_t slice_start = 0;
        for (int k = 0; k < 4; ++k) {
            const size_t slice_end = slice_start + lens[k];
            if (offset < slice_end && offset + len > slice_start) {
                const size_t copy_start = std::max(offset, slice_start);
                const size_t copy_end = std::min(offset + len, slice_end);
                std::memcpy(dst + (copy_start - offset), ptrs[k] + (copy_start - slice_start), copy_end - copy_start);
            }
            slice_start = slice_end;
        }
    }

    static int write_vmu_blocks(maple_device_t* dev, const char* short_name, const uint8_t* vms_hdr, size_t vms_len,
                                const uint8_t* slvm_hdr, size_t slvm_len, const uint8_t* body0, size_t body0_len,
                                const uint8_t* body1, size_t body1_len) {
        const size_t total_bytes = vms_len + slvm_len + body0_len + body1_len;
        const int blocks_needed = std::max(1, static_cast<int>((total_bytes + 511u) / 512u));
        vmufs_mutex_lock();
        vmu_root_t root{};
        vmu_dir_t* dir = nullptr;
        uint16_t* fat = nullptr;
        int rv = -1;
        if (vmufs_root_read(dev, &root) == 0) {
            const int dir_bytes = vmufs_dir_blocks(&root);
            const int fat_bytes = vmufs_fat_blocks(&root);
            dir = static_cast<vmu_dir_t*>(std::malloc(static_cast<size_t>(dir_bytes)));
            fat = static_cast<uint16_t*>(std::malloc(static_cast<size_t>(fat_bytes)));
            if (dir && fat && vmufs_dir_read(dev, &root, dir) == 0 && vmufs_fat_read(dev, &root, fat) == 0) {
                const int existing = vmufs_dir_find(&root, dir, short_name);
                const int avail =
                    vmufs_fat_free(&root, fat) + (existing >= 0 ? static_cast<int>(dir[existing].filesize) : 0);
                if (avail < blocks_needed) {
                    rv = -7;
                } else {
                    bool ok = true;
                    if (existing >= 0 && vmufs_file_delete(&root, fat, dir, short_name) < 0)
                        ok = false;
                    if (ok && vmufs_dir_free(&root, dir) <= 0)
                        ok = false;
                    auto find_free = [&]() -> int {
                        for (int i = static_cast<int>(root.blk_cnt) - 1; i >= 0; --i) {
                            if (fat[i] == 0xfffcu)
                                return i;
                        }
                        return -1;
                    };
                    int curblk = ok ? find_free() : -1;
                    if (curblk < 0)
                        ok = false;
                    vmu_dir_t nd{};
                    if (ok) {
                        nd.filetype = 0x33;
                        nd.copyprotect = 0x00;
                        nd.firstblk = static_cast<uint16_t>(curblk);
                        const size_t fn_len = std::min(std::strlen(short_name), size_t{12});
                        std::memcpy(nd.filename, short_name, fn_len);
                        vmufs_dir_fill_time(&nd);
                        nd.filesize = static_cast<uint16_t>(blocks_needed);
                        nd.hdroff = 0;
                        nd.dirty = 1;
                    }
                    uint8_t blk[512];
                    for (int b = 0; ok && b < blocks_needed; ++b) {
                        copy_four_slices(static_cast<size_t>(b) * 512u, blk, sizeof blk, vms_hdr, vms_len, slvm_hdr,
                                         slvm_len, body0, body0_len, body1, body1_len);
                        if (vmu_block_write(dev, static_cast<uint16_t>(curblk), blk) != 0) {
                            ok = false;
                            break;
                        }
                        fat[curblk] = 0xfffau;
                        if (b + 1 < blocks_needed) {
                            const int next = find_free();
                            if (next < 0) {
                                ok = false;
                                break;
                            }
                            fat[curblk] = static_cast<uint16_t>(next);
                            curblk = next;
                        }
                    }
                    if (ok && vmufs_dir_add(&root, dir, &nd) == 0 && vmufs_fat_write(dev, &root, fat) == 0 &&
                        vmufs_dir_write(dev, &root, dir) == 0) {
                        rv = 0;
                    }
                }
            }
        }
        std::free(fat);
        std::free(dir);
        vmufs_mutex_unlock();
        return rv;
    }

    sl_result write_vmu_file(const char* name, const void* data, size_t size) {
        if (size > 0x7FFFFFFFu)
            return SL_ERROR_INVALID_ARGUMENT;
        const size_t name_len = std::strlen(name);
        if (name_len == 0 || name_len > 255)
            return SL_ERROR_INVALID_ARGUMENT;
        ByteBuffer comp;
        const uint8_t* body = static_cast<const uint8_t*>(data);
        size_t body_len = size;
        bool compressed = false;
        if (size > 0) {
            const size_t max_comp = std::min(package::lz4_compress_bound(size), size > 512 ? size - 512 : size);
            const size_t tries[4] = {std::min(max_comp, size_t{16384}), std::min(max_comp, size_t{32768}),
                                     std::min(max_comp, size_t{65536}), max_comp};
            for (int t = 0; t < 4 && !compressed; ++t) {
                if (tries[t] == 0 || (t > 0 && tries[t] == tries[t - 1]))
                    continue;
                if (!comp.resize(tries[t]))
                    break;
                const size_t csize = package::lz4_compress_block(body, size, comp.data(), tries[t]);
                if (csize > 0 && csize < size) {
                    body = comp.data();
                    body_len = csize;
                    compressed = true;
                }
            }
        }
        if (!compressed)
            comp = ByteBuffer{};
        return write_vmu_stream(name, body, body_len, size, compressed);
    }

    static uint16_t vmu_crc16_update(uint16_t crc, const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            crc ^= static_cast<uint16_t>(data[i]) << 8;
            for (int b = 0; b < 8; ++b)
                crc = (crc & 0x8000u) ? static_cast<uint16_t>((crc << 1) ^ 0x1021u) : static_cast<uint16_t>(crc << 1);
        }
        return crc;
    }

    sl_result write_vmu_stream(const char* name, const uint8_t* body, size_t body_len, size_t raw_size,
                               bool compressed) {
        return write_vmu_stream_parts(name, body, body_len, nullptr, 0, raw_size, compressed);
    }

    sl_result write_vmu_stream_parts(const char* name, const uint8_t* body0, size_t body0_len, const uint8_t* body1,
                                     size_t body1_len, size_t raw_size, bool compressed) {
        if (raw_size > 0x7FFFFFFFu)
            return SL_ERROR_INVALID_ARGUMENT;
        const size_t name_len = std::strlen(name);
        if (name_len == 0 || name_len > 255)
            return SL_ERROR_INVALID_ARGUMENT;

        // Build the 640-byte Dreamcast VMS header + 1-frame icon and the SLVM header on the stack and stream 512-byte
        // blocks directly to VMU flash — zero temporary heap duplication of 90+ KiB saves!
        static constexpr uint16_t vmu_icon_pal[16] = {
            0xF024, 0xF3AF, 0xFFFF, 0xF059, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        };
        static uint8_t vmu_icon_bmp[512];
        static bool vmu_icon_ready = false;
        if (!vmu_icon_ready) {
            for (int y = 0; y < 32; ++y) {
                for (int x = 0; x < 16; ++x) {
                    const int border = (y < 2 || y >= 30 || x < 1 || x >= 15);
                    const int ring = ((y - 16) * (y - 16) + (x * 2 - 16) * (x * 2 - 16) <= 100 &&
                                      (y - 16) * (y - 16) + (x * 2 - 16) * (x * 2 - 16) >= 49);
                    const uint8_t c = border ? 0x33u : (ring ? 0x11u : 0x00u);
                    vmu_icon_bmp[y * 16 + x] = c;
                }
            }
            vmu_icon_ready = true;
        }

        const size_t slvm_hdr_len = 10 + name_len;
        uint8_t slvm_hdr[10 + 256];
        std::memcpy(slvm_hdr, slvm_magic, 4);
        const uint32_t raw_word = static_cast<uint32_t>(raw_size) | (compressed ? flag_lz4 : 0u);
        slvm_hdr[4] = static_cast<uint8_t>(raw_word & 0xFFu);
        slvm_hdr[5] = static_cast<uint8_t>((raw_word >> 8) & 0xFFu);
        slvm_hdr[6] = static_cast<uint8_t>((raw_word >> 16) & 0xFFu);
        slvm_hdr[7] = static_cast<uint8_t>((raw_word >> 24) & 0xFFu);
        slvm_hdr[8] = static_cast<uint8_t>(name_len & 0xFFu);
        slvm_hdr[9] = static_cast<uint8_t>((name_len >> 8) & 0xFFu);
        std::memcpy(slvm_hdr + 10, name, name_len);

        const uint32_t data_len = static_cast<uint32_t>(slvm_hdr_len + body0_len + body1_len);
        const size_t pkg_len = 0x280u + size_t{data_len};
        uint8_t vms_hdr[0x280];
        std::memset(vms_hdr, 0, sizeof vms_hdr);
        std::memset(vms_hdr + 0x00, ' ', 16);
        std::memcpy(vms_hdr + 0x00, "SONARLIB SAVE", 13);
        std::memset(vms_hdr + 0x10, ' ', 32);
        std::memcpy(vms_hdr + 0x10, name, std::min(name_len, size_t{32}));
        std::memcpy(vms_hdr + 0x30, "SONARLIB", 8);
        vms_hdr[0x40] = 1; // icon_cnt = 1
        vms_hdr[0x48] = static_cast<uint8_t>(data_len & 0xFFu);
        vms_hdr[0x49] = static_cast<uint8_t>((data_len >> 8) & 0xFFu);
        vms_hdr[0x4A] = static_cast<uint8_t>((data_len >> 16) & 0xFFu);
        vms_hdr[0x4B] = static_cast<uint8_t>((data_len >> 24) & 0xFFu);
        std::memcpy(vms_hdr + 0x60, vmu_icon_pal, sizeof vmu_icon_pal);
        std::memcpy(vms_hdr + 0x80, vmu_icon_bmp, sizeof vmu_icon_bmp);

        uint16_t crc = vmu_crc16_update(0, vms_hdr, sizeof vms_hdr);
        crc = vmu_crc16_update(crc, slvm_hdr, slvm_hdr_len);
        if (body0_len > 0)
            crc = vmu_crc16_update(crc, body0, body0_len);
        if (body1_len > 0)
            crc = vmu_crc16_update(crc, body1, body1_len);
        vms_hdr[0x46] = static_cast<uint8_t>(crc & 0xFFu);
        vms_hdr[0x47] = static_cast<uint8_t>((crc >> 8) & 0xFFu);

        maple_device_t* devs[8];
        const int vmu_count = enum_vmu_devs(devs);
        char short_name[16];
        make_vmu_short_name(name, short_name, sizeof short_name);
        int order[8];
        int order_count = 0;
        int existing_idx = -1;
        for (int i = 0; i < vmu_count; ++i) {
            if (vmu_dev_has_entry(devs[i], short_name)) {
                existing_idx = i;
                break;
            }
        }
        if (existing_idx >= 0)
            order[order_count++] = existing_idx;
        for (int i = 0; i < vmu_count; ++i) {
            if (i != existing_idx)
                order[order_count++] = i;
        }

        for (int k = 0; k < order_count; ++k) {
            const int idx = order[k];
            if (write_vmu_blocks(devs[idx], short_name, vms_hdr, sizeof vms_hdr, slvm_hdr, slvm_hdr_len, body0,
                                 body0_len, body1, body1_len) == 0) {
                if (existing_idx >= 0 && existing_idx != idx)
                    (void)vmufs_delete(devs[existing_idx], short_name);
                SL_INFO("fs", "VMU save '%s' -> /vmu/%c%d/%s (%u B raw -> %u B VMU, %u blocks)", name,
                        'a' + devs[idx]->port, devs[idx]->unit, short_name, static_cast<unsigned>(raw_size),
                        static_cast<unsigned>(pkg_len), static_cast<unsigned>((pkg_len + 511) / 512));
                return SL_OK;
            }
        }
        SL_WARN("fs", "VMU save '%s' failed across %d VMU(s) (%u B VMU, %u blocks needed)", name, order_count,
                static_cast<unsigned>(pkg_len), static_cast<unsigned>((pkg_len + 511) / 512));
        return SL_ERROR_IO;
    }

    char root_[24] = {};
    char pending_tmp_name_[SL_SAVE_NAME_MAX_LEN + 32] = {};
    ByteBuffer pending_tmp_data_;
    size_t pending_tmp_raw_size_ = 0;
    bool pending_tmp_compressed_ = false;
    bool pending_tmp_direct_written_ = false;
    bool pending_tmp_valid_ = false;
};

bool find_dreamcast_vmu(char out[24]) {
    if (maple_device_t* vmu = maple_enum_type(0, MAPLE_FUNC_MEMCARD)) {
        std::snprintf(out, 24, "/vmu/%c%d", 'a' + vmu->port, vmu->unit);
        return true;
    }
    return false;
}
#endif

bool copy_id(char* out, const char* id) {
    if (!save::valid_section_id(id) || save::reserved_section_id(id))
        return false;
    std::memcpy(out, id, std::strlen(id) + 1);
    return true;
}

} // namespace

bool save_file_name(const char* name, uint32_t copy, PathBuf& out) {
    if (!out.assign(name) || !out.append_raw(extension))
        return false;
    if (copy == 0)
        return true;
    char suffix[16];
    std::snprintf(suffix, sizeof suffix, ".%u", static_cast<unsigned>(copy));
    return out.append_raw(suffix);
}

bool save_temp_name(const char* name, PathBuf& out) {
    return out.assign(name) && out.append_raw(extension) && out.append_raw(".tmp");
}

sl_result SaveStore::open(FileSystem& fs, const sl_save_store_desc* desc, SaveStore** out) {
    const sl_save_store_desc defaults{};
    if (!desc)
        desc = &defaults;
    if (!out || (desc->flags & ~(SL_SAVE_STORE_MEMORY | SL_SAVE_STORE_NO_BACKUPS)) ||
        desc->backups > SL_SAVE_MAX_BACKUPS || (desc->schema_count && !desc->schemas) ||
        (desc->migration_count && !desc->migrations))
        return SL_ERROR_INVALID_ARGUMENT;

    SaveStore* store = mem_new<SaveStore>();
    if (!store)
        return SL_ERROR_OUT_OF_MEMORY;
    store->backups_ = (desc->flags & SL_SAVE_STORE_NO_BACKUPS) ? 0 : (desc->backups ? desc->backups : default_backups);
    sl_result result = SL_OK;
    if (!store->schemas_.reserve(desc->schema_count) || !store->migrations_.reserve(desc->migration_count))
        result = SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; result == SL_OK && i < desc->schema_count; ++i) {
        Schema schema{};
        schema.version = desc->schemas[i].version;
        if (!copy_id(schema.section, desc->schemas[i].section)) {
            result = SL_ERROR_INVALID_ARGUMENT;
            break;
        }
        for (const Schema& other : store->schemas_) {
            if (std::strcmp(other.section, schema.section) == 0)
                result = SL_ERROR_INVALID_ARGUMENT;
        }
        (void)store->schemas_.push_back(schema); // reserved above
    }
    for (uint32_t i = 0; result == SL_OK && i < desc->migration_count; ++i) {
        const sl_save_migration& m = desc->migrations[i];
        Migration migration{};
        migration.from_version = m.from_version;
        migration.migrate = m.migrate;
        migration.user = m.user;
        if (!m.migrate || !copy_id(migration.section, m.section) || m.from_version == UINT32_MAX) {
            result = SL_ERROR_INVALID_ARGUMENT;
            break;
        }
        (void)store->migrations_.push_back(migration);
    }

    if (result == SL_OK) {
        if (desc->flags & SL_SAVE_STORE_MEMORY) {
            store->storage_ = mem_new<MemoryStorage>();
            if (!store->storage_)
                result = SL_ERROR_OUT_OF_MEMORY;
        } else {
#if defined(SL_PLATFORM_DREAMCAST)
            char vmu_root[24];
            if (!desc->path && find_dreamcast_vmu(vmu_root)) {
                store->backups_ = 0; // conserve 200-block VMU space
                store->storage_ = mem_new<DreamcastVmuStorage>(vmu_root);
                if (!store->storage_)
                    result = SL_ERROR_OUT_OF_MEMORY;
                else
                    SL_INFO("fs", "save store using Dreamcast VMU at %s (LZ4-compressed)", vmu_root);
            } else
#endif
            {
                const char* path = desc->path ? desc->path : "user:saves";
                PathBuf dir;
                result = fs.create_directory(path);
                if (result == SL_OK)
                    result = fs.host_path(path, dir);
                if (result == SL_OK) {
                    store->storage_ = mem_new<HostStorage>(dir);
                    if (!store->storage_)
                        result = SL_ERROR_OUT_OF_MEMORY;
                }
            }
        }
    }
    if (result != SL_OK) {
        store->destroy();
        return result;
    }
    *out = store;
    return SL_OK;
}

SaveStore::~SaveStore() {
    if (storage_)
        storage_->destroy();
}

void SaveStore::destroy() { mem_delete(this); }

sl_result SaveStore::read_newest(const char* name, ByteBuffer& bytes, save::Decoded& decoded, Copy& copy) {
    copy = {};
    bool any = false;
    for (uint32_t i = 0; i <= backups_; ++i) {
        PathBuf file;
        if (!save_file_name(name, i, file))
            return SL_ERROR_INVALID_ARGUMENT;
        sl_result result = storage_->read(file.c_str(), bytes);
        if (result == SL_ERROR_NOT_FOUND)
            continue;
        any = true;
        if (result == SL_OK)
            result = save::decode(bytes.data(), bytes.size(), decoded);
        if (result == SL_OK) {
            copy.source = i;
            return SL_OK;
        }
        // A newer build's save is not damaged: falling back to an older copy would silently lose progress.
        if (result == SL_ERROR_VERSION_MISMATCH || result == SL_ERROR_OUT_OF_MEMORY)
            return result;
        SL_WARN("fs", "save %s: copy %u is damaged (%s)", name, i, sl_result_string(result));
        ++copy.damaged;
    }
    bytes.clear();
    return any ? SL_ERROR_IO : SL_ERROR_NOT_FOUND;
}

sl_result SaveStore::commit(const char* name, const ByteBuffer& bytes, bool keep_backups) {
    PathBuf temp;
    PathBuf current;
    if (!save_temp_name(name, temp) || !save_file_name(name, 0, current))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_result result = storage_->write_synced(temp.c_str(), bytes.data(), bytes.size());
    if (result != SL_OK)
        return result;
    if (crash_ == CrashPoint::after_temp)
        return SL_ERROR_IO;

    if (backups_ > 0) {
        ByteBuffer previous;
        save::Decoded decoded;
        result = storage_->read(current.c_str(), previous);
        // A newer build's save is kept too, even by a write that continues a save: it is not damaged, only unreadable
        // here.
        const sl_result state = result == SL_OK ? save::decode(previous.data(), previous.size(), decoded) : result;
        if ((state == SL_OK && !keep_backups) || state == SL_ERROR_VERSION_MISMATCH) {
            for (uint32_t i = backups_; i > 1; --i) {
                PathBuf from;
                PathBuf to;
                if (!save_file_name(name, i - 1, from) || !save_file_name(name, i, to))
                    return SL_ERROR_INVALID_ARGUMENT;
                result = storage_->rename(from.c_str(), to.c_str());
                if (result != SL_OK && result != SL_ERROR_NOT_FOUND)
                    return result;
            }
            PathBuf first;
            if (!save_file_name(name, 1, first))
                return SL_ERROR_INVALID_ARGUMENT;
            result = storage_->write_synced(first.c_str(), previous.data(), previous.size());
            if (result != SL_OK)
                return result;
        } else if (result != SL_OK && result != SL_ERROR_NOT_FOUND) {
            return result;
        }
    }
    if (crash_ == CrashPoint::after_backup)
        return SL_ERROR_IO;

    result = storage_->rename(temp.c_str(), current.c_str());
    if (result != SL_OK)
        return result;
    return storage_->sync();
}

sl_result SaveStore::write(const sl_save_write_desc& desc) {
    if (!save::valid_save_name(desc.name) || (desc.flags & ~uint64_t{SL_SAVE_WRITE_KEEP_BACKUPS}))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(mutex_);
#if defined(SL_PLATFORM_DREAMCAST)
    if (backups_ == 0 && crash_ == CrashPoint::none && desc.section_count == 1 && desc.sections &&
        (!desc.metadata || !desc.metadata->image_rgba8)) {
        // On Dreamcast VMU (no backups), read only the 64-byte save header prefix (1 Maple block instead of the full
        // 80-90 KiB file) and stream header + payload directly without a 180 KiB temporary heap spike.
        PathBuf current;
        if (!save_file_name(desc.name, 0, current))
            return SL_ERROR_INVALID_ARGUMENT;
        uint64_t fb_seq = 1;
        uint8_t hdr[save::header_size];
        size_t got = 0;
        const sl_result pr = storage_->read_prefix(current.c_str(), hdr, sizeof hdr, &got);
        if (pr == SL_OK && got == sizeof hdr && std::memcmp(hdr, save::magic, sizeof save::magic) == 0 &&
            sl_load_le64(hdr + 56) == sl_hash_xxh3(hdr, 56, 0)) {
            fb_seq = sl_load_le64(hdr + 32) + 1;
        }
        ByteBuffer prefix;
        const sl_result er = save::encode_single_prefix(desc, fb_seq, prefix);
        if (er != SL_OK)
            return er;
        const sl_result wr = storage_->write_two_parts(current.c_str(), prefix.data(), prefix.size(),
                                                       desc.sections[0].data, desc.sections[0].size);
        if (wr != SL_ERROR_UNSUPPORTED)
            return wr == SL_OK ? storage_->sync() : wr;
    }
#endif
    ByteBuffer bytes;
    save::Decoded decoded;
    Copy copy;
    const sl_result found = read_newest(desc.name, bytes, decoded, copy);
    if (found != SL_OK && found != SL_ERROR_NOT_FOUND && found != SL_ERROR_IO && found != SL_ERROR_VERSION_MISMATCH)
        return found;
    const uint64_t sequence = found == SL_OK ? decoded.sequence + 1 : 1;
    const sl_result result = save::encode(desc, sequence, bytes);
    if (result != SL_OK)
        return result;
    return commit(desc.name, bytes, desc.flags & SL_SAVE_WRITE_KEEP_BACKUPS);
}

sl_result SaveStore::import(const char* name, const void* data, size_t size) {
    if (!save::valid_save_name(name) || (!data && size))
        return SL_ERROR_INVALID_ARGUMENT;
    ByteBuffer bytes;
    save::Decoded decoded;
    if (!bytes.assign(data, size))
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result result = save::decode(bytes.data(), bytes.size(), decoded);
    if (result != SL_OK)
        return result == SL_ERROR_IO ? SL_ERROR_INVALID_ARGUMENT : result;
    std::lock_guard lock(mutex_);
    return commit(name, bytes);
}

sl_result SaveStore::migrate(LoadedSave& save, uint32_t* migrated) {
    *migrated = 0;
    for (sl_save_section& section : save.sections) {
        const Schema* schema = nullptr;
        for (const Schema& s : schemas_) {
            if (std::strcmp(s.section, section.id) == 0)
                schema = &s;
        }
        if (!schema || section.version == schema->version)
            continue;
        if (section.version > schema->version) {
            SL_WARN("fs", "save section %s is version %u, newer than this build's %u", section.id, section.version,
                    schema->version);
            return SL_ERROR_VERSION_MISMATCH;
        }
        while (section.version < schema->version) {
            const Migration* step = nullptr;
            for (const Migration& m : migrations_) {
                if (m.from_version == section.version && std::strcmp(m.section, section.id) == 0)
                    step = &m;
            }
            if (!step) {
                SL_WARN("fs", "save section %s has no migration from version %u", section.id, section.version);
                return SL_ERROR_VERSION_MISMATCH;
            }
            sl_save_buffer* out = save.migrated.emplace_back();
            if (!out)
                return SL_ERROR_OUT_OF_MEMORY;
            const sl_result result = step->migrate(step->user, section.data, section.size, out);
            if (result != SL_OK)
                return result;
            section.data = out->bytes.data();
            section.size = out->bytes.size();
            ++section.version;
        }
        ++*migrated;
    }
    return SL_OK;
}

sl_result SaveStore::load(const char* name, LoadedSave** out, sl_save_info* info) {
    if (!save::valid_save_name(name) || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    LoadedSave* save = mem_new<LoadedSave>();
    if (!save)
        return SL_ERROR_OUT_OF_MEMORY;
    Copy copy;
    sl_result result;
    {
        std::lock_guard lock(mutex_);
        result = read_newest(name, save->file, save->decoded, copy);
    }
    if (result == SL_OK && !save->sections.reserve(save->decoded.sections.size()))
        result = SL_ERROR_OUT_OF_MEMORY;
    if (result == SL_OK) {
        for (const save::DecodedSection& s : save->decoded.sections) {
            if (!save::reserved_section_id(s.id))
                (void)save->sections.push_back(sl_save_section{s.id, s.version, s.data, s.size}); // reserved above
        }
    }
    uint32_t migrated = 0;
    if (result == SL_OK) {
        // Migrations are the game's code: run them outside the store's lock. Nothing else touches this save yet.
        // The schemas and migrations never change after open.
        result = migrate(*save, &migrated);
    }
    if (info) {
        *info = {};
        info->source = copy.source;
        info->damaged_copies = copy.damaged;
        info->migrated_sections = migrated;
        info->sequence = result == SL_OK ? save->decoded.sequence : 0;
    }
    if (result != SL_OK) {
        mem_delete(save);
        return result;
    }
    *out = save;
    return SL_OK;
}

sl_result SaveStore::remove(const char* name) {
    if (!save::valid_save_name(name))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(mutex_);
    bool any = false;
    // Every copy a store with the most backups could have left, so a store opened with fewer still cleans up.
    for (uint32_t i = 0; i <= SL_SAVE_MAX_BACKUPS + 1; ++i) {
        PathBuf file;
        if (!(i <= SL_SAVE_MAX_BACKUPS ? save_file_name(name, i, file) : save_temp_name(name, file)))
            return SL_ERROR_INVALID_ARGUMENT;
        const sl_result result = storage_->remove(file.c_str());
        if (result == SL_OK)
            any = any || i <= SL_SAVE_MAX_BACKUPS;
        else if (result != SL_ERROR_NOT_FOUND)
            return result;
    }
    if (!any)
        return SL_ERROR_NOT_FOUND;
    return storage_->sync();
}

sl_result SaveStore::list(sl_save_list_fn fn, void* user) {
    if (!fn)
        return SL_ERROR_INVALID_ARGUMENT;
    struct Names {
        ByteBuffer bytes;
        Vector<size_t> offsets;
        bool out_of_memory = false;
        static bool visit(void* self, const char* file) {
            auto& n = *static_cast<Names*>(self);
            const size_t size = std::strlen(file);
            const size_t ext = sizeof extension - 1;
            if (size <= ext || std::strcmp(file + size - ext, extension) != 0)
                return true;
            char name[SL_SAVE_NAME_MAX_LEN + 1];
            if (size - ext > SL_SAVE_NAME_MAX_LEN)
                return true;
            std::memcpy(name, file, size - ext);
            name[size - ext] = '\0';
            if (!save::valid_save_name(name))
                return true;
            const size_t offset = n.bytes.size();
            if (!n.bytes.append(name, size - ext + 1) || !n.offsets.push_back(offset)) {
                n.out_of_memory = true;
                return false;
            }
            return true;
        }
    } names;
    {
        std::lock_guard lock(mutex_);
        const sl_result result = storage_->list(&Names::visit, &names);
        if (names.out_of_memory)
            return SL_ERROR_OUT_OF_MEMORY;
        if (result != SL_OK)
            return result;
    }
    const char* base = reinterpret_cast<const char*>(names.bytes.data());
    std::sort(names.offsets.begin(), names.offsets.end(),
              [&](size_t a, size_t b) { return std::strcmp(base + a, base + b) < 0; });
    for (size_t offset : names.offsets) {
        if (fn(user, base + offset))
            break;
    }
    return SL_OK;
}

sl_result SaveStore::export_save(const char* name, void* buffer, size_t capacity, size_t* size) {
    if (!save::valid_save_name(name) || !size)
        return SL_ERROR_INVALID_ARGUMENT;
    *size = 0;
    ByteBuffer bytes;
    save::Decoded decoded;
    Copy copy;
    {
        std::lock_guard lock(mutex_);
        const sl_result result = read_newest(name, bytes, decoded, copy);
        if (result != SL_OK)
            return result;
    }
    *size = bytes.size();
    if (!buffer)
        return SL_OK;
    if (capacity < bytes.size())
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(buffer, bytes.data(), bytes.size());
    return SL_OK;
}

} // namespace sonar::fs
