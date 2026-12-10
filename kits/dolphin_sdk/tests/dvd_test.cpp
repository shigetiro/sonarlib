// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's DVD library on a fixture disc in a host directory: files opened by path and by entry number, the
// current directory changed, reads synchronous and queued in interrupt context, a read canceled, a missing file
// refused and reported, and the disk ID read from sys/boot.bin. The same disc imported into a package: a file its
// importer left out as unused refused with the reason, and one left out as not converted yet ending the program.
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>
#include <sonar/fs.h>
#include <sonar/import.h>
#include <sonar/log.h>
#include <sonar/os.h>
#include <sonar/runtime.h>
#include <sonar/time.h>

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#if !defined(_WIN32)
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#endif

extern "C" {
void DVDInit(void);
int DVDOpen(char* file_name, sl_dolphin_sdk_dvd_file_info* file_info);
int DVDFastOpen(int32_t entrynum, sl_dolphin_sdk_dvd_file_info* file_info);
int DVDClose(sl_dolphin_sdk_dvd_file_info* file_info);
int32_t DVDReadPrio(sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset, int32_t prio);
int DVDReadAsyncPrio(sl_dolphin_sdk_dvd_file_info* file_info, void* addr, int32_t length, int32_t offset,
                     sl_dolphin_sdk_dvd_callback callback, int32_t prio);
int32_t DVDCancel(volatile sl_dolphin_sdk_dvd_command_block* block);
int DVDChangeDir(char* dir_name);
int32_t DVDConvertPathToEntrynum(char* path);
int DVDCheckDisk(void);
int32_t DVDGetCommandBlockStatus(const sl_dolphin_sdk_dvd_command_block* block);
int32_t DVDGetDriveStatus(void);
int32_t DVDGetTransferredSize(sl_dolphin_sdk_dvd_file_info* file_info);
sl_dolphin_sdk_dvd_disk_id* DVDGetCurrentDiskID(void);
}

namespace {

namespace fs = std::filesystem;

// The case's scratch directory: below the build directory, where ctest runs the test.
fs::path scratch(const char* name) {
#ifdef SONAR_TEST_TMP_DIR
    return fs::path(SONAR_TEST_TMP_DIR) / name;
#else
    return fs::current_path() / "tmp" / "kit_dolphin_sdk_dvd" / name;
#endif
}

void write_file(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

std::vector<uint8_t> pattern(size_t size, uint8_t seed) {
    std::vector<uint8_t> bytes(size);
    for (size_t i = 0; i < size; i++)
        bytes[i] = static_cast<uint8_t>(seed + i * 7);
    return bytes;
}

// A path an import leaves out of its package.
struct LeftPath {
    const char* path;
    sl_import_left kind;
    const char* reason;
};

// An extracted disc, sys/boot.bin and files/, mounted as "dvdtest:" and given to the glue as its disc; with
// `extracted` false, the files at the mount's root and no sys/. With `os`, core os runs deterministically and the
// test's thread is a game thread. With `left`, the mount is not the directory but a package imported from it: each
// of its files copied to its path, and the paths of `left` recorded as left out.
struct Disc {
    explicit Disc(const char* name, bool extracted = true, bool os = true, const std::vector<LeftPath>* left = nullptr)
        : dir(scratch(name)), package_dir(scratch((std::string(name) + "_package").c_str())) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::remove_all(package_dir, ec);
        const fs::path files = extracted ? dir / "files" : dir;
        if (extracted) {
            std::vector<uint8_t> boot(0x440, 0);
            std::memcpy(boot.data(), "GTSE8P", 6);
            boot[6] = 1;    // disk number
            boot[7] = 3;    // version
            boot[8] = 1;    // streaming
            boot[9] = 0x10; // stream buffer size
            const uint8_t magic[4] = {0xC2, 0x33, 0x9F, 0x3D};
            std::memcpy(boot.data() + 0x1C, magic, sizeof magic); // a GameCube disc's, which an import looks for
            boot[0x20] = 0xAA;
            write_file(dir / "sys" / "boot.bin", boot);
        }
        write_file(files / "a.bin", pattern(100, 1));
        write_file(files / "Data" / "b.txt", pattern(40, 2));
        write_file(files / "Data" / "Sub" / "c.bin", pattern(64, 3));
        write_file(files / "data2", pattern(8, 4));
        write_file(files / "z.bin", pattern(256, 5));
        if (os) {
            sl_os_desc desc{};
            desc.deterministic = 1;
            desc.time_fn = [](void* user) { return static_cast<std::atomic<uint64_t>*>(user)->load(); };
            desc.time_user = &ns;
            REQUIRE_EQ(sl_os_start(&desc), SL_OK);
            sl_os_thread_desc thread{};
            thread.name = "test-main";
            REQUIRE_EQ(sl_os_thread_attach(&thread, &self), SL_OK);
            attached = true;
        }
        sl_fs_desc fs_desc{};
        fs_desc.io_threads = 1;
        fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
        REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
        std::string root = dir.string();
        if (left) {
            REQUIRE(extracted);
            root = (package_dir / "disc.slpack").string();
            const std::string source = dir.string();
            const std::string cache = (package_dir / "cache").string();
            const sl_import_desc desc{source.c_str(), root.c_str(), cache.c_str(), "sl-test", 1};
            sl_import* imp = nullptr;
            REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
            for (const char* file : {"sys/boot.bin", "a.bin", "Data/b.txt", "Data/Sub/c.bin", "data2", "z.bin"}) {
                const sl_import_input input{file, 0, 0};
                const std::string to = std::strncmp(file, "sys/", 4) == 0 ? file : std::string("files/") + file;
                CHECK_EQ(sl_import_add_copy(imp, to.c_str(), &input), SL_OK);
            }
            for (const LeftPath& l : *left)
                CHECK_EQ(sl_import_leave(imp, l.path, l.kind, l.reason), SL_OK);
            REQUIRE_EQ(sl_import_finish(imp, nullptr), SL_OK);
        }
        const sl_mount_desc mount{.name = "dvdtest",
                                  .host_path = root.c_str(),
                                  .flags = SL_MOUNT_CASE_INSENSITIVE | (left ? uint32_t{SL_MOUNT_PACKAGE} : 0u),
                                  .importer = left ? "sl-test" : nullptr,
                                  .importer_version = left ? 1u : 0u};
        sl_mount mounted{};
        REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);
        sl_dolphin_sdk_desc sdk{};
        sdk.disc = "dvdtest:";
        REQUIRE_EQ(sl_dolphin_sdk_init(&sdk), SL_OK);
        DVDInit();
    }
    ~Disc() {
        sl_dolphin_sdk_shutdown();
        sl_fs_shutdown();
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::remove_all(package_dir, ec);
    }
    Disc(const Disc&) = delete;
    Disc& operator=(const Disc&) = delete;

    fs::path dir;
    fs::path package_dir;
    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    bool attached = false;
};

char* path(const char* p) { return const_cast<char*>(p); }

// The log's records while it lives, kept off the console.
struct Capture {
    struct Record {
        sl_log_level level;
        std::string module;
        std::string message;
    };
    std::vector<Record> records;
    sl_log_sink sink{};
    Capture() {
        REQUIRE_EQ(sl_log_add_sink(
                       [](void* user, const sl_log_record* record) {
                           static_cast<std::vector<Record>*>(user)->push_back(
                               {record->level, record->module ? record->module : "", record->message});
                       },
                       &records, &sink),
                   SL_OK);
        sl_log_set_console(0);
    }
    ~Capture() {
        sl_log_remove_sink(sink);
        sl_log_set_console(1);
    }
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;
};

// A 32-byte-aligned buffer, as the SDK's reads take.
struct alignas(32) Buffer {
    uint8_t bytes[512];
};

struct Completion {
    int calls = 0;
    int32_t result = 0;
    int in_interrupt = 0;
    sl_dolphin_sdk_dvd_file_info* file = nullptr;
};

Completion completions[4];

void record(int32_t result, sl_dolphin_sdk_dvd_file_info* file_info, Completion& c) {
    c.calls++;
    c.result = result;
    c.in_interrupt = sl_os_is_irq_active();
    c.file = file_info;
}

void done0(int32_t result, sl_dolphin_sdk_dvd_file_info* file_info) { record(result, file_info, completions[0]); }
void done1(int32_t result, sl_dolphin_sdk_dvd_file_info* file_info) { record(result, file_info, completions[1]); }

void reset_completions() {
    for (Completion& c : completions)
        c = Completion{};
}

} // namespace

TEST_CASE("files open by path and entry number, under the current directory, without case") {
    Disc disc("paths");
    sl_dolphin_sdk_dvd_file_info a{};
    sl_dolphin_sdk_dvd_file_info b{};
    REQUIRE(DVDOpen(path("a.bin"), &a));
    CHECK_EQ(a.length, 100u);
    CHECK_EQ(a.cb.state, 0);
    CHECK(a.callback == nullptr);
    CHECK_EQ(a.start_addr % 32, 0u);
    REQUIRE(DVDOpen(path("/DATA/b.TXT"), &b));
    CHECK_EQ(b.length, 40u);
    CHECK(b.start_addr != a.start_addr);

    // The table is sorted by path: "", "Data", "Data/Sub", "Data/Sub/c.bin", "Data/b.txt", "a.bin", "data2", "z.bin".
    CHECK_EQ(DVDConvertPathToEntrynum(path("/")), 0);
    CHECK_EQ(DVDConvertPathToEntrynum(path("Data")), 1);
    CHECK_EQ(DVDConvertPathToEntrynum(path("data/")), 1);
    CHECK_EQ(DVDConvertPathToEntrynum(path("Data/Sub/c.bin")), 3);
    CHECK_EQ(DVDConvertPathToEntrynum(path("data/b.txt")), 4);
    CHECK_EQ(DVDConvertPathToEntrynum(path("a.bin")), 5);
    CHECK_EQ(DVDConvertPathToEntrynum(path("./data2")), 6);
    CHECK_EQ(DVDConvertPathToEntrynum(path("Data/../z.bin")), 7);
    // A name followed by '/' must be a directory.
    CHECK_EQ(DVDConvertPathToEntrynum(path("a.bin/")), -1);

    sl_dolphin_sdk_dvd_file_info fast{};
    REQUIRE(DVDFastOpen(4, &fast));
    CHECK_EQ(fast.start_addr, b.start_addr);
    CHECK_EQ(fast.length, b.length);
    CHECK(!DVDFastOpen(1, &fast));
    CHECK(!DVDFastOpen(8, &fast));
    CHECK(!DVDFastOpen(-1, &fast));

    REQUIRE(DVDChangeDir(path("data")));
    CHECK_EQ(DVDConvertPathToEntrynum(path("b.txt")), 4);
    CHECK_EQ(DVDConvertPathToEntrynum(path("sub/C.BIN")), 3);
    CHECK_EQ(DVDConvertPathToEntrynum(path("../a.bin")), 5);
    CHECK_EQ(DVDConvertPathToEntrynum(path("/a.bin")), 5);
    CHECK_EQ(DVDConvertPathToEntrynum(path(".")), 1);
    CHECK_EQ(DVDConvertPathToEntrynum(path("..")), 0);
    CHECK_EQ(DVDConvertPathToEntrynum(path("")), 1);
    CHECK_EQ(DVDConvertPathToEntrynum(path("a.bin")), -1);
    REQUIRE(DVDChangeDir(path("Sub")));
    CHECK_EQ(DVDConvertPathToEntrynum(path("c.bin")), 3);
    CHECK(!DVDChangeDir(path("c.bin")));
    CHECK(!DVDChangeDir(path("nowhere")));
    REQUIRE(DVDChangeDir(path("/")));
    CHECK_EQ(DVDConvertPathToEntrynum(path("a.bin")), 5);
    CHECK(DVDClose(&a));
    CHECK(DVDClose(&b));
}

TEST_CASE("a missing file or a directory does not open, and each missing name is warned of once") {
    Capture log;
    {
        Disc disc("missing");
        log.records.clear();
        sl_dolphin_sdk_dvd_file_info file{};
        CHECK(!DVDOpen(path("nope.bin"), &file));
        CHECK(!DVDOpen(path("Data/nope.bin"), &file));
        CHECK(!DVDOpen(path("Data"), &file));
        CHECK(!DVDOpen(path("Data/"), &file));
        CHECK_EQ(DVDConvertPathToEntrynum(path("nope/b.txt")), -1);
        // The directories opened without a word: they are there.
        REQUIRE_EQ(log.records.size(), size_t{3});
        for (const Capture::Record& record : log.records) {
            CHECK_EQ(record.level, SL_LOG_WARN);
            CHECK_EQ(record.module.c_str(), "dvd");
        }
        CHECK_EQ(log.records[0].message.c_str(),
                 "DVDOpen(): 'dvdtest:files/nope.bin' was not found (each name is logged once)");
        CHECK_EQ(log.records[1].message.c_str(),
                 "DVDOpen(): 'dvdtest:files/Data/nope.bin' was not found (each name is logged once)");
        CHECK_EQ(log.records[2].message.c_str(),
                 "DVDConvertPathToEntrynum(): 'dvdtest:files/nope/b.txt' was not found (each name is logged once)");

        // The same files again, in another case, by another function and by other ways to them, say nothing more.
        CHECK(!DVDOpen(path("NOPE.bin"), &file));
        CHECK(!DVDOpen(path("/Data/../nope.bin"), &file));
        CHECK_EQ(DVDConvertPathToEntrynum(path("./nope.bin")), -1);
        REQUIRE(DVDChangeDir(path("Data")));
        CHECK(!DVDOpen(path("nope.bin"), &file));
        CHECK(!DVDOpen(path("../nope.bin"), &file));
        CHECK(!DVDOpen(path("Sub//nope.bin"), &file));
        CHECK_EQ(log.records.size(), size_t{3});

        // A directory that is not there, from the current one, and no path at all.
        CHECK(!DVDChangeDir(path("Nowhere")));
        CHECK(!DVDChangeDir(path("nowhere/")));
        CHECK(!DVDOpen(nullptr, &file));
        CHECK(!DVDOpen(nullptr, &file));
        REQUIRE_EQ(log.records.size(), size_t{5});
        CHECK_EQ(log.records[3].message.c_str(),
                 "DVDChangeDir(): 'dvdtest:files/Data/Nowhere' was not found (each name is logged once)");
        CHECK_EQ(log.records[4].message.c_str(), "DVDOpen(): '(null)' was not found (each name is logged once)");
    }
    // The next start of the kit forgets the names.
    Disc disc("missing");
    log.records.clear();
    sl_dolphin_sdk_dvd_file_info file{};
    CHECK(!DVDOpen(path("nope.bin"), &file));
    CHECK_EQ(log.records.size(), size_t{1});
}

TEST_CASE("missing names are logged up to a number of them, then one last line") {
    Disc disc("many_missing");
    Capture log;
    sl_dolphin_sdk_dvd_file_info file{};
    for (int round = 0; round < 2; round++) {
        for (int i = 0; i < 300; i++) {
            const std::string name = "missing_" + std::to_string(i) + ".bin";
            CHECK(!DVDOpen(path(name.c_str()), &file));
        }
    }
    REQUIRE_EQ(log.records.size(), size_t{257});
    CHECK_EQ(log.records[255].message.c_str(),
             "DVDOpen(): 'dvdtest:files/missing_255.bin' was not found (each name is logged once)");
    CHECK_EQ(log.records[256].message.c_str(), "256 names were not found; further ones are not logged");
}

TEST_CASE("a package's files open, and one its importer left out as unused is refused with the reason, once") {
    const std::vector<LeftPath> left = {
        {"files/Data/Scene.rel", SL_IMPORT_LEFT_PENDING, "step 16: the scenes"},
        {"files/movie.rel", SL_IMPORT_LEFT_UNUSED, "the port plays no movies"},
        {"files/Data/Shop.rel", SL_IMPORT_LEFT_DEFERRED, "step 17: the shop's stock"},
    };
    Disc disc("left", true, true, &left);
    Capture log;
    const sl_dolphin_sdk_dvd_disk_id* id = DVDGetCurrentDiskID();
    REQUIRE(id != nullptr);
    CHECK_EQ(std::memcmp(id->game_name, "GTSE", 4), 0);
    sl_dolphin_sdk_dvd_file_info file{};
    REQUIRE(DVDOpen(path("data/SUB/c.bin"), &file));
    Buffer buffer{};
    CHECK_EQ(DVDReadPrio(&file, buffer.bytes, 64, 0, 2), 64);
    CHECK_EQ(std::memcmp(buffer.bytes, pattern(64, 3).data(), 64), 0);
    CHECK(DVDClose(&file));
    CHECK_EQ(log.records.size(), size_t{0});

    CHECK(!DVDOpen(path("MOVIE.rel"), &file));
    CHECK(!DVDOpen(path("movie.rel"), &file));
    CHECK_EQ(DVDConvertPathToEntrynum(path("/Data/../movie.rel")), -1);
    REQUIRE_EQ(log.records.size(), size_t{1});
    CHECK_EQ(log.records[0].level, SL_LOG_INFO);
    CHECK_EQ(log.records[0].message.c_str(), "DVDOpen(): 'dvdtest:files/MOVIE.rel' is not in the package: the port "
                                             "has no use for it (the port plays no movies)");
    // A name the importer never saw is warned of as on any disc.
    CHECK(!DVDOpen(path("Data/other.rel"), &file));
    REQUIRE_EQ(log.records.size(), size_t{2});
    CHECK_EQ(log.records[1].level, SL_LOG_WARN);
    CHECK_EQ(log.records[1].message.c_str(),
             "DVDOpen(): 'dvdtest:files/Data/other.rel' was not found (each name is logged once)");
    // A file not converted yet that the game asks for ahead of its use is refused too, as an error, once.
    CHECK(!DVDOpen(path("Data/Shop.rel"), &file));
    CHECK_EQ(DVDConvertPathToEntrynum(path("data/shop.REL")), -1);
    REQUIRE_EQ(log.records.size(), size_t{3});
    CHECK_EQ(log.records[2].level, SL_LOG_ERROR);
    CHECK_EQ(log.records[2].message.c_str(),
             "DVDOpen(): 'dvdtest:files/Data/Shop.rel' is not in the package: the port does not convert it yet (step "
             "17: the shop's stock). The game goes on until what uses the file, which fails.");
}

#if !defined(_WIN32)
namespace {

// Asks for the file the package's importer left out as not converted yet, in a child, by `ask`; gives how the
// child ended and what it wrote to stderr, where the log's console goes.
int ask_in_child(void (*ask)(), std::string* said) {
    int fds[2];
    REQUIRE_EQ(pipe(fds), 0);
    std::fflush(nullptr);
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        // The child's end is the one the test expects: the host keeps no core dump of it.
        const rlimit no_core{0, 0};
        setrlimit(RLIMIT_CORE, &no_core);
        // Nothing leaves this block but by ending the child: a failed REQUIRE would otherwise run the rest of the
        // test program a second time.
        try {
            static const std::vector<LeftPath> left = {
                {"files/Data/Scene.rel", SL_IMPORT_LEFT_PENDING, "step 16: the scenes"},
            };
            Disc disc("pending", true, true, &left);
            ask();
        } catch (...) {
            _Exit(12); // the fixture failed
        }
        _Exit(11); // the kit let the game go on
    }
    close(fds[1]);
    char bytes[512];
    for (;;) {
        const ssize_t count = read(fds[0], bytes, sizeof bytes);
        if (count > 0)
            said->append(bytes, static_cast<size_t>(count));
        else if (count == 0 || errno != EINTR)
            break;
    }
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return status;
}

} // namespace

TEST_CASE("asking for a file the importer left out as not converted yet ends the program, naming it") {
    static sl_dolphin_sdk_dvd_file_info file{};
    const struct {
        void (*ask)();
        const char* line;
    } cases[] = {
        {[] { DVDOpen(path("data/scene.REL"), &file); },
         "DVDOpen(): 'dvdtest:files/data/scene.REL' is not in the package: the port does not convert it yet (step "
         "16: the scenes). The game cannot go on without a file the disc has."},
        {[] {
             DVDChangeDir(path("Data/Sub"));
             DVDConvertPathToEntrynum(path("../Scene.rel"));
         },
         "DVDConvertPathToEntrynum(): 'dvdtest:files/Data/Scene.rel' is not in the package: the port does not "
         "convert it yet (step 16: the scenes). The game cannot go on without a file the disc has."},
    };
    for (const auto& c : cases) {
        std::string said;
        const int status = ask_in_child(c.ask, &said);
        REQUIRE(WIFSIGNALED(status));
        CHECK_EQ(WTERMSIG(status), SIGABRT);
        if (said.find(c.line) == std::string::npos)
            sonar::test::fail(__FILE__, __LINE__, said.c_str());
    }
}
#endif

TEST_CASE("a synchronous read returns its length, with zeros past the file's end") {
    Disc disc("sync");
    sl_dolphin_sdk_dvd_file_info file{};
    REQUIRE(DVDOpen(path("a.bin"), &file));
    Buffer buffer{};
    const std::vector<uint8_t> expected = pattern(100, 1);
    CHECK_EQ(DVDReadPrio(&file, buffer.bytes, 64, 0, 2), 64);
    CHECK_EQ(std::memcmp(buffer.bytes, expected.data(), 64), 0);
    CHECK_EQ(file.cb.state, 0);
    CHECK_EQ(file.cb.transferred_size, 64u);
    CHECK_EQ(file.cb.offset, file.start_addr);
    CHECK_EQ(DVDGetTransferredSize(&file), 64);

    std::memset(buffer.bytes, 0xFF, sizeof buffer.bytes);
    CHECK_EQ(DVDReadPrio(&file, buffer.bytes, 32, 96, 2), 32);
    CHECK_EQ(std::memcmp(buffer.bytes, expected.data() + 96, 4), 0);
    for (int i = 4; i < 32; i++)
        CHECK_EQ(buffer.bytes[i], 0);
    CHECK_EQ(buffer.bytes[32], 0xFF);
    CHECK_EQ(file.cb.offset, file.start_addr + 96);

    // Outside the file, as the SDK's check finds it.
    CHECK_EQ(DVDReadPrio(&file, buffer.bytes, 32, 100, 2), -1);
    CHECK_EQ(file.cb.state, -1);
    CHECK_EQ(DVDReadPrio(&file, buffer.bytes, 96, 64, 2), -1);
    CHECK_EQ(DVDReadPrio(&file, buffer.bytes, 32, -4, 2), -1);

    sl_dolphin_sdk_dvd_file_info deep{};
    REQUIRE(DVDOpen(path("Data/Sub/c.bin"), &deep));
    CHECK_EQ(DVDReadPrio(&deep, buffer.bytes, 64, 0, 2), 64);
    CHECK_EQ(std::memcmp(buffer.bytes, pattern(64, 3).data(), 64), 0);
}

TEST_CASE("asynchronous reads queue and complete in interrupt context") {
    Disc disc("async");
    reset_completions();
    sl_dolphin_sdk_dvd_file_info a{};
    sl_dolphin_sdk_dvd_file_info z{};
    REQUIRE(DVDOpen(path("a.bin"), &a));
    REQUIRE(DVDOpen(path("z.bin"), &z));
    Buffer first{};
    Buffer second{};
    CHECK_EQ(DVDCheckDisk(), 1);
    CHECK_EQ(DVDGetDriveStatus(), 0);
    CHECK(DVDReadAsyncPrio(&a, first.bytes, 96, 0, done0, 2));
    CHECK(DVDReadAsyncPrio(&z, second.bytes, 128, 64, done1, 2));

    // Nothing ran yet: the first block is busy, the second waits.
    CHECK_EQ(completions[0].calls, 0);
    CHECK_EQ(completions[1].calls, 0);
    CHECK_EQ(a.cb.state, 1);
    CHECK_EQ(z.cb.state, 2);
    CHECK_EQ(a.cb.command, 1u);
    CHECK_EQ(a.cb.length, 96u);
    CHECK_EQ(z.cb.offset, z.start_addr + 64);
    CHECK(a.callback == done0);

    // A status call is where the disc's interrupt runs.
    CHECK_EQ(DVDGetCommandBlockStatus(&a.cb), 0);
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(completions[0].result, 96);
    CHECK_EQ(completions[0].in_interrupt, 1);
    CHECK(completions[0].file == &a);
    CHECK_EQ(completions[1].calls, 1);
    CHECK_EQ(completions[1].result, 128);
    CHECK_EQ(completions[1].in_interrupt, 1);
    CHECK_EQ(DVDGetCommandBlockStatus(&z.cb), 0);
    CHECK_EQ(DVDGetTransferredSize(&a), 96);
    CHECK_EQ(DVDGetTransferredSize(&z), 128);
    CHECK_EQ(DVDGetDriveStatus(), 0);
    CHECK_EQ(std::memcmp(first.bytes, pattern(100, 1).data(), 96), 0);
    CHECK_EQ(std::memcmp(second.bytes, pattern(256, 5).data() + 64, 128), 0);
    CHECK(DVDClose(&a));
    CHECK(DVDClose(&z));
}

TEST_CASE("the drive is busy while a read is queued, and a waiting read reads none yet") {
    Disc disc("drive");
    reset_completions();
    sl_dolphin_sdk_dvd_file_info a{};
    sl_dolphin_sdk_dvd_file_info z{};
    REQUIRE(DVDOpen(path("a.bin"), &a));
    REQUIRE(DVDOpen(path("z.bin"), &z));
    Buffer first{};
    Buffer second{};
    // With interrupts disabled the status calls cannot run the interrupt.
    const int disabled = sl_os_irq_disable();
    CHECK(DVDReadAsyncPrio(&a, first.bytes, 64, 0, done0, 2));
    CHECK(DVDReadAsyncPrio(&z, second.bytes, 64, 0, done1, 2));
    CHECK_EQ(DVDGetDriveStatus(), 1);
    CHECK_EQ(DVDGetCommandBlockStatus(&a.cb), 1);
    CHECK_EQ(DVDGetCommandBlockStatus(&z.cb), 2);
    CHECK_EQ(DVDGetTransferredSize(&z), 0);
    CHECK_EQ(completions[0].calls, 0);
    sl_os_irq_restore(disabled);
    CHECK_EQ(DVDGetDriveStatus(), 0);
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(completions[1].calls, 1);
}

TEST_CASE("a canceled read calls back canceled and the next read still completes") {
    Disc disc("cancel");
    reset_completions();
    sl_dolphin_sdk_dvd_file_info a{};
    sl_dolphin_sdk_dvd_file_info z{};
    REQUIRE(DVDOpen(path("a.bin"), &a));
    REQUIRE(DVDOpen(path("z.bin"), &z));
    Buffer first{};
    Buffer second{};
    CHECK(DVDReadAsyncPrio(&a, first.bytes, 64, 0, done0, 2));
    CHECK(DVDReadAsyncPrio(&z, second.bytes, 64, 0, done1, 2));
    CHECK_EQ(DVDCancel(&a.cb), 0);
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(completions[0].result, -3);
    CHECK_EQ(completions[0].in_interrupt, 0);
    CHECK_EQ(a.cb.state, 10);
    // The waiting read is now the busy one.
    CHECK_EQ(z.cb.state, 1);
    CHECK_EQ(DVDGetCommandBlockStatus(&z.cb), 0);
    CHECK_EQ(completions[1].calls, 1);
    CHECK_EQ(completions[1].result, 64);
    CHECK_EQ(completions[0].calls, 1);
    // An idle block cancels without a callback.
    CHECK_EQ(DVDCancel(&z.cb), 0);
    CHECK_EQ(completions[1].calls, 1);
    CHECK_EQ(z.cb.state, 0);
    // DVDClose cancels a queued read.
    CHECK(DVDReadAsyncPrio(&z, second.bytes, 64, 0, done1, 2));
    CHECK(DVDClose(&z));
    CHECK_EQ(completions[1].calls, 2);
    CHECK_EQ(completions[1].result, -3);
    CHECK_EQ(DVDGetDriveStatus(), 0);
    CHECK_EQ(completions[1].calls, 2);
}

TEST_CASE("a read the interrupt cannot finish completes before it returns, and a bad one calls back fatal") {
    Disc disc("no_os", true, false);
    reset_completions();
    sl_dolphin_sdk_dvd_file_info a{};
    REQUIRE(DVDOpen(path("a.bin"), &a));
    Buffer buffer{};
    CHECK(DVDReadAsyncPrio(&a, buffer.bytes, 64, 32, done0, 2));
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(completions[0].result, 64);
    CHECK_EQ(completions[0].in_interrupt, 0);
    CHECK_EQ(a.cb.state, 0);
    CHECK_EQ(std::memcmp(buffer.bytes, pattern(100, 1).data() + 32, 64), 0);
    CHECK(DVDReadAsyncPrio(&a, buffer.bytes, 32, 128, done0, 2));
    CHECK_EQ(completions[0].calls, 2);
    CHECK_EQ(completions[0].result, -1);
    CHECK_EQ(a.cb.state, -1);
}

TEST_CASE("the disk ID is sys/boot.bin's header, or zeros on a disc without one") {
    {
        Disc disc("disk_id");
        const sl_dolphin_sdk_dvd_disk_id* id = DVDGetCurrentDiskID();
        REQUIRE(id != nullptr);
        CHECK_EQ(std::memcmp(id->game_name, "GTSE", 4), 0);
        CHECK_EQ(std::memcmp(id->company, "8P", 2), 0);
        CHECK_EQ(id->disk_number, 1);
        CHECK_EQ(id->game_version, 3);
        CHECK_EQ(id->streaming, 1);
        CHECK_EQ(id->stream_buf_size, 0x10);
        // The root is files/: sys/ is not on the disc.
        CHECK_EQ(DVDConvertPathToEntrynum(path("sys/boot.bin")), -1);
        CHECK_EQ(DVDConvertPathToEntrynum(path("a.bin")), 5);
    }
    {
        Disc disc("plain", false);
        const sl_dolphin_sdk_dvd_disk_id* id = DVDGetCurrentDiskID();
        static const uint8_t zeros[32] = {};
        CHECK_EQ(std::memcmp(id, zeros, sizeof zeros), 0);
        CHECK_EQ(DVDConvertPathToEntrynum(path("a.bin")), 5);
        sl_dolphin_sdk_dvd_file_info file{};
        CHECK(DVDOpen(path("data2"), &file));
        CHECK_EQ(file.length, 8u);
    }
}

TEST_CASE("real-time async DVD reads complete via fs interrupt and DVDCancel never deadlocks") {
    const fs::path dir = scratch("rt_async");
    std::error_code ec;
    fs::remove_all(dir, ec);
    const std::vector<uint8_t> big = pattern(65536, 9);
    write_file(dir / "big.bin", big);

    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);

    sl_os_desc os_desc{};
    os_desc.deterministic = 0;
    REQUIRE_EQ(sl_os_start(&os_desc), SL_OK);
    sl_os_thread_desc thread{};
    thread.name = "dvd-rt-main";
    thread.priority = 16;
    sl_os_thread self{};
    REQUIRE_EQ(sl_os_thread_attach(&thread, &self), SL_OK);

    sl_fs_desc fs_desc{};
    fs_desc.io_threads = 1;
    fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
    sl_mount_desc mount{};
    mount.name = "dvdrt";
    const std::string host_path = dir.string();
    mount.host_path = host_path.c_str();
    sl_mount mounted{};
    REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);

    sl_runtime_desc rt_desc{};
    rt_desc.deterministic = 0;
    REQUIRE_EQ(sl_runtime_start(&rt_desc), SL_OK);

    sl_dolphin_sdk_desc sdk{};
    sdk.disc = "dvdrt:";
    REQUIRE_EQ(sl_dolphin_sdk_init(&sdk), SL_OK);
    DVDInit();

    sl_dolphin_sdk_dvd_file_info f0{};
    sl_dolphin_sdk_dvd_file_info f1{};
    REQUIRE(DVDOpen(path("big.bin"), &f0));
    REQUIRE(DVDOpen(path("big.bin"), &f1));

    // Normal real-time async read completes via fs_interrupt on the OS CPU.
    std::vector<uint8_t> dst0(65536, 0);
    std::vector<uint8_t> dst1(65536, 0);
    reset_completions();
    REQUIRE(DVDReadAsyncPrio(&f0, dst0.data(), 65536, 0, done0, 2));
    for (int tries = 0; tries < 500 && DVDGetCommandBlockStatus(&f0.cb) != 0; ++tries) {
        sl_os_token_release();
        sl_time_sleep_ns(1000000u);
        sl_os_token_acquire();
    }
    CHECK_EQ(DVDGetCommandBlockStatus(&f0.cb), 0);
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(completions[0].result, 65536);
    CHECK_EQ(completions[0].in_interrupt, 1);
    CHECK_EQ(std::memcmp(dst0.data(), big.data(), big.size()), 0);

    // Canceling an active + queued read (and canceling with IRQs disabled) never deadlocks.
    reset_completions();
    REQUIRE(DVDReadAsyncPrio(&f0, dst0.data(), 65536, 0, done0, 2));
    REQUIRE(DVDReadAsyncPrio(&f1, dst1.data(), 65536, 0, done1, 2));
    CHECK_EQ(DVDCancel(&f0.cb), 0);
    CHECK_EQ(DVDCancel(&f1.cb), 0);
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(completions[1].calls, 1);

    // Canceling an active read while a lower-priority busy-wait OS thread is runnable (as CRI ADX's adx_lock does)
    // must never release the OS CPU token to the busy-wait thread and deadlock.
    struct BusyGuard {
        std::atomic<bool> stop{false};
        std::atomic<uint32_t> spins{0};
    } guard;
    sl_os_thread_desc busy_desc{};
    busy_desc.name = "dvd-busy-guard";
    busy_desc.priority = 8;
    busy_desc.entry = [](void* arg) -> void* {
        auto* g = static_cast<BusyGuard*>(arg);
        while (!g->stop.load(std::memory_order_acquire))
            g->spins.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    };
    busy_desc.arg = &guard;
    const sl_os_thread busy_thread = sl_os_thread_create(&busy_desc);
    REQUIRE(busy_thread.id != 0);
    REQUIRE_EQ(sl_os_thread_start(busy_thread), SL_OK);
    reset_completions();
    REQUIRE(DVDReadAsyncPrio(&f0, dst0.data(), 65536, 0, done0, 2));
    CHECK_EQ(DVDCancel(&f0.cb), 0);
    CHECK_EQ(completions[0].calls, 1);
    CHECK_EQ(guard.spins.load(std::memory_order_relaxed), 0u);
    guard.stop.store(true, std::memory_order_release);
    REQUIRE_EQ(sl_os_thread_join(busy_thread, nullptr), SL_OK);
    sl_os_thread_destroy(busy_thread);

    reset_completions();
    const int was = sl_os_irq_disable();
    REQUIRE(DVDReadAsyncPrio(&f0, dst0.data(), 65536, 0, done0, 2));
    CHECK_EQ(DVDCancel(&f0.cb), 0);
    sl_os_irq_restore(was);
    // Drain any in-flight completion cleanly before freeing stack buffers.
    for (int tries = 0; tries < 200 && DVDGetDriveStatus() != 0; ++tries) {
        sl_os_token_release();
        sl_time_sleep_ns(1000000u);
        sl_os_token_acquire();
    }
    CHECK_EQ(DVDClose(&f0), 1);
    CHECK_EQ(DVDClose(&f1), 1);

    sl_dolphin_sdk_shutdown();
    sl_runtime_stop();
    sl_fs_shutdown();
    sl_os_thread_exit(nullptr);
    sl_os_stop();
    sl_shutdown();
    fs::remove_all(dir, ec);
}
