// SPDX-License-Identifier: GPL-3.0-or-later
// The file system behind fs.h: mounts and their layers, open files, asynchronous reads and their delivery, and
// the user directories. The C API drives one instance (global_file_system); tests may make their own.
//
// I/O threads. Asynchronous reads run on the file system's own threads rather than on the base JobSystem. A read
// blocks in the host for as long as the disk takes, and a job worker blocked that way is lost to frame
// preparation and transcoding, which wait on their groups; the JobSystem also runs a job on the submitting
// thread when its queue is full or it is not running, which would put disk reads on the game thread. Delivery
// does not depend on which thread ran a read, so the number of I/O threads changes nothing the game sees.
//
// Delivery (fs.h, Asynchronous reads). Each read gets a sequence number at submission and joins one of two
// delivery queues, tick or interrupt, both in sequence order. dispatch() is the tick boundary: it delivers, in
// sequence order across both queues, every finished read submitted before it, stopping at the first one still
// running so the order holds. In deterministic mode it first waits for every read submitted before it, so a read
// always completes at the first boundary after its submission. Interrupt reads go to the interrupt runner as soon
// as they and every interrupt read before them have finished, when a runner is installed and the mode is not
// deterministic; otherwise they wait for dispatch like tick reads.
#pragma once

#include "fs/mount.hpp"
#include "fs/package_format.hpp"
#include "fs/user_dirs.hpp"
#include "os/time_source.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/vector.hpp>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace sonar::fs {

// Runs completions in interrupt context, for the os module's CPU model. post() is called from an I/O thread, in
// delivery order; the runner calls run(arg) later, in the same order, in interrupt context. Every posted call
// must have run before the file system stops.
struct InterruptRunner {
    void (*post)(void* user, void (*run)(void* arg), void* arg) = nullptr;
    void* user = nullptr;
};

// A first-in first-out queue of ids over a Vector: amortized growth, constant-time pops.
class IdQueue {
  public:
    size_t size() const { return items_.size() - head_; }
    bool empty() const { return size() == 0; }
    uint32_t front() const { return items_[head_]; }
    uint32_t operator[](size_t i) const { return items_[head_ + i]; }
    [[nodiscard]] bool push(uint32_t id);
    void pop();
    void pop_back() { items_.pop_back(); }
    void reset() {
        items_.reset();
        head_ = 0;
    }

  private:
    Vector<uint32_t> items_;
    size_t head_ = 0;
};

class FileSystem {
  public:
    FileSystem() = default;
    ~FileSystem() { stop(); }
    FileSystem(const FileSystem&) = delete;
    FileSystem& operator=(const FileSystem&) = delete;

    // Main thread; not concurrently with any other call.
    sl_result start(const sl_fs_desc* desc);
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }

    // The time source completion times come from, and deterministic mode. The runtime switches them at a tick boundary.
    // Any thread.
    void set_time(TimeSource time, bool deterministic);
    // Installs (or, with a null post, removes) the interrupt runner. Any thread, while no interrupt read is
    // pending.
    void set_interrupt_runner(InterruptRunner runner);

    const UserDirs& user_dirs() const { return user_dirs_; }

    // fs.h. Any thread unless fs.h says otherwise.
    sl_result mount(const sl_mount_desc* desc, sl_mount* out);
    sl_result unmount(sl_mount mount);
    // Mounts a backend the caller made (archives, tests), taking ownership of it even on failure. `flags` as in
    // sl_mount_desc; SL_MOUNT_CREATE means nothing here.
    sl_result mount_backend(const char* name, MountBackend* backend, uint32_t flags, sl_mount* out);
    // sl_fs_mount_backend: a port's own calls, copied. Nothing is called when the mount fails.
    sl_result mount_user_backend(const char* name, const sl_mount_backend* calls, uint32_t flags, sl_mount* out);
    sl_result open(const char* path, uint32_t flags, sl_file* out);
    sl_result close(sl_file file);
    sl_result read(sl_file file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read);
    sl_result write(sl_file file, uint64_t offset, const void* data, size_t size);
    sl_result size(sl_file file, uint64_t* size);
    sl_result stat(const char* path, sl_file_info* info);
    sl_result remove(const char* path);
    sl_result create_directory(const char* path);
    sl_result write_atomic(const char* path, const void* data, size_t size);
    sl_result list(const char* path, sl_fs_list_fn fn, void* user);
    sl_result left_out(const char* path, sl_fs_left_info* info);
    sl_result read_async(const sl_read_desc* desc, sl_read_request* out);
    sl_result read_poll(sl_read_request read, sl_read_result* result);
    sl_result read_release(sl_read_request read);
    uint32_t dispatch();

    // The host path of `path` in its newest writable layer. SL_ERROR_UNSUPPORTED when that layer is not a host
    // directory or there is no writable layer.
    sl_result host_path(const char* path, PathBuf& out);

    // A mounted package, for recordings (input.h).
    struct MountedPackage {
        char name[max_mount_name + 1];
        char importer[package::importer_field_size];
        uint32_t importer_version;
        uint64_t tables_hash;
    };
    // Every mounted package, oldest mount first. SL_ERROR_OUT_OF_MEMORY. Any thread.
    sl_result mounted_packages(Vector<MountedPackage>& out);

  private:
    struct Mount {
        char name[max_mount_name + 1];
        MountBackend* backend;
        uint32_t flags;
        uint32_t open_files;
    };

    struct OpenFile {
        BackendFile* file;
        uint32_t mount_id;
        // Synchronous calls inside the file right now, and asynchronous reads not yet finished. close() waits
        // for neither: it fails with SL_ERROR_BUSY.
        std::atomic<uint32_t> users{0};
        uint32_t pending = 0;
    };

    enum class State : uint8_t { queued, running, finished, posted, delivered };

    struct Request {
        FileSystem* owner;
        uint32_t id;
        uint32_t file_id;
        uint64_t sequence;
        uint64_t offset;
        void* buffer;
        size_t size;
        sl_read_request_fn callback;
        void* user;
        sl_read_context context;
        State state;
        sl_result result;
        size_t bytes_read;
        uint64_t submit_ns;
        uint64_t complete_ns;
    };

    // Under mutex_.
    Mount* newest_layer(const char* name, bool writable_only, uint32_t* id_out = nullptr);
    // Adds a mount of `backend`; on failure the backend is the caller's still.
    sl_result add_mount(const char* name, MountBackend* backend, uint32_t flags, sl_mount* out);
    bool has_layer(const char* name);
    // A file in use by a synchronous call; release with unuse().
    OpenFile* use(sl_file file);
    static void unuse(OpenFile* file) { file->users.fetch_sub(1, std::memory_order_release); }

    void worker_main();
    void finish(uint32_t id, sl_result result, size_t bytes_read);
    void post_interrupts();
    static void run_interrupt(void* request);
    void deliver(uint32_t id);
    // Under req_mutex_: every read before `boundary` in the queues dispatch delivers has finished.
    bool finished_before(uint64_t boundary, bool include_interrupt) const;
    static sl_read_result result_of(const Request& r);

    // Mounts, their order and open files.
    std::mutex mutex_;
    HandlePool<Mount> mounts_;
    Vector<uint32_t> mount_order_; // oldest first
    HandlePool<OpenFile> files_;

    // Asynchronous reads.
    std::mutex req_mutex_;
    std::condition_variable work_cv_;
    std::condition_variable finished_cv_;
    HandlePool<Request> requests_;
    IdQueue work_;
    IdQueue tick_queue_;
    IdQueue interrupt_queue_;
    uint64_t next_sequence_ = 1;
    bool stopping_ = false;
    bool posting_ = false;
    TimeSource time_;
    bool deterministic_ = false;
    InterruptRunner runner_;
    Vector<uint32_t> ready_; // dispatch's scratch list, kept so ticks do not allocate

    std::thread* threads_ = nullptr;
    unsigned thread_count_ = 0;
    unsigned thread_capacity_ = 0;
    std::atomic<bool> running_{false};
    UserDirs user_dirs_;
};

// The instance the C API uses.
FileSystem& global_file_system();

// The opens through sl_fs_open since the library loaded, for tests that show something reads no files. Any thread.
uint64_t open_count();

} // namespace sonar::fs
