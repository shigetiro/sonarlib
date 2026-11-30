// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/save_store.hpp"

#include "fs/host_io.hpp"

#include <sonar/log.h>

#include <algorithm>
#include <cstdio>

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
    ByteBuffer bytes;
    save::Decoded decoded;
    Copy copy;
    const sl_result found = read_newest(desc.name, bytes, decoded, copy);
    if (found != SL_OK && found != SL_ERROR_NOT_FOUND && found != SL_ERROR_IO && found != SL_ERROR_VERSION_MISMATCH)
        return found;
    const uint64_t sequence = found == SL_OK ? decoded.sequence + 1 : 1;
    const sl_result result = save::encode(desc, sequence, bytes);
    return result == SL_OK ? commit(desc.name, bytes, desc.flags & SL_SAVE_WRITE_KEEP_BACKUPS) : result;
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
