// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/file_system.hpp"
#include "fs/mount.hpp"
#include "fs/path.hpp"
#include "fs/user_dirs.hpp"

#include <sonar/fs.h>
#include <sonar/base/config.h>
#include <sonar/runtime.h>
#include <sonar/sonar.h>

#include "fs_test_util.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;
using namespace sonar::fs;

extern "C" int sl_test_fs_c(const char* root);

namespace {

sl_fs_desc local_desc(uint32_t io_threads = 2) {
    sl_fs_desc desc{};
    desc.io_threads = io_threads;
    desc.flags = SL_FS_INIT_NO_USER_MOUNT;
    return desc;
}

sl_mount mount_dir(FileSystem& fs, const char* name, const std::string& host, uint32_t flags) {
    sl_mount m{};
    const sl_mount_desc desc{
        .name = name, .host_path = host.c_str(), .flags = flags, .importer = nullptr, .importer_version = 0};
    REQUIRE_EQ(fs.mount(&desc, &m), SL_OK);
    return m;
}

std::string read_all(FileSystem& fs, const char* path) {
    sl_file file{};
    if (fs.open(path, 0, &file) != SL_OK)
        return "<missing>";
    uint64_t size = 0;
    REQUIRE_EQ(fs.size(file, &size), SL_OK);
    std::string data(static_cast<size_t>(size), '\0');
    size_t read = 0;
    CHECK_EQ(fs.read(file, 0, data.data(), data.size(), &read), SL_OK);
    CHECK_EQ(read, data.size());
    CHECK_EQ(fs.close(file), SL_OK);
    return data;
}

struct Names {
    std::vector<std::string> names;
    static int add(void* self, const char* name, int) {
        static_cast<Names*>(self)->names.emplace_back(name);
        return 0;
    }
};

} // namespace

TEST_CASE("virtual paths normalize and never leave their mount") {
    VirtualPath vp;
    REQUIRE_EQ(parse_virtual_path("game:stage/../stage/./forest.pak", vp), SL_OK);
    CHECK_EQ(vp.mount, "game");
    CHECK_EQ(vp.rel, "stage/forest.pak");
    REQUIRE_EQ(parse_virtual_path("user:/a//b\\c/", vp), SL_OK);
    CHECK_EQ(vp.rel, "a/b/c");
    CHECK_EQ(vp.rel_size, size_t{5});
    REQUIRE_EQ(parse_virtual_path("game:", vp), SL_OK);
    CHECK_EQ(vp.rel, "");
    REQUIRE_EQ(parse_virtual_path("game:a/..", vp), SL_OK);
    CHECK_EQ(vp.rel, "");

    CHECK_EQ(parse_virtual_path("game:..", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("game:../x", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("game:a/../../x", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("game:a\\..\\..\\x", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("no-mount", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path(":x", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("Game:x", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("game:a:b", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path("game:a\tb", vp), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(parse_virtual_path(nullptr, vp), SL_ERROR_INVALID_ARGUMENT);

    std::string longest = "game:" + std::string(SL_FS_PATH_SIZE - 1, 'a');
    CHECK_EQ(parse_virtual_path(longest.c_str(), vp), SL_OK);
    longest += "a";
    CHECK_EQ(parse_virtual_path(longest.c_str(), vp), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("mounts resolve virtual paths and reject escapes") {
    TempDir tmp("mount_resolution");
    write_host_file(tmp / "game/stage/forest.pak", "forest");
    write_host_file(tmp / "outside.txt", "secret");
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    mount_dir(fs, "game", tmp / "game", 0);

    CHECK_EQ(read_all(fs, "game:stage/forest.pak"), "forest");
    CHECK_EQ(read_all(fs, "game:/stage/../stage/forest.pak"), "forest");
    CHECK_EQ(read_all(fs, "game:stage\\forest.pak"), "forest");

    sl_file file{};
    CHECK_EQ(fs.open("game:../outside.txt", 0, &file), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.open("game:stage/../../outside.txt", 0, &file), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.open("game:stage/missing.pak", 0, &file), SL_ERROR_NOT_FOUND);
    CHECK_EQ(fs.open("disc:stage/forest.pak", 0, &file), SL_ERROR_NOT_FOUND);
    CHECK_EQ(fs.open("game:stage", 0, &file), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.open("game:", 0, &file), SL_ERROR_INVALID_ARGUMENT);
    // Read-only mounts refuse every write.
    CHECK_EQ(fs.open("game:new.txt", SL_FS_OPEN_WRITE, &file), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.write_atomic("game:new.txt", "x", 1), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.remove("game:stage/forest.pak"), SL_ERROR_UNSUPPORTED);
    CHECK(sonar::test::host_exists(tmp / "game/stage/forest.pak"));

    sl_file_info info{};
    REQUIRE_EQ(fs.stat("game:stage", &info), SL_OK);
    CHECK_EQ(info.is_directory, 1);
    REQUIRE_EQ(fs.stat("game:stage/forest.pak", &info), SL_OK);
    CHECK_EQ(info.size, uint64_t{6});
    CHECK_EQ(info.is_directory, 0);

    // Bad mounts.
    sl_mount m{};
    const std::string nope = tmp / "nope";
    const sl_mount_desc missing{
        .name = "x", .host_path = nope.c_str(), .flags = 0, .importer = nullptr, .importer_version = 0};
    CHECK_EQ(fs.mount(&missing, &m), SL_ERROR_NOT_FOUND);
    const std::string game_dir = tmp / "game";
    const sl_mount_desc bad_name{
        .name = "Game", .host_path = game_dir.c_str(), .flags = 0, .importer = nullptr, .importer_version = 0};
    CHECK_EQ(fs.mount(&bad_name, &m), SL_ERROR_INVALID_ARGUMENT);
    const std::string created = tmp / "made/here";
    const sl_mount_desc create{.name = "made",
                               .host_path = created.c_str(),
                               .flags = SL_MOUNT_CREATE,
                               .importer = nullptr,
                               .importer_version = 0};
    CHECK_EQ(fs.mount(&create, &m), SL_OK);
    CHECK(sonar::test::host_exists(created));
    fs.stop();
}

TEST_CASE("layers search newest first and writes go to the newest writable layer") {
    TempDir tmp("layers");
    write_host_file(tmp / "base/a.txt", "base a");
    write_host_file(tmp / "base/b.txt", "base b");
    write_host_file(tmp / "base/dir/x.txt", "x");
    write_host_file(tmp / "mod/b.txt", "mod b");
    write_host_file(tmp / "mod/c.txt", "mod c");
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    const sl_mount base = mount_dir(fs, "game", tmp / "base", 0);
    const sl_mount mod = mount_dir(fs, "game", tmp / "mod", SL_MOUNT_WRITABLE);

    CHECK_EQ(read_all(fs, "game:a.txt"), "base a");
    CHECK_EQ(read_all(fs, "game:b.txt"), "mod b");
    CHECK_EQ(read_all(fs, "game:c.txt"), "mod c");

    Names names;
    REQUIRE_EQ(fs.list("game:", &Names::add, &names), SL_OK);
    REQUIRE_EQ(names.names.size(), size_t{4});
    CHECK_EQ(names.names[0].c_str(), "a.txt");
    CHECK_EQ(names.names[1].c_str(), "b.txt");
    CHECK_EQ(names.names[2].c_str(), "c.txt");
    CHECK_EQ(names.names[3].c_str(), "dir");
    Names missing;
    CHECK_EQ(fs.list("game:nope", &Names::add, &missing), SL_ERROR_NOT_FOUND);

    // Writes land in the writable mod layer, never in the base.
    REQUIRE_EQ(fs.write_atomic("game:a.txt", "new a", 5), SL_OK);
    CHECK_EQ(read_all(fs, "game:a.txt"), "new a");
    CHECK_EQ(read_host_file(tmp / "base/a.txt"), "base a");
    CHECK_EQ(read_host_file(tmp / "mod/a.txt"), "new a");
    CHECK(!sonar::test::host_exists(tmp / "mod/a.txt.tmp"));

    sl_file file{};
    REQUIRE_EQ(fs.open("game:a.txt", 0, &file), SL_OK);
    CHECK_EQ(fs.unmount(mod), SL_ERROR_BUSY);
    CHECK_EQ(fs.close(file), SL_OK);
    CHECK_EQ(fs.close(file), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.unmount(mod), SL_OK);
    CHECK_EQ(read_all(fs, "game:a.txt"), "base a");
    CHECK_EQ(read_all(fs, "game:c.txt"), "<missing>");
    CHECK_EQ(fs.unmount(mod), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.unmount(base), SL_OK);
    fs.stop();
}

TEST_CASE("writable mounts create, write, read back and remove files") {
    TempDir tmp("writable");
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    mount_dir(fs, "user", tmp / "user", SL_MOUNT_WRITABLE | SL_MOUNT_CREATE);

    REQUIRE_EQ(fs.create_directory("user:config/deep"), SL_OK);
    sl_file file{};
    REQUIRE_EQ(fs.open("user:config/deep/log.txt", SL_FS_OPEN_WRITE, &file), SL_OK);
    CHECK_EQ(fs.write(file, 0, "hello world", 11), SL_OK);
    CHECK_EQ(fs.write(file, 6, "there", 5), SL_OK);
    char buffer[32] = {};
    size_t read = 0;
    CHECK_EQ(fs.read(file, 0, buffer, sizeof buffer, &read), SL_OK);
    CHECK_EQ(read, size_t{11});
    CHECK_EQ(std::string(buffer, read).c_str(), "hello there");
    CHECK_EQ(fs.read(file, 6, buffer, 3, &read), SL_OK);
    CHECK_EQ(std::string(buffer, read).c_str(), "the");
    CHECK_EQ(fs.read(file, 100, buffer, 3, &read), SL_OK);
    CHECK_EQ(read, size_t{0});
    CHECK_EQ(fs.close(file), SL_OK);
    CHECK_EQ(read_host_file(tmp / "user/config/deep/log.txt"), "hello there");

    // Opening for writing does not create a missing parent directory.
    CHECK(fs.open("user:nodir/file.txt", SL_FS_OPEN_WRITE, &file) != SL_OK);

    REQUIRE_EQ(fs.write_atomic("user:settings.toml", "a = 1\n", 6), SL_OK);
    REQUIRE_EQ(fs.write_atomic("user:settings.toml", "a = 2\n", 6), SL_OK);
    CHECK_EQ(read_all(fs, "user:settings.toml"), "a = 2\n");
    CHECK(!sonar::test::host_exists(tmp / "user/settings.toml.tmp"));

    CHECK_EQ(fs.remove("user:settings.toml"), SL_OK);
    CHECK_EQ(fs.remove("user:settings.toml"), SL_ERROR_NOT_FOUND);
    sl_file_info info{};
    CHECK_EQ(fs.stat("user:settings.toml", &info), SL_ERROR_NOT_FOUND);
    fs.stop();
}

TEST_CASE("case-insensitive mounts find names in any ASCII case") {
    TempDir tmp("case");
    write_host_file(tmp / "disc/Stage/Forest.PAK", "forest");
    write_host_file(tmp / "disc/Stage/river.pak", "river");
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    mount_dir(fs, "disc", tmp / "disc", SL_MOUNT_CASE_INSENSITIVE | SL_MOUNT_WRITABLE);
    mount_dir(fs, "exact", tmp / "disc", 0);

    CHECK_EQ(read_all(fs, "disc:stage/forest.pak"), "forest");
    CHECK_EQ(read_all(fs, "disc:STAGE/FOREST.PAK"), "forest");
    CHECK_EQ(read_all(fs, "disc:Stage/Forest.PAK"), "forest");
    CHECK_EQ(read_all(fs, "disc:stage/RIVER.pak"), "river");
    CHECK_EQ(read_all(fs, "disc:stage/missing.pak"), "<missing>");
    CHECK_EQ(read_all(fs, "exact:Stage/Forest.PAK"), "forest");
    sl_file_info info{};
    CHECK_EQ(fs.stat("disc:STAGE", &info), SL_OK);
    CHECK_EQ(info.is_directory, 1);

    // A cached match that the host renamed is found again under its new name.
    CHECK_EQ(read_all(fs, "disc:stage/forest.pak"), "forest");
    std::error_code ec;
    std::filesystem::rename(tmp / "disc/Stage/Forest.PAK", tmp / "disc/Stage/FOREST.pak", ec);
    REQUIRE(!ec);
    CHECK_EQ(read_all(fs, "disc:stage/forest.pak"), "forest");

    // New files keep the case of an existing directory and the written case of new components.
    REQUIRE_EQ(fs.write_atomic("disc:STAGE/New.bin", "n", 1), SL_OK);
    CHECK_EQ(read_host_file(tmp / "disc/Stage/New.bin"), "n");

    // On a case-sensitive host, two names equal under folding resolve to the byte-wise smallest.
    write_host_file(tmp / "disc/twin/ab.txt", "lower");
    write_host_file(tmp / "disc/twin/AB.txt", "upper");
    if (read_host_file(tmp / "disc/twin/ab.txt") == "lower")
        CHECK_EQ(read_all(fs, "disc:twin/Ab.txt"), "upper");
    fs.stop();
}

TEST_CASE("a directory listing is sorted and stops when asked") {
    TempDir tmp("listing");
    for (const char* name : {"b", "a", "c", "B", "aa"})
        write_host_file(tmp / (std::string("dir/") + name).c_str(), name);
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    mount_dir(fs, "game", tmp / "dir", 0);
    Names names;
    REQUIRE_EQ(fs.list("game:", &Names::add, &names), SL_OK);
    REQUIRE_EQ(names.names.size(), size_t{5});
    CHECK_EQ(names.names[0].c_str(), "B");
    CHECK_EQ(names.names[1].c_str(), "a");
    CHECK_EQ(names.names[2].c_str(), "aa");
    CHECK_EQ(names.names[3].c_str(), "b");
    CHECK_EQ(names.names[4].c_str(), "c");
    int calls = 0;
    REQUIRE_EQ(fs.list(
                   "game:",
                   [](void* user, const char*, int) {
                       ++*static_cast<int*>(user);
                       return 1;
                   },
                   &calls),
               SL_OK);
    CHECK_EQ(calls, 1);
    fs.stop();
}

namespace {

struct Delivery {
    std::mutex mutex;
    std::vector<uint32_t> order;
    std::vector<sl_read_result> results;

    static void record(void* user, const sl_read_result* result) {
        auto* self = static_cast<Delivery*>(user);
        std::lock_guard lock(self->mutex);
        self->results.push_back(*result);
    }
};

// A pattern file: byte i is (i * 7 + i / 251) mod 256.
std::string pattern(size_t size) {
    std::string data(size, '\0');
    for (size_t i = 0; i < size; ++i)
        data[i] = static_cast<char>((i * 7 + i / 251) & 0xff);
    return data;
}

} // namespace

TEST_CASE("many concurrent asynchronous reads deliver correct data in submission order") {
    TempDir tmp("async_many");
    const std::string data = pattern(256 * 1024);
    write_host_file(tmp / "game/big.bin", data);
    FileSystem fs;
    const sl_fs_desc desc = local_desc(4);
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    mount_dir(fs, "game", tmp / "game", 0);
    sl_file file{};
    REQUIRE_EQ(fs.open("game:big.bin", 0, &file), SL_OK);

    constexpr size_t count = 300;
    std::vector<std::vector<char>> buffers(count);
    Delivery delivery;
    std::vector<sl_read_request> polled;
    for (size_t i = 0; i < count; ++i) {
        // Sizes and offsets vary so reads finish out of order; some run past the end of the file.
        const size_t size = 1 + (i * 977) % 9000;
        const uint64_t offset = (i * 7919u) % (data.size() + 2000);
        buffers[i].assign(size, '\0');
        sl_read_desc read{};
        read.file = file;
        read.offset = offset;
        read.buffer = buffers[i].data();
        read.size = size;
        read.user = &delivery;
        read.callback = i % 3 == 0 ? nullptr : &Delivery::record;
        read.context = i % 5 == 0 ? SL_READ_COMPLETE_INTERRUPT : SL_READ_COMPLETE_TICK;
        sl_read_request handle{};
        REQUIRE_EQ(fs.read_async(&read, &handle), SL_OK);
        if (!read.callback)
            polled.push_back(handle);
    }

    // Nothing is delivered before a tick boundary; then everything is, in order, within a generous time.
    sl_read_result result{};
    CHECK_EQ(fs.read_poll(polled[0], &result), SL_ERROR_BUSY);
    CHECK_EQ(fs.read_release(polled[0]), SL_ERROR_BUSY);
    size_t delivered = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (delivered < count && std::chrono::steady_clock::now() < deadline) {
        delivered += fs.dispatch();
        std::this_thread::yield();
    }
    REQUIRE_EQ(delivered, count);
    CHECK_EQ(fs.dispatch(), 0u);

    // Callbacks ran in submission order with the right data.
    REQUIRE_EQ(delivery.results.size(), count - polled.size());
    for (size_t i = 1; i < delivery.results.size(); ++i)
        CHECK(delivery.results[i - 1].read.id != delivery.results[i].read.id);
    std::vector<sl_read_result> all;
    size_t next_callback = 0;
    size_t next_polled = 0;
    for (size_t i = 0; i < count; ++i) {
        sl_read_result r{};
        if (i % 3 == 0) {
            REQUIRE_EQ(fs.read_poll(polled[next_polled], &r), SL_OK);
            CHECK_EQ(fs.read_release(polled[next_polled]), SL_OK);
            CHECK_EQ(fs.read_poll(polled[next_polled], &r), SL_ERROR_INVALID_ARGUMENT);
            ++next_polled;
        } else {
            r = delivery.results[next_callback++];
        }
        const size_t size = buffers[i].size();
        const uint64_t offset = (i * 7919u) % (data.size() + 2000);
        const size_t expected = offset >= data.size() ? 0 : std::min(size, data.size() - static_cast<size_t>(offset));
        CHECK_EQ(r.result, SL_OK);
        CHECK_EQ(r.bytes_read, expected);
        if (expected)
            CHECK(std::memcmp(buffers[i].data(), data.data() + offset, expected) == 0);
        CHECK(r.complete_time_ns >= r.submit_time_ns);
        if (!all.empty())
            CHECK(all.back().complete_time_ns <= r.complete_time_ns);
        all.push_back(r);
    }
    CHECK_EQ(fs.close(file), SL_OK);
    fs.stop();
}

namespace {

// A backend with one file whose reads wait until the test opens the gate, so a read is pending for certain.
struct Gate {
    std::mutex mutex;
    std::condition_variable cv;
    bool open = false;
    bool reading = false;

    void wait_reading() {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return reading; });
    }
    void release() {
        {
            std::lock_guard lock(mutex);
            open = true;
        }
        cv.notify_all();
    }
};

struct GateFile final : BackendFile {
    Gate* gate;
    explicit GateFile(Gate* g) : gate(g) {}
    sl_result read_at(uint64_t, void* buffer, size_t size, size_t* bytes_read) override {
        std::unique_lock lock(gate->mutex);
        gate->reading = true;
        gate->cv.notify_all();
        gate->cv.wait(lock, [&] { return gate->open; });
        std::memset(buffer, 'g', size);
        *bytes_read = size;
        return SL_OK;
    }
    sl_result write_at(uint64_t, const void*, size_t) override { return SL_ERROR_UNSUPPORTED; }
    sl_result size(uint64_t* out) override {
        *out = 1024;
        return SL_OK;
    }
    void destroy() override { delete this; }
};

struct GateBackend final : MountBackend {
    Gate* gate;
    explicit GateBackend(Gate* g) : gate(g) {}
    sl_result open(const char* path, uint32_t flags, BackendFile** out) override {
        if (std::strcmp(path, "gate.bin") != 0 || flags)
            return SL_ERROR_NOT_FOUND;
        *out = new GateFile(gate);
        return SL_OK;
    }
    sl_result stat(const char*, sl_file_info*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result list(const char*, BackendListFn, void*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result remove(const char*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result create_directory(const char*) override { return SL_ERROR_UNSUPPORTED; }
    sl_result write_atomic(const char*, const void*, size_t) override { return SL_ERROR_UNSUPPORTED; }
    sl_result host_path(const char*, PathBuf&) override { return SL_ERROR_UNSUPPORTED; }
    void destroy() override { delete this; }
};

} // namespace

TEST_CASE("a file with a read in progress cannot be closed or unmounted") {
    FileSystem fs;
    const sl_fs_desc desc = local_desc(1);
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    Gate gate;
    sl_mount mount{};
    REQUIRE_EQ(fs.mount_backend("gate", new GateBackend(&gate), 0, &mount), SL_OK);
    sl_file file{};
    REQUIRE_EQ(fs.open("gate:gate.bin", 0, &file), SL_OK);
    char buffer[8] = {};
    sl_read_desc read{};
    read.file = file;
    read.buffer = buffer;
    read.size = sizeof buffer;
    sl_read_request handle{};
    REQUIRE_EQ(fs.read_async(&read, &handle), SL_OK);
    gate.wait_reading();
    CHECK_EQ(fs.close(file), SL_ERROR_BUSY);
    CHECK_EQ(fs.unmount(mount), SL_ERROR_BUSY);
    gate.release();

    sl_read_result result{};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (fs.read_poll(handle, &result) == SL_ERROR_BUSY && std::chrono::steady_clock::now() < deadline) {
        (void)fs.dispatch();
        std::this_thread::yield();
    }
    CHECK_EQ(result.result, SL_OK);
    CHECK_EQ(result.bytes_read, sizeof buffer);
    CHECK(std::memcmp(buffer, "gggggggg", sizeof buffer) == 0);
    CHECK_EQ(fs.read_release(handle), SL_OK);
    CHECK_EQ(fs.close(file), SL_OK);
    CHECK_EQ(fs.unmount(mount), SL_OK);
    // mount_backend owns the backend even when it refuses it.
    CHECK_EQ(fs.mount_backend("bad name", new GateBackend(&gate), 0, &mount), SL_ERROR_INVALID_ARGUMENT);
    fs.stop();
}

namespace {

struct Order {
    std::vector<uintptr_t> seen;
    static void record(void* user, const sl_read_result*) {
        auto* self = *static_cast<Order**>(user);
        self->seen.push_back(reinterpret_cast<uintptr_t>(user));
    }
};

} // namespace

TEST_CASE("deterministic mode completes every read at the next tick boundary in virtual time") {
    TempDir tmp("async_deterministic");
    write_host_file(tmp / "game/data.bin", pattern(64 * 1024));
    FileSystem fs;
    const sl_fs_desc desc = local_desc(3);
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    sonar::ManualTime time(1000);
    fs.set_time(time.source(), true);
    mount_dir(fs, "game", tmp / "game", 0);
    sl_file file{};
    REQUIRE_EQ(fs.open("game:data.bin", 0, &file), SL_OK);

    Order order;
    constexpr size_t count = 40;
    Order* users[count];
    char buffers[count][512];
    for (int round = 0; round < 3; ++round) {
        order.seen.clear();
        for (size_t i = 0; i < count; ++i) {
            users[i] = &order;
            sl_read_desc read{};
            read.file = file;
            read.offset = (count - i) * 1500; // later submissions read earlier offsets
            read.buffer = buffers[i];
            read.size = sizeof buffers[i];
            read.callback = &Order::record;
            read.user = &users[i];
            read.context = i % 2 ? SL_READ_COMPLETE_INTERRUPT : SL_READ_COMPLETE_TICK;
            sl_read_request handle{};
            REQUIRE_EQ(fs.read_async(&read, &handle), SL_OK);
        }
        time.advance(16'666'667);
        // One boundary delivers all of them, in submission order, at the boundary's virtual time.
        CHECK_EQ(fs.dispatch(), static_cast<uint32_t>(count));
        REQUIRE_EQ(order.seen.size(), count);
        for (size_t i = 0; i < count; ++i)
            CHECK_EQ(order.seen[i], reinterpret_cast<uintptr_t>(&users[i]));
        CHECK_EQ(fs.dispatch(), 0u);
    }

    // Polled reads carry the virtual submission and completion times.
    sl_read_desc read{};
    read.file = file;
    read.buffer = buffers[0];
    read.size = 16;
    sl_read_request handle{};
    time.set(5'000);
    REQUIRE_EQ(fs.read_async(&read, &handle), SL_OK);
    time.set(9'000);
    CHECK_EQ(fs.dispatch(), 1u);
    sl_read_result result{};
    REQUIRE_EQ(fs.read_poll(handle, &result), SL_OK);
    CHECK_EQ(result.submit_time_ns, uint64_t{5'000});
    CHECK_EQ(result.complete_time_ns, uint64_t{9'000});
    CHECK_EQ(result.bytes_read, size_t{16});
    CHECK_EQ(fs.read_release(handle), SL_OK);
    CHECK_EQ(fs.close(file), SL_OK);
    fs.stop();
}

TEST_CASE("a deterministic runtime puts the file system in deterministic mode") {
    TempDir tmp("runtime_deterministic");
    write_host_file(tmp / "game/data.bin", pattern(4096));
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    const sl_fs_desc fs_desc = local_desc(1);
    REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
    const std::string host = tmp / "game";
    const sl_mount_desc mount{
        .name = "game", .host_path = host.c_str(), .flags = 0, .importer = nullptr, .importer_version = 0};
    sl_mount mounted{};
    REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);
    sl_runtime_desc desc{};
    desc.deterministic = 1;
    REQUIRE_EQ(sl_runtime_start(&desc), SL_OK);
    sl_file file{};
    REQUIRE_EQ(sl_fs_open("game:data.bin", 0, &file), SL_OK);

    // Each tick's boundary waits for the reads submitted before it and completes them at its virtual time.
    for (int tick = 0; tick < 3; ++tick) {
        const uint64_t submitted = sl_runtime_time_ns();
        char buffer[512];
        sl_read_desc read{};
        read.file = file;
        read.offset = 1024;
        read.buffer = buffer;
        read.size = sizeof buffer;
        read.context = SL_READ_COMPLETE_TICK;
        sl_read_request handle{};
        REQUIRE_EQ(sl_fs_read_async(&read, &handle), SL_OK);
        REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
        sl_read_result result{};
        REQUIRE_EQ(sl_fs_read_poll(handle, &result), SL_OK);
        CHECK_EQ(result.bytes_read, sizeof buffer);
        CHECK_EQ(result.submit_time_ns, submitted);
        CHECK_EQ(result.complete_time_ns, sl_runtime_time_ns());
        CHECK_EQ(sl_fs_read_release(handle), SL_OK);
    }
    CHECK_EQ(sl_fs_close(file), SL_OK);
    sl_shutdown();
}

namespace {

// Runs interrupt completions when the test says so, standing in for the os module's CPU model.
struct TestRunner {
    std::mutex mutex;
    std::vector<std::pair<void (*)(void*), void*>> posted;

    static void post(void* self, void (*run)(void*), void* arg) {
        auto* runner = static_cast<TestRunner*>(self);
        std::lock_guard lock(runner->mutex);
        runner->posted.emplace_back(run, arg);
    }
    size_t run_all() {
        std::vector<std::pair<void (*)(void*), void*>> calls;
        {
            std::lock_guard lock(mutex);
            calls.swap(posted);
        }
        for (auto& [run, arg] : calls)
            run(arg);
        return calls.size();
    }
};

} // namespace

TEST_CASE("interrupt reads go to the interrupt runner in order, tick reads wait for dispatch") {
    TempDir tmp("async_interrupt");
    write_host_file(tmp / "game/data.bin", pattern(32 * 1024));
    FileSystem fs;
    const sl_fs_desc desc = local_desc(4);
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    TestRunner runner;
    fs.set_interrupt_runner({&TestRunner::post, &runner});
    mount_dir(fs, "game", tmp / "game", 0);
    sl_file file{};
    REQUIRE_EQ(fs.open("game:data.bin", 0, &file), SL_OK);

    Order order;
    constexpr size_t count = 64;
    Order* users[count];
    char buffers[count][256];
    size_t interrupt_reads = 0;
    for (size_t i = 0; i < count; ++i) {
        users[i] = &order;
        sl_read_desc read{};
        read.file = file;
        read.offset = i * 300;
        read.buffer = buffers[i];
        read.size = sizeof buffers[i];
        read.callback = &Order::record;
        read.user = &users[i];
        read.context = i % 4 ? SL_READ_COMPLETE_INTERRUPT : SL_READ_COMPLETE_TICK;
        interrupt_reads += read.context == SL_READ_COMPLETE_INTERRUPT;
        sl_read_request handle{};
        REQUIRE_EQ(fs.read_async(&read, &handle), SL_OK);
    }
    size_t ran = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (ran < interrupt_reads && std::chrono::steady_clock::now() < deadline) {
        ran += runner.run_all();
        std::this_thread::yield();
    }
    REQUIRE_EQ(ran, interrupt_reads);
    // Every interrupt read was delivered by the runner, in submission order, and no tick read was.
    REQUIRE_EQ(order.seen.size(), interrupt_reads);
    for (size_t i = 1; i < order.seen.size(); ++i)
        CHECK(order.seen[i - 1] < order.seen[i]);
    for (uintptr_t seen : order.seen)
        CHECK((seen - reinterpret_cast<uintptr_t>(&users[0])) / sizeof(Order*) % 4 != 0);
    size_t delivered = 0;
    while (delivered < count - interrupt_reads && std::chrono::steady_clock::now() < deadline)
        delivered += fs.dispatch();
    CHECK_EQ(delivered, count - interrupt_reads);
    CHECK_EQ(order.seen.size(), count);
    fs.set_interrupt_runner({});
    CHECK_EQ(fs.close(file), SL_OK);
    fs.stop();
}

TEST_CASE("reads of a bad file fail and calls before start are refused") {
    FileSystem fs;
    sl_file file{};
    sl_mount m{};
    const sl_mount_desc mount{.name = "game", .host_path = ".", .flags = 0, .importer = nullptr, .importer_version = 0};
    CHECK_EQ(fs.open("game:x", 0, &file), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(fs.mount(&mount, &m), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(fs.dispatch(), 0u);
    const sl_fs_desc desc = local_desc(1);
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    CHECK_EQ(fs.start(&desc), SL_ERROR_ALREADY_INITIALIZED);
    char byte;
    CHECK_EQ(fs.read(sl_file{12345}, 0, &byte, 1, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_read_desc read{};
    read.file = sl_file{12345};
    read.buffer = &byte;
    read.size = 1;
    sl_read_request handle{};
    CHECK_EQ(fs.read_async(&read, &handle), SL_ERROR_INVALID_ARGUMENT);
    fs.stop();
    fs.stop();
}

TEST_CASE("user directories follow the platform's conventions") {
    UserDirs dirs;
    REQUIRE_EQ(compute_user_dirs("org", "game", "/portable", dirs), SL_OK);
    CHECK_EQ(dirs.data.c_str(), "/portable");
    CHECK_EQ(dirs.saves.c_str(), "/portable/saves");
    CHECK_EQ(dirs.config.c_str(), "/portable/config");
    CHECK_EQ(dirs.cache.c_str(), "/portable/cache");
    CHECK_EQ(compute_user_dirs("a/b", "game", nullptr, dirs), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(compute_user_dirs(nullptr, "..", nullptr, dirs), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(compute_user_dirs(nullptr, "a:b", nullptr, dirs), SL_ERROR_INVALID_ARGUMENT);

#if defined(SL_PLATFORM_LINUX)
    struct Saved {
        const char* name;
        std::string value;
        bool set;
    } saved[] = {{"XDG_DATA_HOME", {}, false},
                 {"XDG_CONFIG_HOME", {}, false},
                 {"XDG_CACHE_HOME", {}, false},
                 {"HOME", {}, false}};
    for (Saved& s : saved) {
        if (const char* v = std::getenv(s.name)) {
            s.value = v;
            s.set = true;
        }
    }
    setenv("XDG_DATA_HOME", "/xdg/data", 1);
    setenv("XDG_CONFIG_HOME", "/xdg/config", 1);
    setenv("XDG_CACHE_HOME", "relative/ignored", 1);
    setenv("HOME", "/h", 1);
    REQUIRE_EQ(compute_user_dirs("org", "game", nullptr, dirs), SL_OK);
    CHECK_EQ(dirs.data.c_str(), "/xdg/data/org/game");
    CHECK_EQ(dirs.saves.c_str(), "/xdg/data/org/game/saves");
    CHECK_EQ(dirs.config.c_str(), "/xdg/config/org/game");
    CHECK_EQ(dirs.cache.c_str(), "/h/.cache/org/game");
    unsetenv("XDG_DATA_HOME");
    REQUIRE_EQ(compute_user_dirs(nullptr, "game", nullptr, dirs), SL_OK);
    CHECK_EQ(dirs.data.c_str(), "/h/.local/share/game");
    for (const Saved& s : saved) {
        if (s.set)
            setenv(s.name, s.value.c_str(), 1);
        else
            unsetenv(s.name);
    }
#else
    REQUIRE_EQ(compute_user_dirs("org", "game", nullptr, dirs), SL_OK);
    CHECK(!dirs.data.empty());
    CHECK(!dirs.cache.empty());
#endif
}

TEST_CASE("start creates the user directories and mounts user:") {
    TempDir tmp("user_mount");
    const std::string root = tmp / "profile";
    FileSystem fs;
    sl_fs_desc desc{};
    desc.app_name = "test";
    desc.user_root = root.c_str();
    desc.io_threads = 1;
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    CHECK_EQ(fs.user_dirs().data.c_str(), root.c_str());
    CHECK(sonar::test::host_exists(root + "/saves"));
    REQUIRE_EQ(fs.write_atomic("user:settings.toml", "x", 1), SL_OK);
    CHECK_EQ(read_host_file(root + "/settings.toml"), "x");
    sl_file_info info{};
    CHECK_EQ(fs.stat("user:saves", &info), SL_OK);
    CHECK_EQ(info.is_directory, 1);
    fs.stop();
}

TEST_CASE("fs.h compiles and works as C") {
    TempDir tmp("c_api");
    CHECK_EQ(sl_test_fs_c(tmp.str().c_str()), 0);
}
