// SPDX-License-Identifier: GPL-3.0-or-later
// Log files, the log tail and crash reports (sonar/log.h).
#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include "log/crash.hpp"
#include "log/log_file.hpp"
#include "runtime/settings.hpp"

#include <sonar/fs.h>
#include <sonar/base/config.h>
#include <sonar/log.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#if !defined(SL_PLATFORM_WINDOWS)
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SL_TEST_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SL_TEST_SANITIZED 1
#endif
#endif
#ifndef SL_TEST_SANITIZED
#define SL_TEST_SANITIZED 0
#endif

using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;

namespace {

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

size_t occurrences(const std::string& text, const std::string& part) {
    size_t count = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
        ++count;
    return count;
}

// The names in `dir` that start with `prefix` and end with `suffix`, sorted.
std::vector<std::string> files(const std::string& dir, const std::string& prefix, const std::string& suffix) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (name.size() >= prefix.size() + suffix.size() && name.starts_with(prefix) && name.ends_with(suffix))
            names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

sl_log_record record(sl_log_level level, const char* message, uint64_t time_ns) {
    return {level, "test", message, __FILE__, __LINE__, time_ns, 0};
}

// Starts the library and, with a root, the file system on it; stops both at the end of the case.
class Library {
  public:
    explicit Library(const char* root = nullptr, uint32_t flags = 0) {
        sl_log_set_console(0);
        sl_init_desc desc{};
        desc.app_name = "log-test";
        desc.port_version = "1.2.3";
        desc.flags = flags;
        REQUIRE_EQ(sl_init(&desc), SL_OK);
        if (root)
            start_fs(root);
    }
    ~Library() {
        sl_fs_shutdown();
        sl_shutdown();
        sl_log_set_console(1);
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    static void start_fs(const char* root) {
        sl_fs_desc fs{};
        fs.app_name = "log-test";
        fs.user_root = root;
        fs.io_threads = 1;
        REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    }
};

std::string log_file_path() {
    char path[SL_FS_PATH_SIZE];
    if (sl_log_file_path(path, sizeof path, nullptr) != SL_OK)
        return {};
    return path;
}

} // namespace

TEST_CASE("format_utc spells UTC dates") {
    char out[24];
    CHECK_EQ(sonar::format_utc(0, false, out), size_t{19});
    CHECK_EQ(out, "1970-01-01 00:00:00");
    sonar::format_utc(951782400, true, out); // a leap day
    CHECK_EQ(out, "20000229-000000");
    sonar::format_utc(1700000000, false, out);
    CHECK_EQ(out, "2023-11-14 22:13:20");
}

TEST_CASE("records format as the console prints them") {
    char line[64];
    const sl_log_record r = record(SL_LOG_WARN, "disk full", 1'500'000'000);
    CHECK_EQ(sonar::format_record(r, line, sizeof line), std::strlen("[   1.500] warn  test: disk full\n"));
    CHECK_EQ(line, "[   1.500] warn  test: disk full\n");
    // Cut lines keep their newline.
    char small[12];
    CHECK_EQ(sonar::format_record(r, small, sizeof small), size_t{11});
    CHECK_EQ(small, "[   1.500]\n");
}

TEST_CASE("the log tail keeps the last records in order") {
    static sonar::LogTail tail;
    tail.clear();
    auto lines = [&](uint64_t from) {
        std::vector<std::string> out;
        tail.for_each(from, [&](const char* line, size_t size) { out.emplace_back(line, size); });
        return out;
    };
    CHECK(lines(0).empty());
    for (int i = 0; i < SL_LOG_TAIL_RECORDS + 10; ++i) {
        const std::string line = "line " + std::to_string(i) + "\n";
        tail.push(line.data(), line.size());
    }
    CHECK_EQ(tail.count(), uint64_t{SL_LOG_TAIL_RECORDS + 10});
    const std::vector<std::string> kept = lines(0);
    REQUIRE_EQ(kept.size(), size_t{SL_LOG_TAIL_RECORDS});
    CHECK_EQ(kept.front(), std::string("line 10\n"));
    CHECK_EQ(kept.back(), "line " + std::to_string(SL_LOG_TAIL_RECORDS + 9) + "\n");
    // Starting later than the oldest kept record.
    const std::vector<std::string> later = lines(SL_LOG_TAIL_RECORDS + 8);
    REQUIRE_EQ(later.size(), size_t{2});
    CHECK_EQ(later[0], "line " + std::to_string(SL_LOG_TAIL_RECORDS + 8) + "\n");

    // A long line is cut, newline kept.
    const std::string long_line(1000, 'x');
    tail.push(long_line.data(), long_line.size());
    const std::vector<std::string> last = lines(tail.count() - 1);
    REQUIRE_EQ(last.size(), size_t{1});
    CHECK_EQ(last[0].size(), size_t{SL_LOG_TAIL_LINE - 1});
    CHECK_EQ(last[0].back(), '\n');
}

TEST_CASE("the log file writes at warn, when full, after an interval and on flush") {
    TempDir tmp("buffer");
    const std::string path = tmp / "log.txt";
    static sonar::LogFile file;
    REQUIRE(file.open(path.c_str()));
    char line[128];
    auto append = [&](sl_log_level level, const char* message, uint64_t time_ns) {
        const sl_log_record r = record(level, message, time_ns);
        const size_t size = sonar::format_record(r, line, sizeof line);
        file.append(line, size, level, time_ns);
    };

    append(SL_LOG_INFO, "first", 5'000'000'000);
    append(SL_LOG_INFO, "second", 5'500'000'000);
    CHECK(read_host_file(path).empty());
    append(SL_LOG_WARN, "warning", 5'600'000'000);
    std::string text = read_host_file(path);
    CHECK(contains(text, "first") && contains(text, "second") && contains(text, "warning"));

    // A second after the last write.
    append(SL_LOG_INFO, "soon", 6'000'000'000);
    CHECK(!contains(read_host_file(path), "soon"));
    append(SL_LOG_INFO, "later", 6'600'000'000);
    text = read_host_file(path);
    CHECK(contains(text, "soon") && contains(text, "later"));

    // A full buffer.
    for (int i = 0; i < 2000; ++i)
        append(SL_LOG_DEBUG, "filler", 6'600'000'000);
    const size_t written = read_host_file(path).size();
    CHECK(written > sonar::LogFile::buffer_size);
    CHECK(written < 2000 * 40);

    append(SL_LOG_INFO, "flushed", 6'700'000'000);
    file.flush();
    CHECK(contains(read_host_file(path), "flushed"));
    append(SL_LOG_INFO, "closing", 6'800'000'000);
    file.close();
    CHECK(contains(read_host_file(path), "closing"));
    CHECK_EQ(occurrences(read_host_file(path), "first"), size_t{1});
}

TEST_CASE("records reach the log file under user:logs") {
    TempDir tmp("records");
    Library library;
    CHECK_EQ(sl_log_file_path(nullptr, 0, nullptr), SL_ERROR_NOT_FOUND);
    SL_INFO("test", "before the file system");
    Library::start_fs(tmp.str().c_str());

    const std::string path = log_file_path();
    REQUIRE(!path.empty());
    CHECK_EQ(std::filesystem::path(path).parent_path(), std::filesystem::path(tmp / "logs"));
    const std::string name = std::filesystem::path(path).filename().string();
    CHECK(name.starts_with("log-") && name.ends_with(".log"));
    size_t length = 0;
    char small[4];
    CHECK_EQ(sl_log_file_path(small, sizeof small, &length), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(length, path.size());

    // The file starts with the tail, so it has the records from before it opened.
    std::string text = read_host_file(path);
    CHECK(contains(text, "info  test: before the file system\n"));
    CHECK(contains(text, "sonarlib 0."));
    CHECK(contains(text, "version 1.2.3"));

    SL_INFO("test", "buffered");
    CHECK(!contains(read_host_file(path), "buffered"));
    sl_log_flush();
    CHECK(contains(read_host_file(path), "buffered"));
    SL_WARN("test", "at once");
    CHECK(contains(read_host_file(path), "warn  test: at once\n"));

    // Closing with the file system and reopening the same file, with what came in between.
    SL_INFO("test", "kept until shutdown");
    sl_fs_shutdown();
    CHECK(contains(read_host_file(path), "kept until shutdown"));
    CHECK_EQ(sl_log_file_path(nullptr, 0, nullptr), SL_ERROR_NOT_FOUND);
    SL_INFO("test", "between file systems");
    CHECK(!contains(read_host_file(path), "between file systems"));
    Library::start_fs(tmp.str().c_str());
    CHECK_EQ(log_file_path(), path);
    text = read_host_file(path);
    CHECK(contains(text, "between file systems"));
    CHECK_EQ(occurrences(text, "before the file system"), size_t{1});
    CHECK_EQ(files(tmp / "logs", "log-", ".log").size(), size_t{1});
}

TEST_CASE("a log directory of the port's has the log from sl_init to sl_shutdown, apart from the file system") {
    TempDir tmp("own_dir");
    const std::string own = tmp / "own/logs"; // made, parents too
    sl_log_set_console(0);
    sl_init_desc desc{};
    desc.app_name = "log-test";
    desc.log_dir = own.c_str();
    REQUIRE_EQ(sl_init(&desc), SL_OK);
    SL_INFO("test", "before the file system");
    const std::string path = log_file_path();
    REQUIRE(!path.empty());
    CHECK_EQ(std::filesystem::path(path).parent_path(), std::filesystem::path(own));
    // The file system neither moves it nor closes it.
    Library::start_fs((tmp / "user").c_str());
    CHECK_EQ(log_file_path(), path);
    sl_fs_shutdown();
    CHECK_EQ(log_file_path(), path);
    SL_INFO("test", "after the file system");
    sl_shutdown();
    sl_log_set_console(1);
    const std::string text = read_host_file(path);
    CHECK(contains(text, "info  test: before the file system\n"));
    CHECK(contains(text, "info  test: after the file system\n"));
    CHECK(files(tmp / "user/logs", "log-", ".log").empty());

    // The next run without one logs to user:logs again.
    Library library(tmp.str().c_str());
    CHECK_EQ(std::filesystem::path(log_file_path()).parent_path(), std::filesystem::path(tmp / "logs"));
}

TEST_CASE("the port sets how many logs and crash reports are kept") {
    TempDir tmp("kept");
    const std::string logs = tmp / "logs";
    for (int i = 1; i <= 4; ++i) {
        const std::string stamp = "2000010" + std::to_string(i) + "-120000-" + std::to_string(100 + i);
        write_host_file(logs + "/log-" + stamp + ".log", "old\n");
        write_host_file(logs + "/crash-" + stamp + ".txt", "old\n");
    }
    sl_log_set_console(0);
    sl_init_desc desc{};
    desc.log_dir = logs.c_str();
    desc.log_files_kept = 2;
    desc.crash_reports_kept = 2;
    REQUIRE_EQ(sl_init(&desc), SL_OK);
    const std::vector<std::string> kept_logs = files(logs, "log-", ".log");
    REQUIRE_EQ(kept_logs.size(), size_t{2});
    CHECK_EQ(kept_logs[0], std::string("log-20000104-120000-104.log"));
    const std::vector<std::string> reports = files(logs, "crash-", ".txt");
    REQUIRE_EQ(reports.size(), size_t{1});
    CHECK_EQ(reports[0], std::string("crash-20000104-120000-104.txt"));
    sl_shutdown();
    sl_log_set_console(1);
}

TEST_CASE("SL_INIT_NO_LOG_FILE writes no log file") {
    TempDir tmp("no_file");
    Library library(tmp.str().c_str(), SL_INIT_NO_LOG_FILE);
    SL_WARN("test", "nowhere");
    CHECK_EQ(sl_log_file_path(nullptr, 0, nullptr), SL_ERROR_NOT_FOUND);
    CHECK(files(tmp / "logs", "log-", ".log").empty());
}

TEST_CASE("opening a log file deletes the oldest logs, reports and minidumps") {
    TempDir tmp("rotation");
    const std::string logs = tmp / "logs";
    for (int i = 1; i <= 7; ++i) {
        const std::string stamp = "2000010" + std::to_string(i) + "-120000-" + std::to_string(100 + i);
        write_host_file(logs + "/log-" + stamp + ".log", "old\n");
        write_host_file(logs + "/crash-" + stamp + ".txt", "old\n");
        if (i <= 2)
            write_host_file(logs + "/crash-" + stamp + ".dmp", "old\n");
    }
    write_host_file(logs + "/notes.txt", "mine\n");
    write_host_file(logs + "/log-notes.txt", "mine\n");
    std::filesystem::create_directories(logs + "/log-dir.log");

    Library library(tmp.str().c_str());
    const std::vector<std::string> kept_logs = files(logs, "log-", ".log");
    REQUIRE_EQ(kept_logs.size(), size_t{SL_LOG_FILES_KEPT + 1}); // the directory is never touched
    CHECK_EQ(kept_logs[0], std::string("log-20000104-120000-104.log"));
    CHECK(std::find(kept_logs.begin(), kept_logs.end(), std::filesystem::path(log_file_path()).filename().string()) !=
          kept_logs.end());
    const std::vector<std::string> reports = files(logs, "crash-", ".txt");
    REQUIRE_EQ(reports.size(), size_t{SL_LOG_CRASH_REPORTS_KEPT - 1});
    CHECK_EQ(reports[0], std::string("crash-20000104-120000-104.txt"));
    CHECK_EQ(files(logs, "crash-", ".dmp").size(), size_t{2});
    CHECK(sonar::test::host_exists(logs + "/notes.txt"));
    CHECK(sonar::test::host_exists(logs + "/log-notes.txt"));
    CHECK(sonar::test::host_exists(logs + "/log-dir.log"));
}

TEST_CASE("the settings snapshot lists the values in effect") {
    Library library;
    CHECK(sonar::settings_snapshot().empty());
    static const char* const backends[] = {"auto", "vulkan"};
    sl_setting_desc desc{};
    sl_setting setting{};
    desc.key = "port.video.vsync";
    desc.type = SL_SETTING_BOOL;
    desc.default_int = 1;
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);
    desc = {};
    desc.key = "port.audio.volume";
    desc.type = SL_SETTING_INT;
    desc.default_int = 100;
    desc.max_int = 100;
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(setting, 40), SL_OK);
    desc = {};
    desc.key = "port.video.scale";
    desc.type = SL_SETTING_FLOAT;
    desc.default_float = 1.5;
    desc.max_float = 4.0;
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);
    desc = {};
    desc.key = "port.player.name";
    desc.type = SL_SETTING_STRING;
    desc.default_string = "say \"hi\"\n";
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);
    REQUIRE_EQ(sl_settings_override("port.video.backend=vulkan"), SL_OK);
    desc = {};
    desc.key = "port.video.backend";
    desc.type = SL_SETTING_CHOICE;
    desc.choices = backends;
    desc.choice_count = 2;
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);

    const std::string snapshot(sonar::settings_snapshot());
    CHECK_EQ(snapshot, std::string("port.video.vsync = true\n"
                                   "port.audio.volume = 40\n"
                                   "port.video.scale = 1.5\n"
                                   "port.player.name = \"say \\\"hi\\\"\\u000A\"\n"
                                   "port.video.backend = \"vulkan\" # override\n"));
}

TEST_CASE("describe leaves out what does not fit and says so") {
    sonar::Settings settings;
    for (const char* key : {"port.a", "port.b"}) {
        sl_setting_desc desc{};
        desc.key = key;
        desc.type = SL_SETTING_INT;
        desc.default_int = 1;
        desc.max_int = 9;
        uint32_t id = 0;
        REQUIRE_EQ(settings.declare(desc, id), SL_OK);
    }
    char out[64];
    CHECK_EQ(settings.describe(out, sizeof out), std::strlen("port.a = 1\nport.b = 1\n"));
    CHECK_EQ(out, "port.a = 1\nport.b = 1\n");
    CHECK_EQ(settings.describe(out, 40), std::strlen("port.a = 1\n# more settings than fit\n"));
    CHECK_EQ(out, "port.a = 1\n# more settings than fit\n");
    CHECK_EQ(settings.describe(out, 8), size_t{0});
    CHECK_EQ(out, "");
}

TEST_CASE("crash reports have every section") {
    TempDir tmp("report");
    Library library;
    sl_setting_desc desc{};
    sl_setting setting{};
    desc.key = "port.crash.level";
    desc.type = SL_SETTING_INT;
    desc.default_int = 3;
    desc.max_int = 10;
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);

    static sonar::LogTail tail;
    tail.clear();
    for (int i = 0; i < 3; ++i) {
        const std::string line = "[   0.000] info  test: tail " + std::to_string(i) + "\n";
        tail.push(line.data(), line.size());
    }
    static sonar::CrashInfo info;
    std::snprintf(info.app, sizeof info.app, "report-test");
    std::snprintf(info.port_version, sizeof info.port_version, "2.0.0-beta");
    info.package_version[0] = '\0';
    info.tail = &tail;

    const std::string path = tmp / "report.txt";
    const sonar::NativeFile out = sonar::native_open(path.c_str(), false);
    REQUIRE(out != sonar::no_file);
    sonar::CrashCause cause;
#if defined(SL_PLATFORM_WINDOWS)
    cause.exception_code = 0xC0000005u;
#else
    cause.signal = SIGSEGV;
#endif
    cause.address = reinterpret_cast<const void*>(uintptr_t{0x1234});
    sonar::write_crash_report(out, cause, info);
    sonar::native_close(out);

    const std::string text = read_host_file(path);
    CHECK(text.starts_with("sonarlib crash report\n"));
#if defined(SL_PLATFORM_WINDOWS)
    CHECK(contains(text, "cause: access violation 0xc0000005, address 0x1234\n"));
#else
    CHECK(contains(text,
                   "cause: SIGSEGV (invalid memory access), signal " + std::to_string(SIGSEGV) + ", address 0x1234\n"));
#endif
    CHECK(contains(text, "\napp: report-test\n"));
    CHECK(contains(text, "\nport version: 2.0.0-beta\n"));
    CHECK(contains(text, "\npackage version: unknown\n"));
    CHECK(contains(text, "\nsonarlib version: 0."));
    CHECK(contains(text, "\nprocess: "));
    CHECK(contains(text, " UTC\n"));
    CHECK(contains(text, "\nlog file: none\n"));
    CHECK(contains(text, "\n\nstack:\n"));
    CHECK(contains(text, "\nlog tail:\n[   0.000] info  test: tail 0\n[   0.000] info  test: tail 1\n"));
    CHECK(contains(text, "\nsettings in effect:\nport.crash.level = 3\n"));
    // The sections come in order.
    CHECK(text.find("stack:") < text.find("log tail:"));
    CHECK(text.find("log tail:") < text.find("settings in effect:"));
    CHECK(!contains(text, "\nport:\n"));
}

TEST_CASE("a crash hook adds the port's lines after the report's own") {
    TempDir tmp("hook");
    Library library;
    static sonar::CrashInfo info;
    std::snprintf(info.app, sizeof info.app, "hook-test");
    int calls = 0;
    info.hook = [](void* user, const sl_crash_info* crash) {
        ++*static_cast<int*>(user);
        crash->write(crash->writer, "stage: 7, ");
        crash->write(crash->writer, crash->cause);
        crash->write(crash->writer, crash->address == reinterpret_cast<const void*>(uintptr_t{0x1234}) ? ", at 0x1234"
                                                                                                       : ", elsewhere");
        crash->write(crash->writer, crash->log_path ? ", logged" : ", no log file");
        crash->write(crash->writer, nullptr);
    };
    info.hook_user = &calls;

    const std::string path = tmp / "report.txt";
    const sonar::NativeFile out = sonar::native_open(path.c_str(), false);
    REQUIRE(out != sonar::no_file);
    sonar::CrashCause cause;
#if defined(SL_PLATFORM_WINDOWS)
    cause.exception_code = 0xC0000005u;
    const std::string name = "access violation";
#else
    cause.signal = SIGSEGV;
    const std::string name = "SIGSEGV (invalid memory access)";
#endif
    cause.address = reinterpret_cast<const void*>(uintptr_t{0x1234});
    sonar::write_crash_report(out, cause, info);
    sonar::native_close(out);
    CHECK_EQ(calls, 1);

    // Last, and ended with a newline where the hook left none.
    const std::string text = read_host_file(path);
    CHECK(text.ends_with("\nport:\nstage: 7, " + name + ", at 0x1234, no log file\n"));
    CHECK(text.find("settings in effect:") < text.find("\nport:\n"));
}

#if !defined(SL_PLATFORM_WINDOWS)

// The functions a report's stack is to name, with and without external linkage. None has an entry in the dynamic
// symbols: the names come from the executable's symbol table. Each stores after its call, so that the call is not
// a jump, which leaves no frame.
int crash_test_leaf();
int crash_test_null_call();
void crash_test_abort_last();

static volatile int crash_result = 0;
static volatile char* volatile crash_page = nullptr;
static int (*volatile crash_callee)(int) = nullptr;

[[gnu::noinline]] int crash_test_leaf() {
    crash_page[0] = 1;
    return crash_result + 1;
}

[[gnu::noinline]] static int crash_test_trunk() {
    const int result = crash_test_leaf();
    crash_result = result;
    return result + 1;
}

// Calls the null pointer. A sanitizer that checks a callee's type would fault in here first, reading beside it.
#if defined(SL_COMPILER_GCC) || defined(SL_COMPILER_CLANG)
__attribute__((no_sanitize("undefined")))
#endif
[[gnu::noinline]] int crash_test_null_call() {
    const int result = crash_callee(7);
    crash_result = result;
    return result + 1;
}

[[gnu::noinline]] static int crash_test_null_outer() {
    const int result = crash_test_null_call();
    crash_result = result;
    return result + 1;
}

// Ends in its call: abort returns to the first byte after the function.
[[gnu::noinline]] void crash_test_abort_last() {
    crash_result = 1;
    std::abort();
}

namespace {

struct sigaction current_action(int signal) {
    struct sigaction action{};
    sigaction(signal, nullptr, &action);
    return action;
}

bool same_handler(const struct sigaction& a, const struct sigaction& b) {
    return (a.sa_flags & SA_SIGINFO) == (b.sa_flags & SA_SIGINFO) &&
           ((a.sa_flags & SA_SIGINFO) ? a.sa_sigaction == b.sa_sigaction : a.sa_handler == b.sa_handler);
}

enum class Crash { segv, abort, overflow, in_function, null_call, abort_last };

[[gnu::noinline]] int recurse(int depth) {
    volatile char frame[1024];
    frame[0] = static_cast<char>(depth);
    if (frame[0] == 0 && depth < 0)
        return 0;
    return recurse(depth + 1) + frame[0];
}

// Crashes a child that ran the library with the file system on `root`, and returns its wait status. The child
// gets the default actions first, so it dies of the signal even where a sanitizer runtime handles it.
// A crash hook's line in a child's report.
void child_hook(void*, const sl_crash_info* info) { info->write(info->writer, "stage: the crash test\n"); }

int crash_child(const std::string& root, Crash how, volatile char* page, bool own_dir = false) {
    std::fflush(nullptr);
    const pid_t pid = fork();
    if (pid != 0) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
        return status;
    }
    const rlimit no_core{0, 0};
    setrlimit(RLIMIT_CORE, &no_core);
    for (int number : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT})
        signal(number, SIG_DFL);
    sl_log_set_console(0);
    sl_init_desc desc{};
    desc.app_name = "crash-test";
    desc.port_version = "1.2.3";
    desc.package_version = "pkg-7";
    // With a log directory of its own the child needs no file system.
    const std::string logs = root + "/logs";
    if (own_dir) {
        desc.log_dir = logs.c_str();
        desc.crash_fn = child_hook;
    }
    if (sl_init(&desc) != SL_OK)
        _exit(10);
    sl_fs_desc fs{};
    fs.user_root = root.c_str();
    fs.io_threads = 1;
    if (!own_dir && sl_fs_init(&fs) != SL_OK)
        _exit(11);
    sl_setting_desc setting_desc{};
    setting_desc.key = "port.crash.level";
    setting_desc.type = SL_SETTING_INT;
    setting_desc.default_int = 3;
    setting_desc.max_int = 10;
    sl_setting setting{};
    if (sl_settings_register(&setting_desc, &setting) != SL_OK)
        _exit(12);
    SL_INFO("test", "the last record before the crash");
    switch (how) {
    case Crash::segv: page[0] = 1; break;
    case Crash::abort: std::abort();
    case Crash::overflow: (void)recurse(0); break;
    case Crash::in_function:
        crash_page = page;
        crash_result = crash_test_trunk();
        break;
    case Crash::null_call: crash_result = crash_test_null_outer(); break;
    case Crash::abort_last: crash_test_abort_last(); break;
    }
    _exit(13);
}

void check_report(const std::string& root, const char* cause) {
    const std::string logs = root + "/logs";
    const std::vector<std::string> reports = files(logs, "crash-", ".txt");
    REQUIRE_EQ(reports.size(), size_t{1});
    const std::string text = read_host_file(logs + "/" + reports[0]);
    CHECK(text.starts_with("sonarlib crash report\n"));
    CHECK(contains(text, std::string("\ncause: ") + cause));
    CHECK(contains(text, "\napp: crash-test\n"));
    CHECK(contains(text, "\nport version: 1.2.3\n"));
    CHECK(contains(text, "\npackage version: pkg-7\n"));
    const std::vector<std::string> log_files = files(logs, "log-", ".log");
    REQUIRE_EQ(log_files.size(), size_t{1});
    CHECK(contains(text, "/" + log_files[0] + "\n"));
    // backtrace_symbols_fd writes one line per frame with its hex address (glibc in brackets, macOS bare).
    const size_t stack = text.find("\nstack:\n");
    REQUIRE(stack != std::string::npos);
    CHECK(text.find("0x", stack) < text.find("\nlog tail:\n"));
    CHECK(contains(text, "info  test: the last record before the crash\n"));
    CHECK(contains(text, "\nsettings in effect:\nport.crash.level = 3\n"));
    // The handler wrote out the record the file's buffer held.
    CHECK(contains(read_host_file(logs + "/" + log_files[0]), "the last record before the crash"));
}

#if defined(SL_PLATFORM_LINUX) && defined(__GLIBC__)
// The lines of the stack section of the one report in `root`'s log directory.
std::string report_stack(const std::string& root) {
    const std::vector<std::string> reports = files(root + "/logs", "crash-", ".txt");
    if (reports.size() != 1)
        return {};
    const std::string text = read_host_file(root + "/logs/" + reports[0]);
    const std::string head = "\nstack:\n";
    const size_t begin = text.find(head);
    const size_t end = text.find("\nlog tail:\n");
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        return {};
    return text.substr(begin + head.size(), end + 1 - (begin + head.size()));
}

// The frame of a stack that names `function`, a line "path(name+0xoffset) [0xaddress]": where its line starts, the
// frame's address and its offset into the function. `at` is npos when no line of that shape names it.
struct NamedFrame {
    size_t at = std::string::npos;
    uintptr_t address = 0;
    uintptr_t offset = 0;
};

NamedFrame named_frame(const std::string& stack, const std::string& function) {
    NamedFrame frame;
    const size_t name = stack.find(function);
    if (name == std::string::npos)
        return frame;
    const size_t line = stack.rfind('\n', name) + 1;
    const size_t end = stack.find('\n', name);
    const size_t open = stack.rfind('(', name);
    const size_t plus = stack.find("+0x", name);
    const size_t address = stack.find(") [0x", name);
    if (open == std::string::npos || open < line || plus > address || address > end || stack[end - 1] != ']')
        return frame;
    frame.at = line;
    frame.offset = static_cast<uintptr_t>(std::strtoull(stack.c_str() + plus + 1, nullptr, 16));
    frame.address = static_cast<uintptr_t>(std::strtoull(stack.c_str() + address + 3, nullptr, 16));
    return frame;
}

// Fails the case for a stack without a line for `what`, and shows the stack.
void fail_with_stack(const char* file, int line, const char* what, const std::string& stack) {
    const std::string message = std::string("the stack has no line for ") + what + ":\n" + stack;
    sonar::test::fail(file, line, message.c_str());
}

// Checks that `stack` names `function` in a frame of that function, and returns the frame. The child is a fork,
// so the function starts where it does here: at the frame's address less its offset.
template <class Function>
NamedFrame check_named_frame(const std::string& stack, const char* name, Function* function) {
    const NamedFrame frame = named_frame(stack, name);
    if (frame.at == std::string::npos)
        fail_with_stack(__FILE__, __LINE__, name, stack);
    else
        CHECK_EQ(frame.address - frame.offset, reinterpret_cast<uintptr_t>(function));
    return frame;
}
#endif

} // namespace

TEST_CASE("sl_init installs the crash handler and sl_shutdown removes it") {
    const struct sigaction before = current_action(SIGSEGV);
    {
        Library library;
        const struct sigaction during = current_action(SIGSEGV);
        CHECK(!same_handler(before, during));
        CHECK(during.sa_flags & SA_ONSTACK);
        CHECK(same_handler(during, current_action(SIGABRT)));
    }
    CHECK(same_handler(before, current_action(SIGSEGV)));
    {
        Library library(nullptr, SL_INIT_NO_CRASH_HANDLER);
        CHECK(same_handler(before, current_action(SIGSEGV)));
    }
}

TEST_CASE("a segmentation fault writes a report and still kills the process") {
    TempDir tmp("segv");
    // A page the child faults on, at an address the parent knows.
    void* page = mmap(nullptr, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(page != MAP_FAILED);
    const int status = crash_child(tmp.str(), Crash::segv, static_cast<volatile char*>(page));
    munmap(page, 4096);
    REQUIRE(WIFSIGNALED(status));
    const int sig = WTERMSIG(status);
#if defined(SL_PLATFORM_MACOS)
    CHECK(sig == SIGSEGV || sig == SIGBUS);
    const char* const sig_name = sig == SIGBUS ? "SIGBUS" : "SIGSEGV";
#else
    CHECK_EQ(sig, SIGSEGV);
    const char* const sig_name = "SIGSEGV";
#endif
    char address[32];
    std::snprintf(address, sizeof address, "address 0x%llx\n",
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(page)));
    check_report(tmp.str(), sig_name);
    const std::vector<std::string> reports = files(tmp / "logs", "crash-", ".txt");
    if (!reports.empty())
        CHECK(contains(read_host_file(tmp / "logs" + "/" + reports[0]), address));
}

TEST_CASE("an abort writes a report and still kills the process") {
    TempDir tmp("abort");
    const int status = crash_child(tmp.str(), Crash::abort, nullptr);
    REQUIRE(WIFSIGNALED(status));
    CHECK_EQ(WTERMSIG(status), SIGABRT);
    check_report(tmp.str(), "SIGABRT");
}

TEST_CASE("a crash hook's lines reach a report in the port's log directory") {
    TempDir tmp("hooked");
    const int status = crash_child(tmp.str(), Crash::abort, nullptr, true);
    REQUIRE(WIFSIGNALED(status));
    CHECK_EQ(WTERMSIG(status), SIGABRT);
    check_report(tmp.str(), "SIGABRT");
    const std::vector<std::string> reports = files(tmp / "logs", "crash-", ".txt");
    if (!reports.empty())
        CHECK(read_host_file(tmp / "logs" + "/" + reports[0]).ends_with("\nport:\nstage: the crash test\n"));
}

// Sanitizer runtimes give the main thread an alternate stack of their own and report the overflow themselves.
#if !SL_TEST_SANITIZED
TEST_CASE("a stack overflow on the main thread writes a report") {
    TempDir tmp("overflow");
    const int status = crash_child(tmp.str(), Crash::overflow, nullptr);
    REQUIRE(WIFSIGNALED(status));
    const int sig = WTERMSIG(status);
#if defined(SL_PLATFORM_MACOS)
    CHECK(sig == SIGSEGV || sig == SIGBUS);
    check_report(tmp.str(), sig == SIGBUS ? "SIGBUS" : "SIGSEGV");
#else
    CHECK_EQ(sig, SIGSEGV);
    check_report(tmp.str(), "SIGSEGV");
#endif
}
#endif

// The stack's names and its step out of an address without code are Linux's, with glibc's backtrace.
#if defined(SL_PLATFORM_LINUX) && defined(__GLIBC__)

TEST_CASE("a report's stack names the executable's functions, static ones too") {
    TempDir tmp("names");
    void* page = mmap(nullptr, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    REQUIRE(page != MAP_FAILED);
    const int status = crash_child(tmp.str(), Crash::in_function, static_cast<volatile char*>(page));
    munmap(page, 4096);
    REQUIRE(WIFSIGNALED(status));
    CHECK_EQ(WTERMSIG(status), SIGSEGV);
    check_report(tmp.str(), "SIGSEGV");
    const std::string stack = report_stack(tmp.str());
    // The function that faulted, then the static one it returns to.
    const NamedFrame leaf = check_named_frame(stack, "crash_test_leaf", &crash_test_leaf);
    const NamedFrame trunk = check_named_frame(stack, "crash_test_trunk", &crash_test_trunk);
    CHECK(leaf.at < trunk.at);
    CHECK(trunk.offset > 0);
}

TEST_CASE("a frame that ends in a call that never returns is named by its own function") {
    TempDir tmp("last");
    const int status = crash_child(tmp.str(), Crash::abort_last, nullptr);
    REQUIRE(WIFSIGNALED(status));
    CHECK_EQ(WTERMSIG(status), SIGABRT);
    check_report(tmp.str(), "SIGABRT");
    const NamedFrame frame =
        check_named_frame(report_stack(tmp.str()), "crash_test_abort_last", &crash_test_abort_last);
    CHECK(frame.offset > 0);
}

// The step is written for x86 and AArch64.
#if (defined(__x86_64__) && defined(__LP64__)) || defined(__i386__) || defined(__aarch64__)
TEST_CASE("a call through a null pointer is reported with the frames of its caller") {
    TempDir tmp("null");
    const int status = crash_child(tmp.str(), Crash::null_call, nullptr);
    // The handler put the context back: the child died of the call, not of what follows it.
    REQUIRE(WIFSIGNALED(status));
    CHECK_EQ(WTERMSIG(status), SIGSEGV);
    check_report(tmp.str(), "SIGSEGV");
    const std::string stack = report_stack(tmp.str());
    const size_t no_code = stack.find("(no code at this address: it was called or jumped to through a bad pointer; "
                                      "the frames from its return address follow) [0x0]\n");
    if (no_code == std::string::npos)
        fail_with_stack(__FILE__, __LINE__, "the address without code", stack);
    // The function that made the call, then the static one it returns to.
    const NamedFrame call = check_named_frame(stack, "crash_test_null_call", &crash_test_null_call);
    const NamedFrame outer = check_named_frame(stack, "crash_test_null_outer", &crash_test_null_outer);
    CHECK(no_code < call.at);
    CHECK(call.at < outer.at);
    CHECK(call.offset > 0);
    CHECK(outer.offset > 0);
}
#endif

#endif

#endif
