// SPDX-License-Identifier: GPL-3.0-or-later
// State dumps (dump.h): this executable dumps its own globals, an arena and a game thread's stack, reads them back
// with its own symbol table, and compares them; synthetic dumps check pointer translation across load addresses
// and builds, and a synthetic table the patterns that name a file.
#include "dump/compare.hpp"
#include "dump/format.hpp"
#include "dump/image.hpp"
#include "dump/symbols.hpp"
#include "fs_test_util.hpp"
#include "os_test_util.hpp"
#include "tool_io.hpp"

#include <sonar/endian.h>
#include <sonar/dev/dump.h>
#include <sonar/fs.h>
#include <sonar/mem.h>
#include <sonar/dev/mem.h>
#include <sonar/os.h>
#include <sonar/runtime.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>

// The variables the dumps compare. External linkage in a namespace of their own, so the default filter keeps them
// and the tests can choose them by name.
namespace dumptest {

struct Node {
    int32_t value;
    float scale;
    int32_t* target;
};

int32_t counter = 7;
int32_t table[4] = {1, 2, 3, 4};
float speed = 1.5f;
double position = -2.25;
Node node = {3, 0.5f, &table[2]};
uint8_t* in_arena = nullptr;

} // namespace dumptest

// A pointer into a game thread's stack, in a namespace of its own so the cases above keep their counts.
namespace dumpstack {

uint8_t* to_local = nullptr;

} // namespace dumpstack

using namespace sonar;
using namespace sonar::dump;
using sonar::test::TempDir;

namespace {

constexpr size_t arena_size = 64 * 1024;
constexpr size_t heap_offset = 4096;
constexpr size_t heap_size = 16 * 1024;

const char* const only_dumptest[] = {"dumptest::*"};

// The library with the file system up and "dumps:" mounted on a scratch directory.
class Session {
  public:
    explicit Session(const char* name) : tmp_(name) {
        sl_init_desc init{};
        init.log_level = SL_LOG_WARN;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_fs_desc fs{};
        fs.flags = SL_FS_INIT_NO_USER_MOUNT;
        REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
        const std::string host = tmp_.str();
        const sl_mount_desc mount{.name = "dumps",
                                  .host_path = host.c_str(),
                                  .flags = SL_MOUNT_WRITABLE,
                                  .importer = nullptr,
                                  .importer_version = 0};
        sl_mount id{};
        REQUIRE_EQ(sl_fs_mount(&mount, &id), SL_OK);
    }
    ~Session() {
        sl_fs_shutdown();
        sl_shutdown();
    }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    std::string host(const char* name) const { return tmp_ / name; }

  private:
    TempDir tmp_;
};

std::string read_host(const std::string& path) { return sonar::test::read_host_file(path); }

const uint8_t* bytes_of(const std::string& s) { return reinterpret_cast<const uint8_t*>(s.data()); }

// This executable's symbols, with the default filter or only the dumptest variables.
void own_symbols(SymbolTable& table, bool only_test_variables) {
    const std::string exe = read_host("/proc/self/exe");
    REQUIRE(!exe.empty());
    Error error;
    REQUIRE(read_symbols(bytes_of(exe), exe.size(), table, error, tools::demangle));
    if (only_test_variables) {
        SymbolFilter filter;
        filter.include = only_dumptest;
        filter.include_count = 1;
        apply_filter(table, filter);
    }
}

const Symbol* find_symbol(const SymbolTable& table, std::string_view display) {
    for (const Symbol& s : table.symbols)
        if (table.display(s) == display)
            return &s;
    return nullptr;
}

std::string write(const Session& session, const char* name) {
    const std::string path = std::string("dumps:") + name;
    const sl_dump_desc desc{path.c_str(), 0};
    REQUIRE_EQ(sl_dump_write(&desc), SL_OK);
    return read_host(session.host(name));
}

// Reads both dumps with one table and compares them.
void compare(const std::string& a, const std::string& b, const SymbolTable& symbols, CompareReport& report) {
    DumpView da, db;
    Error error;
    REQUIRE(read_dump(bytes_of(a), a.size(), da, error));
    REQUIRE(read_dump(bytes_of(b), b.size(), db, error));
    REQUIRE(check_symbols(da, symbols, error));
    REQUIRE(check_symbols(db, symbols, error));
    REQUIRE(compare_dumps(da, symbols, db, symbols, CompareOptions{}, report, error));
}

bool contains(const String& text, const char* part) { return text.view().find(part) != std::string_view::npos; }

// An arena with a heap, and pointers into it from a global and from inside it.
struct TestArena {
    sl_mem_arena arena{};
    sl_mem_heap heap{};
    uint8_t* base = nullptr;

    void create() {
        sl_mem_arena_desc desc{};
        desc.size = arena_size;
        desc.kind = SL_MEM_ARENA_MAIN;
        desc.fill = 1;
        desc.name = "main";
        arena = sl_mem_arena_create(&desc);
        REQUIRE(arena.id != 0);
        sl_mem_arena_info info{};
        REQUIRE_EQ(sl_mem_arena_get_info(arena, &info), SL_OK);
        base = static_cast<uint8_t*>(info.base);
        sl_mem_heap_desc hd{};
        hd.base = base + heap_offset;
        hd.size = heap_size;
        hd.name = "game";
        heap = sl_mem_heap_register(arena, &hd);
        REQUIRE(heap.id != 0);
        sl_mem_heap_note_used(heap, 256);
    }
    void fill() {
        uint8_t* block = base + heap_offset;
        for (size_t i = 0; i < 64; ++i)
            block[i] = static_cast<uint8_t>(i * 7);
        int32_t* to_global = &dumptest::counter;
        uint8_t* to_self = block + 32;
        std::memcpy(block + 64, &to_global, sizeof to_global);
        std::memcpy(block + 72, &to_self, sizeof to_self);
        dumptest::in_arena = block + 8;
    }
};

} // namespace

TEST_CASE("the image's writable data holds the globals") {
    ImageLayout layout;
    REQUIRE(image_layout(layout));
    REQUIRE(layout.writable_count > 0);
    CHECK(layout.build_id_size <= max_build_id);
    const uint64_t link = reinterpret_cast<uintptr_t>(&dumptest::counter) - layout.load_bias;
    bool found = false;
    for (uint32_t i = 0; i < layout.writable_count; ++i)
        found = found || (link >= layout.writable[i].address &&
                          link + sizeof dumptest::counter <= layout.writable[i].address + layout.writable[i].size);
    CHECK(found);
    CHECK(link >= layout.start && link < layout.end);

    SymbolTable table;
    own_symbols(table, false);
    CHECK(table.format == ImageFormat::elf);
    CHECK_EQ(table.build_id_size, layout.build_id_size);
    CHECK(std::memcmp(table.build_id, layout.build_id, layout.build_id_size) == 0);
    const Symbol* counter = find_symbol(table, "dumptest::counter");
    REQUIRE(counter != nullptr);
    CHECK_EQ(counter->address, link);
    CHECK_EQ(counter->size, uint64_t{sizeof dumptest::counter});
    CHECK(table.find(link + 2) == counter);
}

TEST_CASE("the default filter compares the game's variables, not the runtimes' or sonarlib's") {
    SymbolTable table;
    own_symbols(table, false);
    for (const char* name : {"dumptest::counter", "dumptest::node", "dumptest::in_arena"}) {
        const Symbol* s = find_symbol(table, name);
        REQUIRE(s != nullptr);
        CHECK((s->flags & symbol_compare) != 0);
    }
    const Symbol* directory = find_symbol(table, "sl_mem_arena_directory");
    REQUIRE(directory != nullptr);
    CHECK((directory->flags & symbol_compare) == 0);
    for (const Symbol& s : table.symbols)
        if (s.flags & symbol_compare) {
            CHECK(!table.display(s).starts_with("sonar::"));
            CHECK(!table.display(s).starts_with("sl_")); // the test harness's cases among them
            CHECK(s.kind == SymbolKind::data);
        }

    CHECK(runtime_symbol("__libc_single_threaded"));
    CHECK(runtime_symbol("_ZSt4cout"));
    CHECK(runtime_symbol("_ZN5sonar12_GLOBAL__N_18requestsE"));
    CHECK(runtime_symbol("_ZTV4Node"));
    CHECK(runtime_symbol("sl_mem_arena_directory"));
    CHECK(runtime_symbol("stdout@GLIBC_2.2.5"));
    CHECK(runtime_symbol("C.22.0"));
    CHECK(!runtime_symbol("C.counter"));
    CHECK(!runtime_symbol("_ZN8dumptest7counterE"));
    CHECK(!runtime_symbol("gPlayer"));

    CHECK(glob_match("dumptest::*", "dumptest::counter"));
    CHECK(glob_match("g?ame*", "gGameState"));
    CHECK(!glob_match("dumptest::*", "other::counter"));
    CHECK(glob_match("*", ""));
}

namespace {

// Two files' statics of the same names, a global of one of those names, a C++ static, and a static of a file name
// two objects share.
void file_symbols(SymbolTable& table) {
    table.image_end = 0x10000;
    REQUIRE(table.writable_ranges.push_back(AddressRange{0x2000, 0x100}));
    REQUIRE(table.add("frame", "adapter.c", 0x2000, 4, SymbolKind::data, symbol_local));
    REQUIRE(table.add("names.0", "adapter.c", 0x2004, 4, SymbolKind::data, symbol_local));
    REQUIRE(table.add("frame", "graph.c", 0x2008, 4, SymbolKind::data, symbol_local));
    REQUIRE(table.add("names.0", "graph.c", 0x200c, 4, SymbolKind::data, symbol_local));
    REQUIRE(table.add("frame", "", 0x2010, 4, SymbolKind::data, 0));
    REQUIRE(table.add("_ZL5depth", "math.cpp", 0x2014, 4, SymbolKind::data, symbol_local));
    table.symbols.back().display = table.add_string("depth");
    REQUIRE(table.add("l_serialMsgQ", "main.c", 0x2018, 4, SymbolKind::data, symbol_local));
    REQUIRE(table.shared_files.push_back(SharedFile{table.add_string("main.c"), false}));
    table.finish();
}

// The variables the patterns compare, a file-local one as FILE:DISPLAY, in address order.
std::string compared(SymbolTable& table, std::initializer_list<const char*> include,
                     std::initializer_list<const char*> exclude) {
    SymbolFilter filter;
    filter.include = include.begin();
    filter.include_count = static_cast<uint32_t>(include.size());
    filter.exclude = exclude.begin();
    filter.exclude_count = static_cast<uint32_t>(exclude.size());
    apply_filter(table, filter);
    std::string out;
    for (const Symbol& s : table.symbols) {
        if (!(s.flags & symbol_compare))
            continue;
        if (!out.empty())
            out += ' ';
        if (!table.file(s).empty())
            out.append(table.file(s)).append(":");
        out.append(table.display(s));
    }
    return out;
}

} // namespace

TEST_CASE("a pattern that names a file matches its variables, not another file's of the same name or a global") {
    SymbolTable table;
    file_symbols(table);
    const std::string all =
        "adapter.c:frame adapter.c:names.0 graph.c:frame graph.c:names.0 frame math.cpp:depth main.c:l_serialMsgQ";
    CHECK_EQ(compared(table, {}, {}).c_str(), all.c_str());

    // FILE:* and FILE:NAME, by the name or the demangled name.
    CHECK_EQ(compared(table, {}, {"adapter.c:*"}).c_str(),
             "graph.c:frame graph.c:names.0 frame math.cpp:depth main.c:l_serialMsgQ");
    CHECK_EQ(compared(table, {}, {"adapter.c:frame"}).c_str(),
             "adapter.c:names.0 graph.c:frame graph.c:names.0 frame math.cpp:depth main.c:l_serialMsgQ");
    CHECK_EQ(compared(table, {"graph.c:names.?"}, {}).c_str(), "graph.c:names.0");
    CHECK_EQ(compared(table, {"math.cpp:depth"}, {}).c_str(), "math.cpp:depth");
    CHECK_EQ(compared(table, {"math.cpp:_ZL5depth"}, {}).c_str(), "math.cpp:depth");

    // A global has no file.
    CHECK_EQ(compared(table, {"*:frame"}, {}).c_str(), "adapter.c:frame graph.c:frame");
    CHECK_EQ(compared(table, {}, {"*:*"}).c_str(), "frame");

    // A name pattern matches the name alone, as before: never across the ':' into a file.
    CHECK_EQ(compared(table, {"frame"}, {}).c_str(), "adapter.c:frame graph.c:frame frame");
    CHECK_EQ(compared(table, {}, {"g*"}).c_str(), all.c_str());
    CHECK_EQ(compared(table, {"*depth"}, {}).c_str(), "math.cpp:depth");

    // A match by a file two objects share marks it; a match by name, or by another file, does not.
    REQUIRE_EQ(table.shared_files.size(), size_t{1});
    CHECK_EQ(compared(table, {}, {"main.c:*"}).c_str(),
             "adapter.c:frame adapter.c:names.0 graph.c:frame graph.c:names.0 frame math.cpp:depth");
    CHECK(table.shared_files[0].matched);
    CHECK_EQ(compared(table, {"main.c:l_serialMsgQ"}, {}).c_str(), "main.c:l_serialMsgQ");
    CHECK(table.shared_files[0].matched);
    CHECK_EQ(compared(table, {"l_serialMsgQ"}, {"adapter.c:*"}).c_str(), "main.c:l_serialMsgQ");
    CHECK(!table.shared_files[0].matched);
}

TEST_CASE("Clang's counting runtime is a runtime in an image that links it alone") {
    SymbolTable table;
    table.image_end = 0x10000;
    REQUIRE(table.writable_ranges.push_back(AddressRange{0x2000, 0x100}));
    REQUIRE(table.add("CurrentVNode", "", 0x2000, 8, SymbolKind::data, 0));
    REQUIRE(table.add("lprofValueProfNodes", "", 0x2008, 8, SymbolKind::data, 0));
    REQUIRE(table.add("ProfileDumped", "InstrProfilingInternal.c.o", 0x2010, 4, SymbolKind::data, symbol_local));
    REQUIRE(table.add("gPlayer", "", 0x2014, 4, SymbolKind::data, 0));
    table.finish();
    CHECK_EQ(compared(table, {}, {}).c_str(),
             "CurrentVNode lprofValueProfNodes InstrProfilingInternal.c.o:ProfileDumped gPlayer");

    REQUIRE(table.add("__llvm_profile_runtime", "", 0x2018, 4, SymbolKind::data, 0));
    table.finish();
    CHECK_EQ(compared(table, {}, {}).c_str(), "gPlayer");
}

TEST_CASE("two dumps of the same state compare equal, even after the arena moves") {
    Session session("equal");
    TestArena first;
    first.create();
    first.fill();
    const std::string a = write(session, "a.sldump");
    const std::string again = write(session, "again.sldump");

    SymbolTable all, own;
    own_symbols(all, false);
    own_symbols(own, true);
    CompareReport report;
    compare(a, again, all, report);
    CHECK_EQ(report.differences.size(), size_t{0});
    CHECK_EQ(report.arenas, uint32_t{1});
    CHECK(report.same_build);
    CHECK_EQ(report.tick_a, UINT64_MAX); // no runtime, so no tick

    // A copy of the arena at another address, with every pointer into it moved along.
    TestArena second;
    second.create();
    std::memcpy(second.base, first.base, arena_size);
    uint8_t* to_self = second.base + heap_offset + 32;
    std::memcpy(second.base + heap_offset + 72, &to_self, sizeof to_self);
    dumptest::in_arena = second.base + heap_offset + 8;
    sl_mem_arena_destroy(first.arena);
    const std::string moved = write(session, "moved.sldump");

    CompareReport moved_report;
    compare(a, moved, own, moved_report);
    CHECK_EQ(moved_report.differences.size(), size_t{0});
    CHECK_EQ(moved_report.variables, uint64_t{6});
    CHECK_EQ(moved_report.arenas, uint32_t{1});
    CHECK_EQ(moved_report.arenas_differing, uint32_t{0});

    // The same bytes without the pointer moved: the arena's self-pointer now points into nothing.
    uint8_t* stale = first.base + heap_offset + 32;
    std::memcpy(second.base + heap_offset + 72, &stale, sizeof stale);
    const std::string stale_dump = write(session, "stale.sldump");
    CompareReport stale_report;
    compare(a, stale_dump, own, stale_report);
    REQUIRE_EQ(stale_report.differences.size(), size_t{1});
    const Difference& d = stale_report.differences[0];
    CHECK_EQ(d.name.c_str(), "arena 'main' heap 'game'");
    CHECK_EQ(d.offset, uint64_t{72});
    CHECK_EQ(d.count, uint64_t{8});
    sl_mem_arena_destroy(second.arena);
    dumptest::in_arena = nullptr;
}

TEST_CASE("a planted divergence is reported by the variable's name") {
    Session session("planted");
    SymbolTable own;
    own_symbols(own, true);
    const std::string a = write(session, "a.sldump");

    dumptest::speed = 2.5f;
    const std::string b = write(session, "b.sldump");
    dumptest::speed = 1.5f;
    CompareReport report;
    compare(a, b, own, report);
    REQUIRE_EQ(report.differences.size(), size_t{1});
    CHECK_EQ(report.variables_differing, uint64_t{1});
    const Difference& d = report.differences[0];
    CHECK(d.kind == DifferenceKind::bytes);
    CHECK_EQ(d.name.c_str(), "dumptest::speed");
    CHECK_EQ(d.size, uint64_t{4});
    CHECK_EQ(d.offset, uint64_t{2}); // the first byte that differs: 1.5f and 2.5f share their low half
    CHECK(contains(d.value_a, "1.5f"));
    CHECK(contains(d.value_b, "2.5f"));
    String text;
    REQUIRE(format_report(report, 10, text));
    CHECK(contains(text, "first difference: dumptest::speed at +0x2 of 4 bytes"));
    CHECK(contains(text, "summary: 1 of 6 variables differ"));
    CHECK(contains(text, "dump A: no tick; dump B: no tick; same build"));

    // A pointer that moves to another element differs by its target, at its own offset in the struct.
    dumptest::node.target = &dumptest::table[3];
    const std::string c = write(session, "c.sldump");
    dumptest::node.target = &dumptest::table[2];
    CompareReport pointer_report;
    compare(a, c, own, pointer_report);
    REQUIRE_EQ(pointer_report.differences.size(), size_t{1});
    const Difference& p = pointer_report.differences[0];
    CHECK_EQ(p.name.c_str(), "dumptest::node");
    CHECK_EQ(p.offset, uint64_t{offsetof(dumptest::Node, target)});
    CHECK_EQ(p.count, uint64_t{sizeof(void*)});
    CHECK(contains(p.value_a, "-> dumptest::table+0x8"));
    CHECK(contains(p.value_b, "-> dumptest::table+0xc"));

    // Ignored variables are skipped.
    const char* const ignore[] = {"dumptest::node"};
    CompareOptions options;
    options.ignore = ignore;
    options.ignore_count = 1;
    DumpView da, dc;
    Error error;
    REQUIRE(read_dump(bytes_of(a), a.size(), da, error));
    REQUIRE(read_dump(bytes_of(c), c.size(), dc, error));
    CompareReport ignored;
    REQUIRE(compare_dumps(da, own, dc, own, options, ignored, error));
    CHECK_EQ(ignored.differences.size(), size_t{0});
    CHECK_EQ(ignored.variables, uint64_t{5});
}

TEST_CASE("a requested dump is written at its tick's boundary") {
    Session session("request");
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    const sl_dump_desc early{"dumps:sub/tick3.sldump", 3};
    REQUIRE_EQ(sl_dump_request(&early), SL_OK);
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    const sl_dump_desc late{"dumps:tick5.sldump", 5};
    REQUIRE_EQ(sl_dump_request(&late), SL_OK);
    CHECK_EQ(sl_dump_get_pending(), uint32_t{2});
    for (int i = 0; i < 3; ++i)
        REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
    CHECK_EQ(sl_dump_get_pending(), uint32_t{1});
    const std::string dump = read_host(session.host("sub/tick3.sldump"));
    REQUIRE(dump.size() >= dump_header_size);
    CHECK(std::memcmp(dump.data(), dump_magic, sizeof dump_magic) == 0);
    CHECK_EQ(sl_load_le64(bytes_of(dump) + dump_off_tick), uint64_t{3});
    CHECK_EQ(sl_load_le32(bytes_of(dump) + dump_off_flags), dump_flag_boundary);
    CHECK(!sonar::test::host_exists(session.host("tick5.sldump")));

    // Ticks already begun, bad paths and a full queue.
    const sl_dump_desc past{"dumps:past.sldump", 2};
    CHECK_EQ(sl_dump_request(&past), SL_ERROR_INVALID_ARGUMENT);
    const sl_dump_desc no_path{nullptr, 9};
    CHECK_EQ(sl_dump_request(&no_path), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_dump_write(nullptr), SL_ERROR_INVALID_ARGUMENT);
    for (uint32_t i = 1; i < SL_DUMP_MAX_REQUESTS; ++i) {
        const sl_dump_desc later{"dumps:later.sldump", 100 + i};
        REQUIRE_EQ(sl_dump_request(&later), SL_OK);
    }
    const sl_dump_desc full{"dumps:full.sldump", 200};
    CHECK_EQ(sl_dump_request(&full), SL_ERROR_BUSY);
    CHECK_EQ(sl_dump_get_pending(), uint32_t{SL_DUMP_MAX_REQUESTS});

    // A dump written between ticks records the tick in progress.
    const sl_dump_desc now{"dumps:now.sldump", 0};
    REQUIRE_EQ(sl_dump_write(&now), SL_OK);
    const std::string current = read_host(session.host("now.sldump"));
    REQUIRE(current.size() >= dump_header_size);
    CHECK_EQ(sl_load_le64(bytes_of(current) + dump_off_tick), sl_tick_count() - 1);
    CHECK_EQ(sl_load_le32(bytes_of(current) + dump_off_flags), uint32_t{0});

    sl_runtime_stop();
    sl_shutdown();
    CHECK_EQ(sl_dump_get_pending(), uint32_t{0});
    REQUIRE_EQ(sl_init(nullptr), SL_OK); // for the session's own shutdown
}

namespace {

constexpr size_t local_size = 256;

// A game thread that points dumpstack::to_local at its own local, at each offset it receives, until a negative
// one. Not instrumented by ASan, whose fake stacks would move its local off the thread's stack.
#if defined(__GNUC__)
__attribute__((no_sanitize("address")))
#endif
void* point_into_stack(void* arg) {
    const sl_os_queue queue = *static_cast<const sl_os_queue*>(arg);
    volatile uint8_t local[local_size] = {};
    void* message = nullptr;
    while (sl_os_queue_receive(queue, &message, SL_OS_BLOCK) == SL_OK) {
        const intptr_t offset = reinterpret_cast<intptr_t>(message);
        if (offset < 0)
            break;
        dumpstack::to_local = const_cast<uint8_t*>(local) + offset;
    }
    dumpstack::to_local = nullptr;
    return nullptr;
}

void* as_message(intptr_t value) { return reinterpret_cast<void*>(value); }

const StackView* find_stack(const DumpView& dump, const char* name) {
    for (const StackView& stack : dump.stacks)
        if (std::strcmp(stack.name, name) == 0)
            return &stack;
    return nullptr;
}

struct StackDump {
    std::string bytes;
    uint32_t worker = 0; // the thread's id
};

// Runs the CPU model with the test's thread attached and a worker on a stack of stack_size. For each offset, writes
// a dump while the worker waits with dumpstack::to_local at that offset into its local; then one more once the
// worker has finished.
void stack_dumps(const Session& session, size_t stack_size, const char* prefix, std::initializer_list<intptr_t> offsets,
                 StackDump* out) {
    os_test::Os os;
    REQUIRE(os.started);
    os_test::Attach main_thread(0);
    REQUIRE(main_thread.attached);
    const sl_os_queue_desc qd{.capacity = 4, .storage = nullptr, .name = "offsets"};
    sl_os_queue queue = sl_os_queue_create(&qd);
    REQUIRE(queue.id != 0);
    sl_os_thread_desc td{};
    td.entry = point_into_stack;
    td.arg = &queue;
    td.priority = 1; // outranks the test's thread, so it runs at each send
    td.stack_size = stack_size;
    td.name = "worker";
    const sl_os_thread worker = sl_os_thread_create(&td);
    REQUIRE(worker.id != 0);
    REQUIRE_EQ(sl_os_thread_start(worker), SL_OK);
    int n = 0;
    for (const intptr_t offset : offsets) {
        REQUIRE_EQ(sl_os_queue_send(queue, as_message(offset), SL_OS_BLOCK), SL_OK);
        const std::string name = std::string(prefix) + "-" + std::to_string(n++) + ".sldump";
        out->bytes = write(session, name.c_str());
        out->worker = worker.id;
        ++out;
    }
    REQUIRE_EQ(sl_os_queue_send(queue, as_message(-1), SL_OS_BLOCK), SL_OK);
    REQUIRE_EQ(sl_os_thread_join(worker, nullptr), SL_OK);
    const std::string done = std::string(prefix) + "-done.sldump";
    out->bytes = write(session, done.c_str());
    out->worker = worker.id;
    CHECK_EQ(sl_os_thread_destroy(worker), SL_OK);
    sl_os_queue_destroy(queue);
}

} // namespace

TEST_CASE("a dump records the game threads' stacks, and pointers into them compare by thread and offset") {
    Session session("stacks");
    SymbolTable own; // comparing dumpstack's variable only
    own_symbols(own, false);
    const char* const only_dumpstack[] = {"dumpstack::*"};
    SymbolFilter filter;
    filter.include = only_dumpstack;
    filter.include_count = 1;
    apply_filter(own, filter);

    // Two runs of the CPU model, whose workers have the same id and stacks of different sizes, at other addresses.
    StackDump first[3], second[3];
    stack_dumps(session, 1024 * 1024, "first", {16, 16}, first);
    stack_dumps(session, 2 * 1024 * 1024, "second", {16, 24}, second);

    DumpView a, b, done;
    Error error;
    REQUIRE(read_dump(bytes_of(first[0].bytes), first[0].bytes.size(), a, error));
    REQUIRE(read_dump(bytes_of(second[0].bytes), second[0].bytes.size(), b, error));
    REQUIRE(read_dump(bytes_of(first[2].bytes), first[2].bytes.size(), done, error));
    REQUIRE(check_symbols(a, own, error));

    // The record: the waiting worker's stack, holding the global's target at the offset below its anchor.
    const StackView* stack_a = find_stack(a, "worker");
    const StackView* stack_b = find_stack(b, "worker");
    REQUIRE(stack_a != nullptr);
    REQUIRE(stack_b != nullptr);
    CHECK_EQ(stack_a->id, first[0].worker);
    CHECK_EQ(stack_b->id, second[0].worker);
    CHECK_EQ(first[0].worker, second[0].worker);
    CHECK(stack_a->anchor != stack_b->anchor);
    const Symbol* to_local = find_symbol(own, "dumpstack::to_local");
    REQUIRE(to_local != nullptr);
    const uint8_t* held = a.image_bytes(to_local->address, sizeof(void*));
    REQUIRE(held != nullptr);
    const uint64_t pointer = sl_load_le64(held);
    CHECK(pointer >= stack_a->low);
    CHECK(pointer < stack_a->anchor);
    const uint64_t below = stack_a->anchor - pointer;
    const StackView* attached = find_stack(a, "test-main");
    REQUIRE(attached != nullptr);
    CHECK(attached->low < attached->anchor);
    CHECK(find_stack(done, "worker") == nullptr); // finished
    CHECK(find_stack(done, "test-main") != nullptr);

    // Comparing: the same offset below the anchor is equal, in one run or across two; another offset differs.
    CompareReport same_run, same_offset, other_offset;
    compare(first[0].bytes, first[1].bytes, own, same_run);
    CHECK_EQ(same_run.differences.size(), size_t{0});
    compare(first[0].bytes, second[0].bytes, own, same_offset);
    CHECK_EQ(same_offset.differences.size(), size_t{0});
    CHECK_EQ(same_offset.variables, uint64_t{1});
    compare(first[0].bytes, second[1].bytes, own, other_offset);
    REQUIRE_EQ(other_offset.differences.size(), size_t{1});
    const Difference& d = other_offset.differences[0];
    CHECK_EQ(d.name.c_str(), "dumpstack::to_local");
    char expected_a[64], expected_b[64];
    std::snprintf(expected_a, sizeof expected_a, "-> stack 'worker'-0x%llx", static_cast<unsigned long long>(below));
    std::snprintf(expected_b, sizeof expected_b, "-> stack 'worker'-0x%llx",
                  static_cast<unsigned long long>(below - 8));
    CHECK(contains(d.value_a, expected_a));
    CHECK(contains(d.value_b, expected_b));
}

// ---- Synthetic dumps ----------------------------------------------------------------------------------------

namespace {

// A build with four variables at `base`, and a dump of it loaded at `bias` with one arena at `arena_base`.
struct Synthetic {
    SymbolTable symbols;
    DumpView dump;
    uint8_t image[32] = {};
    uint8_t arena[64] = {};
    uint64_t base = 0;

    void build(uint64_t at, bool with_extra) {
        base = at;
        symbols.image_start = 0;
        symbols.image_end = 0x10000;
        REQUIRE(symbols.writable_ranges.push_back(AddressRange{at, sizeof image}));
        REQUIRE(symbols.add("value", "", at, 8, SymbolKind::data, symbol_compare));
        REQUIRE(symbols.add("to_value", "", at + 8, 8, SymbolKind::data, symbol_compare));
        REQUIRE(symbols.add("to_arena", "", at + 16, 8, SymbolKind::data, symbol_compare));
        REQUIRE(symbols.add("local", "a.c", at + 24, 4, SymbolKind::data, symbol_compare | symbol_local));
        if (with_extra)
            REQUIRE(symbols.add("extra", "", at + 28, 4, SymbolKind::data, symbol_compare));
        symbols.finish();
    }
    void load(uint64_t bias, uint64_t arena_base) {
        dump.load_bias = bias;
        dump.image_start = symbols.image_start;
        dump.image_end = symbols.image_end;
        dump.pointer_size = 8;
        sl_store_le64(image, 42);
        sl_store_le64(image + 8, bias + base + 4); // into value
        sl_store_le64(image + 16, arena_base + 40);
        sl_store_le32(image + 24, 9);
        sl_store_le64(arena + 8, bias + base + 8); // to to_value
        sl_store_le64(arena + 16, arena_base + 24);
        REQUIRE(dump.images.push_back(ImageView{base, sizeof image, image}));
        ArenaView view{};
        view.base = arena_base;
        view.size = 128;
        view.stored = sizeof arena;
        view.tail = 0xa5;
        view.kind = SL_MEM_ARENA_MAIN;
        std::memcpy(view.name, "main", 5);
        view.bytes = arena;
        REQUIRE(dump.arenas.push_back(view));
    }
    // A game thread's stack, and in the arena at +32 a pointer `below` bytes under its anchor.
    void stack(uint64_t low, uint64_t anchor, uint32_t id, uint64_t below) {
        StackView view{};
        view.low = low;
        view.anchor = anchor;
        view.id = id;
        std::memcpy(view.name, "worker", 7);
        REQUIRE(dump.stacks.push_back(view));
        sl_store_le64(arena + 32, anchor - below);
    }
};

} // namespace

TEST_CASE("pointers compare by target across load addresses and arena addresses") {
    Synthetic a, b;
    a.build(0x2000, false);
    a.load(0x555500000000, 0x7f0000000000);
    b.build(0x2000, false);
    b.load(0x5a5a00000000, 0x7e0000100000);
    Error error;
    CompareReport report;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, report, error));
    CHECK(report.same_build);
    CHECK_EQ(report.differences.size(), size_t{0});
    CHECK_EQ(report.variables, uint64_t{4});

    // The arena pointer moves by 8 in B; the arena's self-pointer moves too.
    sl_store_le64(b.image + 16, 0x7e0000100000 + 48);
    sl_store_le64(b.arena + 16, 0x7e0000100000 + 32);
    CompareReport moved;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, moved, error));
    REQUIRE_EQ(moved.differences.size(), size_t{2});
    CHECK_EQ(moved.differences[0].name.c_str(), "to_arena");
    CHECK(contains(moved.differences[0].value_a, "-> arena 'main'+0x28"));
    CHECK(contains(moved.differences[0].value_b, "-> arena 'main'+0x30"));
    CHECK_EQ(moved.differences[1].offset, uint64_t{16});
    CHECK_EQ(moved.arenas_differing, uint32_t{1});

    // Past the stored bytes every byte is the tail.
    b.dump.arenas[0].tail = 0;
    sl_store_le64(b.image + 16, 0x7e0000100000 + 40);
    sl_store_le64(b.arena + 16, 0x7e0000100000 + 24);
    CompareReport tail;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, tail, error));
    REQUIRE_EQ(tail.differences.size(), size_t{1});
    CHECK_EQ(tail.differences[0].offset, uint64_t{sizeof a.arena});
    CHECK_EQ(tail.differences[0].count, uint64_t{128 - sizeof a.arena});
}

TEST_CASE("dumps of different builds pair variables by name and file") {
    Synthetic a, b;
    a.build(0x2000, false);
    a.load(0x555500000000, 0x7f0000000000);
    b.build(0x3000, true);
    b.load(0x555500000000, 0x7f0000000000);
    b.symbols.build_id_size = 4; // a different build
    b.dump.build_id_size = 4;
    Error error;
    CompareReport report;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, b.symbols, CompareOptions{}, report, error));
    CHECK(!report.same_build);
    REQUIRE_EQ(report.differences.size(), size_t{1});
    CHECK(report.differences[0].kind == DifferenceKind::only_b);
    CHECK_EQ(report.differences[0].name.c_str(), "extra");

    // Each dump checks against its own build only.
    CHECK(check_symbols(a.dump, a.symbols, error));
    CHECK(!check_symbols(a.dump, b.symbols, error));
}

TEST_CASE("pointers into a stack compare by thread and offset in one build, by thread across two") {
    Synthetic a, b;
    a.build(0x2000, false);
    a.load(0x555500000000, 0x7f0000000000);
    a.stack(0x7ffd00000000, 0x7ffd00100000, 5, 0x40);
    b.build(0x2000, false);
    b.load(0x5a5a00000000, 0x7e0000100000);
    b.stack(0x7ffc00000000, 0x7ffc00080000, 5, 0x40);
    Error error;
    CompareReport report;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, report, error));
    CHECK_EQ(report.differences.size(), size_t{0});

    // Another offset below the anchor.
    sl_store_le64(b.arena + 32, 0x7ffc00080000 - 0x48);
    CompareReport offset;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, offset, error));
    REQUIRE_EQ(offset.differences.size(), size_t{1});
    CHECK_EQ(offset.differences[0].name.c_str(), "arena 'main'");
    CHECK_EQ(offset.differences[0].offset, uint64_t{32});
    CHECK(contains(offset.differences[0].value_a, "-> stack 'worker'-0x40"));
    CHECK(contains(offset.differences[0].value_b, "-> stack 'worker'-0x48"));

    // Another thread at the same offset.
    sl_store_le64(b.arena + 32, 0x7ffc00080000 - 0x40);
    b.dump.stacks[0].id = 6;
    CompareReport thread;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, thread, error));
    CHECK_EQ(thread.differences.size(), size_t{1});

    // Dumps of two builds: the thread alone, whatever the offset.
    Synthetic c;
    c.build(0x3000, true);
    c.load(0x555500000000, 0x7f0000000000);
    c.stack(0x7ffd00000000, 0x7ffd00100000, 5, 0x58);
    c.symbols.build_id_size = 4;
    c.dump.build_id_size = 4;
    CompareReport builds;
    REQUIRE(compare_dumps(a.dump, a.symbols, c.dump, c.symbols, CompareOptions{}, builds, error));
    CHECK(!builds.same_build);
    REQUIRE_EQ(builds.differences.size(), size_t{1});
    CHECK(builds.differences[0].kind == DifferenceKind::only_b); // the extra variable
    c.dump.stacks[0].id = 6;
    CompareReport builds_thread;
    REQUIRE(compare_dumps(a.dump, a.symbols, c.dump, c.symbols, CompareOptions{}, builds_thread, error));
    REQUIRE_EQ(builds_thread.differences.size(), size_t{2});
    CHECK_EQ(builds_thread.differences[1].name.c_str(), "arena 'main'");
}

TEST_CASE("a pointer into a stack on one side only differs, even with equal bits") {
    Synthetic a, b;
    a.build(0x2000, false);
    a.load(0x555500000000, 0x7f0000000000);
    a.stack(0x7ffd00000000, 0x7ffd00100000, 5, 0x40);
    b.build(0x2000, false);
    b.load(0x555500000000, 0x7f0000000000);
    sl_store_le64(b.arena + 32, 0x7ffd00100000 - 0x40); // no stack chunk in B
    Error error;
    CompareReport report;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, report, error));
    REQUIRE_EQ(report.differences.size(), size_t{1});
    CHECK_EQ(report.differences[0].offset, uint64_t{32});
    CHECK(contains(report.differences[0].value_a, "-> stack 'worker'-0x40"));
    CHECK(!contains(report.differences[0].value_b, "->"));

    // Without stack chunks on either side, the word compares by value, as before.
    a.dump.stacks.clear();
    CompareReport neither;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, neither, error));
    CHECK_EQ(neither.differences.size(), size_t{0});
}

TEST_CASE("equal bits that point into one dump only are data when the other holds that place elsewhere") {
    constexpr uint64_t bias_a = 0x555500000000, bias_b = 0x5a5a00000000;
    constexpr uint64_t arena_a = 0x7f0000000000, arena_b = 0x7e0000100000;
    constexpr uint64_t anchor_a = 0x7ffd00100000, anchor_b = 0x7ffc00080000;
    Synthetic a, b;
    a.build(0x2000, false);
    a.load(bias_a, arena_a);
    a.stack(0x7ffd00000000, anchor_a, 5, 0x40);
    b.build(0x2000, false);
    b.load(bias_b, arena_b);
    b.stack(0x7ffc00000000, anchor_b, 5, 0x40);
    Error error;

    // Two processes: into A's image, B's image, A's arena and A's stack, each held elsewhere by the other dump.
    const uint64_t data[] = {bias_a + 0x2000 + 4, bias_b + 0x2000 + 4, arena_a + 40, anchor_a - 0x40};
    for (uint64_t word : data) {
        sl_store_le64(a.image, word);
        sl_store_le64(b.image, word);
        CompareReport report;
        REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, report, error));
        CHECK_EQ(report.differences.size(), size_t{0});
        CHECK_EQ(report.variables, uint64_t{4});
    }

    // Unequal bits compare by target, as before.
    sl_store_le64(a.image, bias_a + 0x2000 + 4);
    sl_store_le64(b.image, 42);
    CompareReport unequal;
    REQUIRE(compare_dumps(a.dump, a.symbols, b.dump, a.symbols, CompareOptions{}, unequal, error));
    REQUIRE_EQ(unequal.differences.size(), size_t{1});
    CHECK_EQ(unequal.differences[0].name.c_str(), "value");

    // No counterpart: B has no stack of thread 5.
    Synthetic c;
    c.build(0x2000, false);
    c.load(bias_b, arena_b);
    sl_store_le64(a.image, anchor_a - 0x40);
    sl_store_le64(c.image, anchor_a - 0x40);
    sl_store_le64(a.arena + 32, 0);
    CompareReport alone;
    REQUIRE(compare_dumps(a.dump, a.symbols, c.dump, a.symbols, CompareOptions{}, alone, error));
    REQUIRE_EQ(alone.differences.size(), size_t{1});
    CHECK_EQ(alone.differences[0].name.c_str(), "value");
    CHECK(contains(alone.differences[0].value_a, "-> stack 'worker'-0x40"));

    // One process: the same load bias, B's arena moved. A stale pointer into the arena's old place still differs.
    Synthetic d, e;
    d.build(0x2000, false);
    d.load(bias_a, arena_a);
    e.build(0x2000, false);
    e.load(bias_a, arena_b);
    sl_store_le64(d.image, arena_a + 40);
    sl_store_le64(e.image, arena_a + 40);
    CompareReport one;
    REQUIRE(compare_dumps(d.dump, d.symbols, e.dump, d.symbols, CompareOptions{}, one, error));
    REQUIRE_EQ(one.differences.size(), size_t{1});
    CHECK_EQ(one.differences[0].name.c_str(), "value");
    CHECK(contains(one.differences[0].value_a, "-> arena 'main'+0x28"));
}

TEST_CASE("a manifest keeps the symbols, the filter and the layout") {
    Synthetic a;
    a.build(0x2000, false);
    a.symbols.build_id_size = 3;
    a.symbols.build_id[0] = 0xab;
    a.symbols.format = ImageFormat::elf;
    ByteBuffer manifest;
    REQUIRE(write_manifest(a.symbols, manifest));
    SymbolTable back;
    Error error;
    REQUIRE(read_symbols(manifest.data(), manifest.size(), back, error, nullptr));
    REQUIRE_EQ(back.symbols.size(), a.symbols.symbols.size());
    for (size_t i = 0; i < back.symbols.size(); ++i) {
        const Symbol& x = a.symbols.symbols[i];
        const Symbol& y = back.symbols[i];
        CHECK_EQ(x.address, y.address);
        CHECK_EQ(x.size, y.size);
        CHECK(a.symbols.name(x) == back.name(y));
        CHECK(a.symbols.file(x) == back.file(y));
        CHECK_EQ(x.flags, y.flags);
    }
    REQUIRE_EQ(back.writable_ranges.size(), size_t{1});
    CHECK_EQ(back.writable_ranges[0].address, uint64_t{0x2000});
    CHECK_EQ(back.build_id_size, uint32_t{3});
    CHECK_EQ(back.build_id[0], uint8_t{0xab});
    CHECK_EQ(back.image_end, uint64_t{0x10000});
    CHECK(back.format == ImageFormat::elf);

    // Damaged manifests are refused.
    CHECK(!read_symbols(manifest.data(), 40, back, error, nullptr));
    manifest.data()[0] = 'X';
    CHECK(!read_symbols(manifest.data(), manifest.size(), back, error, nullptr));
}
