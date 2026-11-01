#include <sonar/base/alloc.h>
#include <sonar/disc/disc.h>

#include "sl_test.hpp"

#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_disc_c(void);

namespace {

void put32(std::vector<unsigned char>& image, size_t at, uint32_t value) {
    for (int i = 0; i < 4; ++i)
        image[at + static_cast<size_t>(i)] = static_cast<unsigned char>(value >> (24 - 8 * i));
}

struct Entry {
    unsigned char kind; // 0 file, 1 directory
    const char* name;
    uint32_t a, b; // file: offset, size; directory: parent, next
};

constexpr size_t fst_at = 0x4000;

// A GameCube image: the header, an apploader of 0x20 + 0x100 + 0x20 bytes, a DOL at 0x3000 whose sections end at
// 0x380, and this table at 0x4000:
//
//   0 (root)          next 6
//   1 opening.bnr     0x20 bytes at 0x5000
//   2 Data/           next 5
//   3   Forest.ARC    0x40 bytes at 0x5100
//   4   empty.bin     0 bytes
//   5 last.bin        0x10 bytes at 0x5200
const std::vector<Entry> standard_entries = {
    {1, "", 0, 6},          {0, "opening.bnr", 0x5000, 0x20}, {1, "Data", 0, 5}, {0, "Forest.ARC", 0x5100, 0x40},
    {0, "empty.bin", 0, 0}, {0, "last.bin", 0x5200, 0x10},
};

std::vector<unsigned char> make_image(const std::vector<Entry>& entries = standard_entries) {
    std::vector<unsigned char> image(0x5210);
    std::memcpy(image.data(), "SLTE01", 6);
    image[6] = 0; // disc number
    image[7] = 2; // revision
    put32(image, 0x1c, 0xc2339f3du);
    std::strcpy(reinterpret_cast<char*>(image.data() + 0x20), "Sonar Test Disc");
    put32(image, 0x420, 0x3000);
    put32(image, 0x2440 + 0x14, 0x100);
    put32(image, 0x2440 + 0x18, 0x20);
    put32(image, 0x3000 + 0x00, 0x100); // text 0
    put32(image, 0x3000 + 0x90, 0x200);
    put32(image, 0x3000 + 0x1c, 0x300); // data 0
    put32(image, 0x3000 + 0xac, 0x80);

    std::string names;
    std::vector<uint32_t> name_offsets;
    for (const Entry& e : entries) {
        name_offsets.push_back(static_cast<uint32_t>(names.size()));
        names += e.name;
        names += '\0';
    }
    const size_t fst_size = entries.size() * 12 + names.size();
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t at = fst_at + 12 * i;
        put32(image, at, name_offsets[i]);
        image[at] = entries[i].kind;
        put32(image, at + 4, entries[i].a);
        put32(image, at + 8, entries[i].b);
    }
    std::memcpy(image.data() + fst_at + entries.size() * 12, names.data(), names.size());
    put32(image, 0x424, fst_at);
    put32(image, 0x428, static_cast<uint32_t>(fst_size));
    for (uint32_t i = 0; i < 0x40; ++i)
        image[0x5100 + i] = static_cast<unsigned char>(i);
    return image;
}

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

sl_disc_source source_of(Memory& memory) { return sl_disc_source{read_memory, &memory, memory.image->size()}; }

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
    const sl_disc_range want[SL_DISC_SYSTEM_COUNT] = {
        {0, 0x440}, {0x440, 0x2000}, {0x2440, 0x140}, {0x3000, 0x380}, {fst_at, 6 * 12 + 48}};
    for (int i = 0; i < SL_DISC_SYSTEM_COUNT; ++i) {
        CHECK_EQ(info->system[i].offset, want[i].offset);
        CHECK_EQ(info->system[i].size, want[i].size);
    }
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
    for (int r = 0; r < SL_DISC_RESULT_COUNT; ++r)
        CHECK(std::strcmp(sl_disc_result_string(static_cast<sl_disc_result>(r)), "unknown result") != 0);
}

TEST_CASE("disc.h compiles as C") { CHECK_EQ(sl_test_disc_c(), 0); }
