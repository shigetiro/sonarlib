// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/file_system.hpp"

#include "fs/host_io.hpp"
#include "fs/package_format.hpp"

#include <sonar/log.h>
#include <sonar/base/config.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <system_error>

namespace sonar::fs {
namespace {

constexpr unsigned default_io_threads = 2;
constexpr unsigned max_io_threads = 64;

// Names gathered from every layer of a directory, then sorted and merged.
struct ListedName {
    size_t offset; // into the name bytes, NUL-terminated there
    size_t size;
    uint32_t layer; // 0 is the newest
    bool is_directory;
};

struct ListCollector {
    ByteBuffer names;
    Vector<ListedName> entries;
    uint32_t layer = 0;
    bool out_of_memory = false;

    static bool visit(void* user, const char* name, bool is_directory) {
        auto& self = *static_cast<ListCollector*>(user);
        const size_t size = std::strlen(name);
        const size_t offset = self.names.size();
        if (!self.names.append(name, size + 1) ||
            !self.entries.push_back(ListedName{offset, size, self.layer, is_directory})) {
            self.out_of_memory = true;
            return false;
        }
        return true;
    }
};

int compare_names(const char* a, size_t a_size, const char* b, size_t b_size, bool fold) {
    const size_t n = a_size < b_size ? a_size : b_size;
    for (size_t i = 0; i < n; ++i) {
        const auto ca = static_cast<unsigned char>(fold ? fold_ascii(a[i]) : a[i]);
        const auto cb = static_cast<unsigned char>(fold ? fold_ascii(b[i]) : b[i]);
        if (ca != cb)
            return ca < cb ? -1 : 1;
    }
    return a_size == b_size ? 0 : (a_size < b_size ? -1 : 1);
}

} // namespace

bool IdQueue::push(uint32_t id) {
    // Reclaim the popped prefix before growing.
    if (head_ > 0 && items_.size() == items_.capacity()) {
        const size_t live = size();
        for (size_t i = 0; i < live; ++i)
            items_[i] = items_[head_ + i];
        (void)items_.resize(live); // shrinking never fails
        head_ = 0;
    }
    return items_.push_back(id);
}

void IdQueue::pop() {
    SL_ASSERT(!empty());
    if (++head_ == items_.size()) {
        items_.clear();
        head_ = 0;
    }
}

FileSystem& global_file_system() {
    static FileSystem instance;
    return instance;
}

sl_result FileSystem::start(const sl_fs_desc* desc) {
    if (running())
        return SL_ERROR_ALREADY_INITIALIZED;
    const sl_fs_desc defaults{};
    if (!desc)
        desc = &defaults;
    sl_result result =
        compute_user_dirs(desc->org_name, desc->app_name ? desc->app_name : "sonarlib", desc->user_root, user_dirs_);
    if (result != SL_OK)
        return result;

    unsigned threads = desc->io_threads ? desc->io_threads : default_io_threads;
    if (threads > max_io_threads)
        threads = max_io_threads;
    if (!ready_.reserve(64))
        return SL_ERROR_OUT_OF_MEMORY;
    threads_ = mem_alloc_array<std::thread>(threads);
    if (!threads_)
        return SL_ERROR_OUT_OF_MEMORY;
    thread_capacity_ = threads;
    {
        std::lock_guard lock(req_mutex_);
        stopping_ = false;
    }
    for (thread_count_ = 0; thread_count_ < threads; ++thread_count_) {
        try {
            new (&threads_[thread_count_]) std::thread([this] { worker_main(); });
        } catch (const std::system_error& e) {
            SL_WARN("fs", "started %u of %u I/O threads: %s", thread_count_, threads, e.what());
            break;
        }
    }
    running_.store(true, std::memory_order_release);
    if (thread_count_ == 0) {
        stop();
        return SL_ERROR_UNSUPPORTED;
    }

    if (!(desc->flags & SL_FS_INIT_NO_USER_MOUNT)) {
        result = host_create_directories(user_dirs_.saves.c_str());
        sl_mount user{};
        if (result == SL_OK) {
            const sl_mount_desc mount_desc{.name = "user",
                                           .host_path = user_dirs_.data.c_str(),
                                           .flags = SL_MOUNT_WRITABLE | SL_MOUNT_CREATE,
                                           .importer = nullptr,
                                           .importer_version = 0};
            result = mount(&mount_desc, &user);
        }
        sl_mount config{};
        if (result == SL_OK) {
            const sl_mount_desc mount_desc{.name = "config",
                                           .host_path = user_dirs_.config.c_str(),
                                           .flags = SL_MOUNT_WRITABLE | SL_MOUNT_CREATE,
                                           .importer = nullptr,
                                           .importer_version = 0};
            result = mount(&mount_desc, &config);
        }
        if (result != SL_OK) {
            SL_ERROR("fs", "cannot create or mount the user directories: %s", sl_result_string(result));
            stop();
            return result;
        }
    }
    return SL_OK;
}

void FileSystem::stop() {
    if (!running() && !threads_)
        return;
    {
        std::lock_guard lock(req_mutex_);
        stopping_ = true;
        runner_ = {};
    }
    work_cv_.notify_all();
    for (unsigned i = 0; i < thread_count_; ++i) {
        threads_[i].join();
        threads_[i].~thread();
    }
    mem_free_array(threads_, thread_capacity_);
    threads_ = nullptr;
    thread_count_ = 0;
    thread_capacity_ = 0;

    {
        std::lock_guard lock(req_mutex_);
        requests_.clear();
        work_.reset();
        tick_queue_.reset();
        interrupt_queue_.reset();
        ready_.reset();
        posting_ = false;
    }
    std::lock_guard lock(mutex_);
    uint32_t leaked = 0;
    files_.for_each([&](uint32_t, OpenFile& file) {
        file.file->destroy();
        ++leaked;
    });
    files_.clear();
    if (leaked)
        SL_WARN("fs", "%u files were still open at shutdown", leaked);
    mounts_.for_each([](uint32_t, Mount& m) { m.backend->destroy(); });
    mounts_.clear();
    mount_order_.reset();
    running_.store(false, std::memory_order_release);
}

void FileSystem::set_time(TimeSource time, bool deterministic) {
    std::lock_guard lock(req_mutex_);
    time_ = time;
    deterministic_ = deterministic;
}

void FileSystem::set_interrupt_runner(InterruptRunner runner) {
    std::lock_guard lock(req_mutex_);
    runner_ = runner.post ? runner : InterruptRunner{};
}

// ---- Mounts ----

FileSystem::Mount* FileSystem::newest_layer(const char* name, bool writable_only, uint32_t* id_out) {
    for (size_t i = mount_order_.size(); i-- > 0;) {
        Mount* m = mounts_.get(mount_order_[i]);
        if (m && std::strcmp(m->name, name) == 0 && (!writable_only || (m->flags & SL_MOUNT_WRITABLE))) {
            if (id_out)
                *id_out = mount_order_[i];
            return m;
        }
    }
    return nullptr;
}

bool FileSystem::has_layer(const char* name) { return newest_layer(name, false) != nullptr; }

sl_result FileSystem::mount(const sl_mount_desc* desc, sl_mount* out) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!desc || !out || !valid_mount_name(desc->name) || !desc->host_path ||
        (desc->flags & ~(SL_MOUNT_WRITABLE | SL_MOUNT_CASE_INSENSITIVE | SL_MOUNT_CREATE | SL_MOUNT_PACKAGE)))
        return SL_ERROR_INVALID_ARGUMENT;
    const bool case_insensitive = (desc->flags & SL_MOUNT_CASE_INSENSITIVE) != 0;
    MountBackend* backend = nullptr;
    sl_result result = SL_OK;
    if (desc->flags & SL_MOUNT_PACKAGE) {
        if ((desc->flags & (SL_MOUNT_WRITABLE | SL_MOUNT_CREATE)) || !package::valid_importer_id(desc->importer))
            return SL_ERROR_INVALID_ARGUMENT;
        result =
            create_package_backend(desc->host_path, case_insensitive, desc->importer, desc->importer_version, &backend);
    } else {
        result = create_host_backend(desc->host_path, case_insensitive, (desc->flags & SL_MOUNT_CREATE) != 0, &backend);
    }
    if (result != SL_OK)
        return result;
    return mount_backend(desc->name, backend, desc->flags & ~SL_MOUNT_PACKAGE, out);
}

sl_result FileSystem::mount_backend(const char* name, MountBackend* backend, uint32_t flags, sl_mount* out) {
    if (!backend)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = add_mount(name, backend, flags, out);
    if (result != SL_OK)
        backend->destroy();
    return result;
}

sl_result FileSystem::mount_user_backend(const char* name, const sl_mount_backend* calls, uint32_t flags,
                                         sl_mount* out) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!calls)
        return SL_ERROR_INVALID_ARGUMENT;
    if (flags & ~(SL_MOUNT_WRITABLE | SL_MOUNT_CASE_INSENSITIVE)) {
        SL_ERROR("fs", "sl_fs_mount_backend: flags 0x%x are not SL_MOUNT_WRITABLE or SL_MOUNT_CASE_INSENSITIVE",
                 static_cast<unsigned>(flags & ~(SL_MOUNT_WRITABLE | SL_MOUNT_CASE_INSENSITIVE)));
        return SL_ERROR_INVALID_ARGUMENT;
    }
    MountBackend* backend = nullptr;
    sl_result result = create_user_backend(*calls, &backend);
    if (result != SL_OK)
        return result;
    result = add_mount(name, backend, flags, out);
    if (result != SL_OK)
        discard_user_backend(backend);
    return result;
}

sl_result FileSystem::add_mount(const char* name, MountBackend* backend, uint32_t flags, sl_mount* out) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !valid_mount_name(name) || (flags & ~(SL_MOUNT_WRITABLE | SL_MOUNT_CASE_INSENSITIVE | SL_MOUNT_CREATE)))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(mutex_);
    Mount m{};
    std::memcpy(m.name, name, std::strlen(name) + 1);
    m.backend = backend;
    m.flags = flags;
    const uint32_t id = mounts_.create(m);
    if (!id || !mount_order_.push_back(id)) {
        if (id)
            mounts_.destroy(id);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    out->id = id;
    return SL_OK;
}

sl_result FileSystem::mounted_packages(Vector<MountedPackage>& out) {
    out.clear();
    std::lock_guard lock(mutex_);
    for (const uint32_t id : mount_order_) {
        const Mount* m = mounts_.get(id);
        PackageInfo info;
        if (!m || !m->backend->package_info(info))
            continue;
        MountedPackage* package = out.emplace_back();
        if (!package)
            return SL_ERROR_OUT_OF_MEMORY;
        *package = {};
        std::memcpy(package->name, m->name, sizeof package->name);
        std::snprintf(package->importer, sizeof package->importer, "%s", info.importer);
        package->importer_version = info.importer_version;
        package->tables_hash = info.tables_hash;
    }
    return SL_OK;
}

sl_result FileSystem::unmount(sl_mount mount) {
    std::lock_guard lock(mutex_);
    Mount* m = mounts_.get(mount);
    if (!m)
        return SL_ERROR_INVALID_ARGUMENT;
    if (m->open_files)
        return SL_ERROR_BUSY;
    for (size_t i = 0; i < mount_order_.size(); ++i) {
        if (mount_order_[i] == mount.id) {
            mount_order_.erase(i);
            break;
        }
    }
    m->backend->destroy();
    mounts_.destroy(mount);
    return SL_OK;
}

// ---- Files ----

sl_result FileSystem::open(const char* path, uint32_t flags, sl_file* out) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || (flags & ~SL_FS_OPEN_WRITE))
        return SL_ERROR_INVALID_ARGUMENT;
    VirtualPath vp;
    sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    if (vp.rel_size == 0)
        return SL_ERROR_INVALID_ARGUMENT; // the mount's root is a directory

    // Held across the backend's open: opens are rare next to reads, which hold the lock only to find the file.
    std::lock_guard lock(mutex_);
    BackendFile* file = nullptr;
    uint32_t mount_id = 0;
    Mount* opened = nullptr;
    if (flags & SL_FS_OPEN_WRITE) {
        opened = newest_layer(vp.mount, true, &mount_id);
        if (!opened)
            return has_layer(vp.mount) ? SL_ERROR_UNSUPPORTED : SL_ERROR_NOT_FOUND;
        result = opened->backend->open(vp.rel, flags, &file);
    } else {
        result = SL_ERROR_NOT_FOUND;
        for (size_t i = mount_order_.size(); i-- > 0;) {
            Mount* m = mounts_.get(mount_order_[i]);
            if (!m || std::strcmp(m->name, vp.mount) != 0)
                continue;
            result = m->backend->open(vp.rel, flags, &file);
            if (result != SL_ERROR_NOT_FOUND) {
                opened = m;
                mount_id = mount_order_[i];
                break;
            }
        }
    }
    if (result != SL_OK)
        return result;
    const uint32_t id = files_.create();
    if (!id) {
        file->destroy();
        return SL_ERROR_OUT_OF_MEMORY;
    }
    OpenFile* f = files_.get(id);
    f->file = file;
    f->mount_id = mount_id;
    ++opened->open_files;
    out->id = id;
    return SL_OK;
}

FileSystem::OpenFile* FileSystem::use(sl_file file) {
    std::lock_guard lock(mutex_);
    OpenFile* f = files_.get(file);
    if (f)
        f->users.fetch_add(1, std::memory_order_relaxed);
    return f;
}

sl_result FileSystem::close(sl_file file) {
    std::lock_guard lock(mutex_);
    OpenFile* f = files_.get(file);
    if (!f)
        return SL_ERROR_INVALID_ARGUMENT;
    if (f->pending || f->users.load(std::memory_order_acquire))
        return SL_ERROR_BUSY;
    if (Mount* m = mounts_.get(f->mount_id))
        --m->open_files;
    f->file->destroy();
    files_.destroy(file);
    return SL_OK;
}

sl_result FileSystem::read(sl_file file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read) {
    if (bytes_read)
        *bytes_read = 0;
    if (!buffer && size)
        return SL_ERROR_INVALID_ARGUMENT;
    OpenFile* f = use(file);
    if (!f)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = f->file->read_at(offset, buffer, size, bytes_read);
    unuse(f);
    return result;
}

sl_result FileSystem::write(sl_file file, uint64_t offset, const void* data, size_t size) {
    if (!data && size)
        return SL_ERROR_INVALID_ARGUMENT;
    OpenFile* f = use(file);
    if (!f)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = f->file->write_at(offset, data, size);
    unuse(f);
    return result;
}

sl_result FileSystem::size(sl_file file, uint64_t* size) {
    if (!size)
        return SL_ERROR_INVALID_ARGUMENT;
    OpenFile* f = use(file);
    if (!f)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = f->file->size(size);
    unuse(f);
    return result;
}

sl_result FileSystem::stat(const char* path, sl_file_info* info) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!info)
        return SL_ERROR_INVALID_ARGUMENT;
    VirtualPath vp;
    sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    std::lock_guard lock(mutex_);
    result = SL_ERROR_NOT_FOUND;
    for (size_t i = mount_order_.size(); i-- > 0 && result == SL_ERROR_NOT_FOUND;) {
        Mount* m = mounts_.get(mount_order_[i]);
        if (m && std::strcmp(m->name, vp.mount) == 0)
            result = m->backend->stat(vp.rel, info);
    }
    return result;
}

sl_result FileSystem::remove(const char* path) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    VirtualPath vp;
    const sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    if (vp.rel_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(mutex_);
    Mount* m = newest_layer(vp.mount, true);
    if (!m)
        return has_layer(vp.mount) ? SL_ERROR_UNSUPPORTED : SL_ERROR_NOT_FOUND;
    return m->backend->remove(vp.rel);
}

sl_result FileSystem::create_directory(const char* path) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    VirtualPath vp;
    const sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    std::lock_guard lock(mutex_);
    Mount* m = newest_layer(vp.mount, true);
    if (!m)
        return has_layer(vp.mount) ? SL_ERROR_UNSUPPORTED : SL_ERROR_NOT_FOUND;
    return m->backend->create_directory(vp.rel);
}

sl_result FileSystem::write_atomic(const char* path, const void* data, size_t size) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!data && size)
        return SL_ERROR_INVALID_ARGUMENT;
    VirtualPath vp;
    const sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    if (vp.rel_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(mutex_);
    Mount* m = newest_layer(vp.mount, true);
    if (!m)
        return has_layer(vp.mount) ? SL_ERROR_UNSUPPORTED : SL_ERROR_NOT_FOUND;
    return m->backend->write_atomic(vp.rel, data, size);
}

sl_result FileSystem::host_path(const char* path, PathBuf& out) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    VirtualPath vp;
    const sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    std::lock_guard lock(mutex_);
    Mount* m = newest_layer(vp.mount, true);
    if (!m)
        return has_layer(vp.mount) ? SL_ERROR_UNSUPPORTED : SL_ERROR_NOT_FOUND;
    return m->backend->host_path(vp.rel, out);
}

sl_result FileSystem::list(const char* path, sl_fs_list_fn fn, void* user) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!fn)
        return SL_ERROR_INVALID_ARGUMENT;
    VirtualPath vp;
    sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;

    ListCollector collector;
    bool fold = false;
    bool found = false;
    {
        std::lock_guard lock(mutex_);
        for (size_t i = mount_order_.size(); i-- > 0;) {
            Mount* m = mounts_.get(mount_order_[i]);
            if (!m || std::strcmp(m->name, vp.mount) != 0)
                continue;
            fold = fold || (m->flags & SL_MOUNT_CASE_INSENSITIVE);
            result = m->backend->list(vp.rel, &ListCollector::visit, &collector);
            if (collector.out_of_memory)
                return SL_ERROR_OUT_OF_MEMORY;
            if (result == SL_OK)
                found = true;
            else if (result != SL_ERROR_NOT_FOUND)
                return result;
            ++collector.layer;
        }
    }
    if (!found)
        return SL_ERROR_NOT_FOUND;

    const char* names = reinterpret_cast<const char*>(collector.names.data());
    std::sort(collector.entries.begin(), collector.entries.end(), [&](const ListedName& a, const ListedName& b) {
        const int order = compare_names(names + a.offset, a.size, names + b.offset, b.size, fold);
        return order != 0 ? order < 0 : a.layer < b.layer;
    });
    // The newest layer's entry comes first among equal names; the rest are hidden by it.
    const ListedName* previous = nullptr;
    for (const ListedName& entry : collector.entries) {
        if (previous &&
            compare_names(names + previous->offset, previous->size, names + entry.offset, entry.size, fold) == 0)
            continue;
        previous = &entry;
        if (fn(user, names + entry.offset, entry.is_directory ? 1 : 0))
            break;
    }
    return SL_OK;
}

sl_result FileSystem::left_out(const char* path, sl_fs_left_info* info) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!info)
        return SL_ERROR_INVALID_ARGUMENT;
    VirtualPath vp;
    sl_result result = parse_virtual_path(path, vp);
    if (result != SL_OK)
        return result;
    std::lock_guard lock(mutex_);
    result = SL_ERROR_NOT_FOUND;
    for (size_t i = mount_order_.size(); i-- > 0 && result == SL_ERROR_NOT_FOUND;) {
        Mount* m = mounts_.get(mount_order_[i]);
        if (m && std::strcmp(m->name, vp.mount) == 0)
            result = m->backend->left_out(vp.rel, info);
    }
    return result;
}

// ---- Asynchronous reads ----

sl_result FileSystem::read_async(const sl_read_desc* desc, sl_read_request* out) {
    if (!running())
        return SL_ERROR_NOT_INITIALIZED;
    if (!desc || !out || (!desc->buffer && desc->size) ||
        (desc->context != SL_READ_COMPLETE_TICK && desc->context != SL_READ_COMPLETE_INTERRUPT))
        return SL_ERROR_INVALID_ARGUMENT;
    {
        std::lock_guard lock(mutex_);
        OpenFile* f = files_.get(desc->file);
        if (!f)
            return SL_ERROR_INVALID_ARGUMENT;
        ++f->pending;
    }
    uint32_t id = 0;
    {
        std::lock_guard lock(req_mutex_);
        id = requests_.create();
        IdQueue& delivery = desc->context == SL_READ_COMPLETE_INTERRUPT ? interrupt_queue_ : tick_queue_;
        bool queued = false;
        if (id) {
            if (delivery.push(id)) {
                if (work_.push(id))
                    queued = true;
                else
                    delivery.pop_back();
            }
            if (!queued) {
                requests_.destroy(id);
                id = 0;
            }
        }
        if (id) {
            Request& r = *requests_.get(id);
            r = Request{this,
                        id,
                        desc->file.id,
                        next_sequence_++,
                        desc->offset,
                        desc->buffer,
                        desc->size,
                        desc->callback,
                        desc->user,
                        desc->context,
                        State::queued,
                        SL_OK,
                        0,
                        time_.now(),
                        0};
        }
    }
    if (!id) {
        std::lock_guard lock(mutex_);
        if (OpenFile* f = files_.get(desc->file))
            --f->pending;
        return SL_ERROR_OUT_OF_MEMORY;
    }
    work_cv_.notify_one();
    out->id = id;
    return SL_OK;
}

void FileSystem::worker_main() {
    for (;;) {
        uint32_t id;
        uint32_t file_id;
        uint64_t offset;
        void* buffer;
        size_t size;
        {
            std::unique_lock lock(req_mutex_);
            work_cv_.wait(lock, [&] { return stopping_ || !work_.empty(); });
            // Reads not yet started when the file system stops are dropped (fs.h, sl_fs_shutdown); the ones
            // running finish before stop() returns, so no buffer is written after it.
            if (stopping_ || work_.empty())
                return;
            id = work_.front();
            work_.pop();
            Request& r = *requests_.get(id);
            r.state = State::running;
            file_id = r.file_id;
            offset = r.offset;
            buffer = r.buffer;
            size = r.size;
        }
        BackendFile* file = nullptr;
        {
            std::lock_guard lock(mutex_);
            if (OpenFile* f = files_.get(file_id))
                file = f->file; // stays open while the read is pending
        }
        size_t bytes_read = 0;
        const sl_result result = file ? file->read_at(offset, buffer, size, &bytes_read) : SL_ERROR_INVALID_ARGUMENT;
        {
            std::lock_guard lock(mutex_);
            if (OpenFile* f = files_.get(file_id))
                --f->pending;
        }
        finish(id, result, bytes_read);
    }
}

void FileSystem::finish(uint32_t id, sl_result result, size_t bytes_read) {
    {
        std::lock_guard lock(req_mutex_);
        Request& r = *requests_.get(id);
        r.state = State::finished;
        r.result = result;
        r.bytes_read = bytes_read;
    }
    finished_cv_.notify_all();
    post_interrupts();
}

void FileSystem::post_interrupts() {
    std::unique_lock lock(req_mutex_);
    // One thread posts at a time, so the runner sees completions in order.
    if (!runner_.post || deterministic_ || posting_)
        return;
    posting_ = true;
    while (runner_.post && !deterministic_ && !interrupt_queue_.empty()) {
        Request* r = requests_.get(interrupt_queue_.front());
        if (r->state != State::finished)
            break;
        interrupt_queue_.pop();
        r->state = State::posted;
        const InterruptRunner runner = runner_;
        lock.unlock();
        runner.post(runner.user, &FileSystem::run_interrupt, r);
        lock.lock();
    }
    posting_ = false;
}

void FileSystem::run_interrupt(void* request) {
    auto* r = static_cast<Request*>(request);
    r->owner->deliver(r->id);
}

sl_read_result FileSystem::result_of(const Request& r) {
    sl_read_result result{};
    result.read.id = r.id;
    result.result = r.result;
    result.bytes_read = r.bytes_read;
    result.submit_time_ns = r.submit_ns;
    result.complete_time_ns = r.complete_ns;
    return result;
}

void FileSystem::deliver(uint32_t id) {
    sl_read_result result;
    sl_read_request_fn callback;
    void* user;
    {
        std::lock_guard lock(req_mutex_);
        Request* r = requests_.get(id);
        if (!r)
            return;
        if (r->state != State::delivered) {
            r->state = State::delivered;
            r->complete_ns = time_.now();
        }
        result = result_of(*r);
        callback = r->callback;
        user = r->user;
    }
    if (callback) {
        callback(user, &result);
        std::lock_guard lock(req_mutex_);
        requests_.destroy(id);
    }
}

bool FileSystem::finished_before(uint64_t boundary, bool include_interrupt) const {
    const auto done = [&](const IdQueue& queue) {
        for (size_t i = 0; i < queue.size(); ++i) {
            const Request& r = *requests_.get(queue[i]);
            if (r.sequence >= boundary)
                return true;
            if (r.state == State::queued || r.state == State::running)
                return false;
        }
        return true;
    };
    return done(tick_queue_) && (!include_interrupt || done(interrupt_queue_));
}

uint32_t FileSystem::dispatch() {
    if (!running())
        return 0;
    ready_.clear();
    {
        std::unique_lock lock(req_mutex_);
        const uint64_t now = time_.now();
        const uint64_t boundary = next_sequence_;
        const bool include_interrupt = deterministic_ || !runner_.post;
        if (deterministic_)
            finished_cv_.wait(lock, [&] { return finished_before(boundary, include_interrupt); });
        for (;;) {
            IdQueue* from = nullptr;
            Request* next = nullptr;
            if (!tick_queue_.empty()) {
                from = &tick_queue_;
                next = requests_.get(tick_queue_.front());
            }
            if (include_interrupt && !interrupt_queue_.empty()) {
                Request* candidate = requests_.get(interrupt_queue_.front());
                if (!next || candidate->sequence < next->sequence) {
                    from = &interrupt_queue_;
                    next = candidate;
                }
            }
            if (!next || next->sequence >= boundary || next->state != State::finished)
                break;
            if (!ready_.push_back(next->id))
                break; // out of memory: the rest wait for the next boundary
            from->pop();
            next->state = State::delivered;
            next->complete_ns = now;
        }
    }
    for (uint32_t id : ready_)
        deliver(id);
    return static_cast<uint32_t>(ready_.size());
}

sl_result FileSystem::read_poll(sl_read_request read, sl_read_result* result) {
    if (!result)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(req_mutex_);
    const Request* r = requests_.get(read);
    if (!r)
        return SL_ERROR_INVALID_ARGUMENT;
    if (r->state != State::delivered)
        return SL_ERROR_BUSY;
    *result = result_of(*r);
    return SL_OK;
}

sl_result FileSystem::read_release(sl_read_request read) {
    std::lock_guard lock(req_mutex_);
    const Request* r = requests_.get(read);
    if (!r)
        return SL_ERROR_INVALID_ARGUMENT;
    if (r->state != State::delivered)
        return SL_ERROR_BUSY;
    requests_.destroy(read);
    return SL_OK;
}

} // namespace sonar::fs
