// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/fmt/disc/disc.h>

#include "disc_image.hpp"
#include "sl_test.hpp"

#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_disc_c(void);

using namespace disc_image;

namespace {

struct Memory {
    const std::vector<unsigned char>* image;
    int fail = 0; // fail reads from this many calls on, when nonzero
    int calls = 0;
};

int read_memory(void* user, uint64_t offset, void* buffer, size_t size) {
    auto* m = static_cast<Memory*>(user);
    REQUIRE(offset <= m->image->size() && size <= m->image->size() - offset); // the reader never asks past the end
    if (m->fail != 0 && ++m->calls >= m->fail)
        return 0;
    std::memcpy(buffer, m->image->data() + offset, size);
    return 1;
}

sl_disc_source source_of(Memory& memory) {
    return sl_disc_source{.read = read_memory, .user = &memory, .size = memory.image->size()};
}

sl_disc_result open_image(const std::vector<unsigned char>& image) {
    Memory memory{&image};
    const sl_disc_source source = source_of(memory);
    sl_disc* disc = nullptr;
    const sl_disc_result result = sl_disc_open(&source, &disc);
    CHECK_EQ(disc != nullptr, result == SL_DISC_OK);
    sl_disc_close(disc);
    return result;
}

std::string path_of(const sl_disc* disc, uint32_t index) {
    char buffer[64];
    size_t length = 0;
    REQUIRE_EQ(sl_disc_entry_path(disc, index, buffer, sizeof buffer, &length), SL_DISC_OK);
    CHECK_EQ(length, std::strlen(buffer));
    return buffer;
}

} // namespace

TEST_CASE("identify tells formats apart by their magic numbers") {
    const auto check = [](std::vector<unsigned char> head, sl_disc_result want_result, sl_disc_format want) {
        Memory memory{&head};
        const sl_disc_source source = source_of(memory);
        sl_disc_format format = SL_DISC_FORMAT_GCM;
        CHECK_EQ(sl_disc_identify(&source, &format), want_result);
        CHECK_EQ(format, want);
    };
    check(make_image(), SL_DISC_OK, SL_DISC_FORMAT_GCM);
    std::vector<unsigned char> wii(0x40);
    put32(wii, 0x18, 0x5d1c9ea3u);
    check(wii, SL_DISC_OK, SL_DISC_FORMAT_WII);
    check({'R', 'V', 'Z', 1, 0, 0, 0, 0}, SL_DISC_OK, SL_DISC_FORMAT_RVZ);
    check({'W', 'I', 'A', 1}, SL_DISC_OK, SL_DISC_FORMAT_WIA);
    check({0x01, 0xc0, 0x0b, 0xb1}, SL_DISC_OK, SL_DISC_FORMAT_GCZ);
    check({'C', 'I', 'S', 'O'}, SL_DISC_OK, SL_DISC_FORMAT_CISO);
    check({'W', 'B', 'F', 'S'}, SL_DISC_OK, SL_DISC_FORMAT_WBFS);
    check({0xae, 0x0f, 0x38, 0xa2}, SL_DISC_OK, SL_DISC_FORMAT_TGC);
    check(std::vector<unsigned char>(64, 0x11), SL_DISC_NOT_A_DISC, SL_DISC_FORMAT_UNKNOWN);
    check({'R', 'V'}, SL_DISC_NOT_A_DISC, SL_DISC_FORMAT_UNKNOWN); // shorter than any magic number
    check({}, SL_DISC_NOT_A_DISC, SL_DISC_FORMAT_UNKNOWN);

    CHECK_EQ(open_image(wii), SL_DISC_UNSUPPORTED);
    CHECK_EQ(open_image({'R', 'V', 'Z', 1}), SL_DISC_UNSUPPORTED);
    CHECK_EQ(open_image(std::vector<unsigned char>(0x3000)), SL_DISC_NOT_A_DISC);
}

TEST_CASE("the header gives the game's ID, revision, name and system areas") {
    const std::vector<unsigned char> image = make_image();
    Memory memory{&image};
    const sl_disc_source source = source_of(memory);
    sl_disc* disc = nullptr;
    REQUIRE_EQ(sl_disc_open(&source, &disc), SL_DISC_OK);
    const sl_disc_info* info = sl_disc_get_info(disc);
    CHECK_EQ(std::string(info->id), std::string("SLTE01"));
    CHECK_EQ(info->disc_number, 0);
    CHECK_EQ(info->revision, 2);
    CHECK_EQ(std::string(info->name), std::string("Sonar Test Disc"));
    CHECK_EQ(info->entry_count, 6u);
    const sl_disc_range want[] = {{0, 0x440}, {0x440, 0x2000}, {0x2440, 0x140}, {0x3000, 0x380}, {fst_at, 6 * 12 + 48}};
    const char* const names[] = {"boot.bin", "bi2.bin", "apploader.img", "main.dol", "fst.bin"};
    for (int i = 0; i < 5; ++i) {
        const auto area = static_cast<sl_disc_system>(i);
        sl_disc_range range{};
        REQUIRE_EQ(sl_disc_get_system(disc, area, &range), SL_DISC_OK);
        CHECK_EQ(range.offset, want[i].offset);
        CHECK_EQ(range.size, want[i].size);
        CHECK_EQ(std::string(sl_disc_system_name(area)), names[i]);
    }
    // The areas end after fst.bin.
    sl_disc_range past{};
    CHECK_EQ(sl_disc_get_system(disc, static_cast<sl_disc_system>(5), &past), SL_DISC_NOT_FOUND);
    CHECK(sl_disc_system_name(static_cast<sl_disc_system>(5)) == nullptr);
    CHECK_EQ(sl_disc_get_system(nullptr, SL_DISC_BOOT, &past), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(sl_disc_get_system(disc, SL_DISC_BOOT, nullptr), SL_DISC_INVALID_ARGUMENT);
    unsigned char boot[6];
    REQUIRE_EQ(sl_disc_read(disc, 0, boot, sizeof boot), SL_DISC_OK);
    CHECK(std::memcmp(boot, "SLTE01", 6) == 0);
    CHECK_EQ(sl_disc_read(disc, image.size() - 2, boot, 4), SL_DISC_INVALID_ARGUMENT);
    sl_disc_close(disc);
}

TEST_CASE("entries, paths and lookups follow the table") {
    const std::vector<unsigned char> image = make_image();
    Memory memory{&image};
    const sl_disc_source source = source_of(memory);
    sl_disc* disc = nullptr;
    REQUIRE_EQ(sl_disc_open(&source, &disc), SL_DISC_OK);

    sl_disc_entry entry;
    REQUIRE_EQ(sl_disc_entry_get(disc, 0, &entry), SL_DISC_OK);
    CHECK_EQ(std::string(entry.name), std::string(""));
    CHECK_EQ(entry.is_directory, 1u);
    CHECK_EQ(entry.next, 6u);
    REQUIRE_EQ(sl_disc_entry_get(disc, 2, &entry), SL_DISC_OK);
    CHECK_EQ(std::string(entry.name), std::string("Data"));
    CHECK_EQ(entry.is_directory, 1u);
    CHECK_EQ(entry.parent, 0u);
    CHECK_EQ(entry.next, 5u);
    REQUIRE_EQ(sl_disc_entry_get(disc, 3, &entry), SL_DISC_OK);
    CHECK_EQ(entry.is_directory, 0u);
    CHECK_EQ(entry.parent, 2u);
    CHECK_EQ(entry.offset, 0x5100u);
    CHECK_EQ(entry.size, 0x40u);
    REQUIRE_EQ(sl_disc_entry_get(disc, 5, &entry), SL_DISC_OK);
    CHECK_EQ(entry.parent, 0u);
    CHECK_EQ(sl_disc_entry_get(disc, 6, &entry), SL_DISC_INVALID_ARGUMENT);

    CHECK_EQ(path_of(disc, 0), std::string(""));
    CHECK_EQ(path_of(disc, 2), std::string("Data"));
    CHECK_EQ(path_of(disc, 3), std::string("Data/Forest.ARC"));
    CHECK_EQ(path_of(disc, 5), std::string("last.bin"));
    char small[8];
    size_t length = 0;
    CHECK_EQ(sl_disc_entry_path(disc, 3, small, sizeof small, &length), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(length, 15u);
    CHECK_EQ(sl_disc_entry_path(disc, 3, nullptr, 0, &length), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(length, 15u);

    const auto find = [&](const char* path) {
        uint32_t index = 99;
        const sl_disc_result r = sl_disc_find(disc, path, &index);
        return r == SL_DISC_OK ? static_cast<int>(index) : -static_cast<int>(r);
    };
    CHECK_EQ(find("Data/Forest.ARC"), 3);
    CHECK_EQ(find("/data/forest.arc"), 3);
    CHECK_EQ(find("DATA//FOREST.arc"), 3);
    CHECK_EQ(find("data/../last.bin"), 5);
    CHECK_EQ(find("./opening.bnr"), 1);
    CHECK_EQ(find("data/empty.bin"), 4);
    CHECK_EQ(find("data"), 2);
    CHECK_EQ(find("data/"), 2);
    CHECK_EQ(find(""), 0);
    CHECK_EQ(find("/"), 0);
    CHECK_EQ(find(".."), 0);       // the root is its own parent
    CHECK_EQ(find("last.bin"), 5); // skips Data's entries
    CHECK_EQ(find("forest.arc"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(find("data/missing"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(find("opening.bnr/x"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(find("last.bi"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(find("last.bins"), -SL_DISC_NOT_FOUND);
    sl_disc_close(disc);
}

TEST_CASE("a path names a system area under sys/, before any file of the table") {
    const auto area_of = [](const char* path) {
        sl_disc_system area = SL_DISC_BOOT;
        const sl_disc_result r = sl_disc_system_from_path(path, &area);
        return r == SL_DISC_OK ? static_cast<int>(area) : -static_cast<int>(r);
    };
    CHECK_EQ(area_of("sys/boot.bin"), SL_DISC_BOOT);
    CHECK_EQ(area_of("sys/bi2.bin"), SL_DISC_BI2);
    CHECK_EQ(area_of("sys/apploader.img"), SL_DISC_APPLOADER);
    CHECK_EQ(area_of("sys/main.dol"), SL_DISC_DOL);
    CHECK_EQ(area_of("sys/fst.bin"), SL_DISC_FST);
    CHECK_EQ(area_of("./SYS//Main.DOL"), SL_DISC_DOL);
    CHECK_EQ(area_of("/data/../sys/x/../fst.bin"), SL_DISC_FST);
    CHECK_EQ(area_of("a/b/../../sys/boot.bin"), SL_DISC_BOOT);
    CHECK_EQ(area_of("sys/boot.bin/"), SL_DISC_BOOT);
    CHECK_EQ(area_of("sys"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(area_of("sys/boot.bi"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(area_of("sys/boot.bin/x"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(area_of("files/sys/boot.bin"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(area_of("sy/boot.bin"), -SL_DISC_NOT_FOUND);
    CHECK_EQ(area_of("boot.bin"), -SL_DISC_NOT_FOUND);
    sl_disc_system area = SL_DISC_BOOT;
    CHECK_EQ(sl_disc_system_from_path(nullptr, &area), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(sl_disc_system_from_path("sys/boot.bin", nullptr), SL_DISC_INVALID_ARGUMENT);

    // A table with a sys/ directory of its own: its boot.bin is found by sl_disc_find, but the path names the area.
    const std::vector<Entry> entries = {
        {1, "", 0, 4}, {1, "SYS", 0, 4}, {0, "Boot.bin", 0x5000, 0x20}, {0, "notes.txt", 0x5100, 0x40}};
    const std::vector<unsigned char> image = make_image(entries);
    Memory memory{&image};
    const sl_disc_source source = source_of(memory);
    sl_disc* disc = nullptr;
    REQUIRE_EQ(sl_disc_open(&source, &disc), SL_DISC_OK);
    const auto locate = [&](const char* path) {
        sl_disc_range range{99, 99};
        const sl_disc_result r = sl_disc_locate(disc, path, &range);
        return r == SL_DISC_OK ? range : sl_disc_range{static_cast<uint64_t>(r), 0};
    };
    const auto same = [](sl_disc_range a, sl_disc_range b) { return a.offset == b.offset && a.size == b.size; };
    CHECK(same(locate("sys/boot.bin"), {0, 0x440}));
    CHECK(same(locate("SYS/MAIN.DOL"), {0x3000, 0x380}));
    CHECK(same(locate("sys/notes.txt"), {0x5100, 0x40}));
    CHECK(same(locate("sys"), {static_cast<uint64_t>(SL_DISC_NOT_FOUND), 0}));
    CHECK(same(locate("missing"), {static_cast<uint64_t>(SL_DISC_NOT_FOUND), 0}));
    uint32_t index = 0;
    CHECK_EQ(sl_disc_find(disc, "sys/boot.bin", &index), SL_DISC_OK);
    CHECK_EQ(index, 2u);
    sl_disc_range range{};
    CHECK_EQ(sl_disc_locate(nullptr, "sys/boot.bin", &range), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(sl_disc_locate(disc, nullptr, &range), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(sl_disc_locate(disc, "sys/boot.bin", nullptr), SL_DISC_INVALID_ARGUMENT);
    sl_disc_close(disc);
}

TEST_CASE("file reads stop at the file's end") {
    const std::vector<unsigned char> image = make_image();
    Memory memory{&image};
    const sl_disc_source source = source_of(memory);
    sl_disc* disc = nullptr;
    REQUIRE_EQ(sl_disc_open(&source, &disc), SL_DISC_OK);
    unsigned char buffer[0x80];
    size_t got = 99;
    REQUIRE_EQ(sl_disc_read_file(disc, 3, 0, buffer, sizeof buffer, &got), SL_DISC_OK);
    CHECK_EQ(got, 0x40u);
    CHECK_EQ(buffer[0x3f], 0x3f);
    REQUIRE_EQ(sl_disc_read_file(disc, 3, 0x3c, buffer, 8, &got), SL_DISC_OK);
    CHECK_EQ(got, 4u);
    CHECK_EQ(buffer[0], 0x3c);
    REQUIRE_EQ(sl_disc_read_file(disc, 3, 0x10, buffer, 2, &got), SL_DISC_OK);
    CHECK_EQ(got, 2u);
    CHECK_EQ(buffer[1], 0x11);
    REQUIRE_EQ(sl_disc_read_file(disc, 3, 0x40, buffer, 8, &got), SL_DISC_OK);
    CHECK_EQ(got, 0u);
    REQUIRE_EQ(sl_disc_read_file(disc, 4, 0, buffer, 8, &got), SL_DISC_OK);
    CHECK_EQ(got, 0u);
    CHECK_EQ(sl_disc_read_file(disc, 2, 0, buffer, 8, &got), SL_DISC_INVALID_ARGUMENT);
    CHECK_EQ(sl_disc_read_file(disc, 9, 0, buffer, 8, &got), SL_DISC_INVALID_ARGUMENT);
    sl_disc_close(disc);
}

TEST_CASE("a damaged image is refused without leaking") {
    const sl_alloc_stats before = sl_mem_stats();

    CHECK_EQ(open_image(make_image()), SL_DISC_OK);
    std::vector<unsigned char> image = make_image();
    image.resize(0x5208); // last.bin runs past the end
    CHECK_EQ(open_image(image), SL_DISC_TRUNCATED);
    image = make_image();
    image.resize(0x2450); // the apploader's header is cut short
    CHECK_EQ(open_image(image), SL_DISC_TRUNCATED);
    image = make_image();
    put32(image, 0x424, 0x5200); // the table runs past the end
    CHECK_EQ(open_image(image), SL_DISC_TRUNCATED);
    image = make_image();
    put32(image, 0x3000 + 0xac, 0x10000); // the DOL's data section runs past the end
    CHECK_EQ(open_image(image), SL_DISC_TRUNCATED);
    image = make_image();
    put32(image, 0x2440 + 0x14, 0x10000); // so does the apploader
    CHECK_EQ(open_image(image), SL_DISC_TRUNCATED);

    std::vector<Entry> entries = standard_entries;
    entries[2].b = 7; // Data's range passes the root's
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    entries = standard_entries;
    entries[2].a = 1; // Data names the wrong parent
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    entries = standard_entries;
    entries[2].b = 2; // Data ends before itself
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    entries = standard_entries;
    entries[0].kind = 0; // the root is not a directory
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    entries = standard_entries;
    entries[0].b = 0; // no entries
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    entries = standard_entries;
    entries[0].b = 100; // more entries than the table holds
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    entries = standard_entries;
    entries[3].kind = 2;
    CHECK_EQ(open_image(make_image(entries)), SL_DISC_BAD_TABLE);
    image = make_image();
    put32(image, fst_at + 12 * 3, 0x500); // a name past the names
    CHECK_EQ(open_image(image), SL_DISC_BAD_TABLE);
    image = make_image();
    put32(image, 0x428, 6 * 12 + 47); // the names end without their last NUL
    CHECK_EQ(open_image(image), SL_DISC_BAD_TABLE);

    // A read that fails at each step of opening.
    image = make_image();
    for (int fail = 1; fail <= 6; ++fail) {
        Memory memory{&image, fail};
        const sl_disc_source source = source_of(memory);
        sl_disc* disc = nullptr;
        const sl_disc_result r = sl_disc_open(&source, &disc);
        CHECK_EQ(r, SL_DISC_READ_FAILED);
        CHECK(disc == nullptr);
    }
    CHECK_EQ(sl_disc_open(nullptr, nullptr), SL_DISC_INVALID_ARGUMENT);
    sl_disc* disc = reinterpret_cast<sl_disc*>(1);
    CHECK_EQ(sl_disc_open(nullptr, &disc), SL_DISC_INVALID_ARGUMENT);
    CHECK(disc == nullptr);
    sl_disc_close(nullptr);

    CHECK_EQ(sl_mem_stats().bytes_live, before.bytes_live);
}

TEST_CASE("every result has a description") {
    for (int r = SL_DISC_OK; r <= SL_DISC_INVALID_ARGUMENT; ++r)
        CHECK(std::strcmp(sl_disc_result_string(static_cast<sl_disc_result>(r)), "unknown result") != 0);
}

TEST_CASE("disc.h compiles as C") { CHECK_EQ(sl_test_disc_c(), 0); }
