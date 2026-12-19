// SPDX-License-Identifier: GPL-3.0-or-later
// Packages mounted by fs (SL_MOUNT_PACKAGE), written by sonar::import: reads, directories, case folding, layering,
// the paths the importer left out, every damage and mismatch, refused writes, and sl-package verify on each.
#include "fs/file_system.hpp"
#include "fs/package_format.hpp"
#include "fs/package_lz4.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/fs.h>
#include <sonar/import.h>
#include <sonar/sonar.h>

#include "disc_image.hpp"
#include "fs_test_util.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifndef SL_TEST_PACKAGE_TOOL
#error "SL_TEST_PACKAGE_TOOL must name the sl-package executable"
#endif

using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;
using namespace sonar::fs;

namespace {

constexpr const char* importer = "sl-test";
constexpr uint32_t importer_version = 7;
constexpr size_t big_size = 100000;

// A pattern of `size` bytes: byte i is (i * 7 + i / 251 + seed) mod 256.
std::string pattern(size_t size, size_t seed) {
    std::string data(size, '\0');
    for (size_t i = 0; i < size; ++i)
        data[i] = static_cast<char>((i * 7 + i / 251 + seed) & 0xff);
    return data;
}

// An entry's bytes: a pattern, or the input as it is when the entry has one.
struct Content {
    size_t size;
    size_t seed;
};

sl_result convert(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    if (!user)
        return sl_import_write(out, inputs[0], sizes[0]);
    const auto* content = static_cast<const Content*>(user);
    const std::string data = pattern(content->size, content->seed);
    return sl_import_write(out, data.data(), data.size());
}

Content diq{3, 1};
Content a_bin{40, 2}; // not a multiple of 32, so a gap follows
Content b_bin{33, 3};
Content x_bin{big_size, 4};
Content y_bin{0, 5};
Content z_bin{64, 6};
const sl_import_input banner[] = {{"opening.bnr", 0, 0}};

// The test's package, its entries in table order (each pattern has its own recipe, since entries with the same
// recipe and inputs share one cache file): "DIQ", "a.bin", "b.bin", "dip", "dir/sub/z.bin", "dir/x.bin",
// "dir/y.bin".
std::string make_package(const TempDir& tmp) {
    const std::string image = tmp / "disc.iso";
    std::vector<unsigned char> disc = disc_image::make_image();
    write_host_file(image, std::string(disc.begin(), disc.end()));
    const std::string output = tmp / "good.slpack";
    const std::string cache = tmp / "cache";
    const sl_import_desc desc{image.c_str(), output.c_str(), cache.c_str(), importer, importer_version};
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    const sl_import_entry entries[] = {
        {"dir/x.bin", nullptr, 0, "x", 1, convert, &x_bin},     {"dir/y.bin", nullptr, 0, "y", 1, convert, &y_bin},
        {"dir/sub/z.bin", nullptr, 0, "z", 1, convert, &z_bin}, {"a.bin", nullptr, 0, "a", 1, convert, &a_bin},
        {"b.bin", nullptr, 0, "b", 1, convert, &b_bin},         {"DIQ", nullptr, 0, "diq", 1, convert, &diq},
        {"dip", banner, 1, "copy", 1, convert, nullptr},
    };
    for (const sl_import_entry& entry : entries)
        CHECK_EQ(sl_import_add(imp, &entry), SL_OK);
    REQUIRE_EQ(sl_import_finish(imp, nullptr), SL_OK);
    return read_host_file(output);
}

sl_fs_desc local_desc() {
    sl_fs_desc desc{};
    desc.io_threads = 2;
    desc.flags = SL_FS_INIT_NO_USER_MOUNT;
    return desc;
}

sl_result mount_package(FileSystem& fs, const std::string& path, uint32_t flags = 0, const char* id = importer,
                        uint32_t version = importer_version, sl_mount* out = nullptr) {
    sl_mount m{};
    const sl_mount_desc desc{.name = "game",
                             .host_path = path.c_str(),
                             .flags = SL_MOUNT_PACKAGE | flags,
                             .importer = id,
                             .importer_version = version};
    return fs.mount(&desc, out ? out : &m);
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

std::vector<std::string> list(FileSystem& fs, const char* path) {
    Names names;
    CHECK_EQ(fs.list(path, &Names::add, &names), SL_OK);
    return names.names;
}

// The package's layout, read back from its header and entry table (docs/file-formats.md, "Package format").
struct Layout {
    uint64_t names_offset, provenance_offset, provenance_end;
    std::vector<std::pair<std::string, size_t>> entries; // each entry's path and table offset
    uint64_t data_offset(const std::string& bytes, size_t entry) const {
        return sl_load_le64(reinterpret_cast<const uint8_t*>(bytes.data()) + entries[entry].second + 16);
    }
    uint64_t data_size(const std::string& bytes, size_t entry) const {
        return sl_load_le64(reinterpret_cast<const uint8_t*>(bytes.data()) + entries[entry].second + 24);
    }
};

Layout layout(const std::string& bytes) {
    const auto* p = reinterpret_cast<const uint8_t*>(bytes.data());
    Layout out{sl_load_le64(p + 40), sl_load_le64(p + 56), sl_load_le64(p + 56) + sl_load_le64(p + 64), {}};
    const uint32_t count = sl_load_le32(p + 24);
    for (uint32_t i = 0; i < count; ++i) {
        const size_t at = package::header_size + package::entry_size * i;
        out.entries.emplace_back(std::string(bytes.c_str() + sl_load_le64(p + at), sl_load_le32(p + at + 8)), at);
    }
    return out;
}

// Rewrites the tables hash and the header hash to fit the bytes, so a structural damage is found as itself.
std::string rehash(std::string bytes) {
    auto* p = reinterpret_cast<uint8_t*>(bytes.data());
    const uint64_t end = sl_load_le64(p + 56) + sl_load_le64(p + 64);
    if (end <= bytes.size())
        sl_store_le64(p + 72, sl_hash_xxh3(p + package::header_size, end - package::header_size, 0));
    sl_store_le64(p + 120, sl_hash_xxh3(p, 120, 0));
    return bytes;
}

std::string flipped(std::string bytes, size_t at) {
    bytes[at] = static_cast<char>(bytes[at] ^ 0x10);
    return bytes;
}

// The bytes with the path at `entry` replaced by one of the same length.
std::string renamed(const std::string& bytes, const Layout& l, size_t entry, const char* path) {
    std::string out = bytes;
    const auto* p = reinterpret_cast<const uint8_t*>(bytes.data());
    const uint64_t at = sl_load_le64(p + l.entries[entry].second);
    REQUIRE_EQ(std::strlen(path), l.entries[entry].first.size());
    std::memcpy(out.data() + at, path, std::strlen(path));
    return rehash(out);
}

int verify(const std::string& path) {
    const std::string command = std::string("\"") + SL_TEST_PACKAGE_TOOL + "\" verify \"" + path + "\"";
    return sonar::test::run_shell_command(command);
}

} // namespace

TEST_CASE("a package's entries read whole and in parts from several threads") {
    TempDir tmp("reads");
    make_package(tmp);
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    REQUIRE_EQ(mount_package(fs, tmp / "good.slpack"), SL_OK);

    const std::vector<unsigned char> disc = disc_image::make_image();
    CHECK(read_all(fs, "game:dip") == std::string(disc.begin() + 0x5000, disc.begin() + 0x5020));
    CHECK(read_all(fs, "game:DIQ") == pattern(3, 1));
    CHECK(read_all(fs, "game:a.bin") == pattern(40, 2));
    CHECK(read_all(fs, "game:dir/y.bin").empty());
    CHECK(read_all(fs, "game:dir/sub/z.bin") == pattern(64, 6));

    const std::string big = pattern(big_size, 4);
    sl_file shared{};
    REQUIRE_EQ(fs.open("game:dir/x.bin", 0, &shared), SL_OK);
    std::atomic<int> failures{0};
    std::vector<std::thread> threads;
    for (size_t t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            sl_file own{};
            if (fs.open("game:dir/x.bin", 0, &own) != SL_OK) {
                ++failures;
                return;
            }
            std::string whole(big_size, '\0');
            size_t read = 0;
            if (fs.read(own, 0, whole.data(), whole.size(), &read) != SL_OK || read != big_size || whole != big)
                ++failures;
            // Parts of different sizes, through this thread's file and the shared one, up to and past the end.
            for (size_t offset = t * 97; offset < big_size + 500; offset += 4099 + t) {
                char part[1500];
                const sl_file file = offset % 2 ? own : shared;
                if (fs.read(file, offset, part, sizeof part, &read) != SL_OK)
                    ++failures;
                const size_t want = offset >= big_size ? 0 : std::min(sizeof part, big_size - offset);
                if (read != want || std::memcmp(part, big.data() + std::min(offset, big_size), read) != 0)
                    ++failures;
            }
            if (fs.close(own) != SL_OK)
                ++failures;
        });
    }
    for (std::thread& thread : threads)
        thread.join();
    CHECK_EQ(failures.load(), 0);
    uint64_t size = 0;
    CHECK_EQ(fs.size(shared, &size), SL_OK);
    CHECK_EQ(size, uint64_t{big_size});
    CHECK_EQ(fs.close(shared), SL_OK);
    fs.stop();
}

TEST_CASE("a package's directories list and stat as its entries imply") {
    TempDir tmp("directories");
    make_package(tmp);
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    REQUIRE_EQ(mount_package(fs, tmp / "good.slpack"), SL_OK);

    CHECK(list(fs, "game:") == std::vector<std::string>({"DIQ", "a.bin", "b.bin", "dip", "dir"}));
    CHECK(list(fs, "game:dir") == std::vector<std::string>({"sub", "x.bin", "y.bin"}));
    CHECK(list(fs, "game:dir/sub/") == std::vector<std::string>({"z.bin"}));
    Names names;
    CHECK_EQ(fs.list("game:missing", &Names::add, &names), SL_ERROR_NOT_FOUND);
    CHECK_EQ(fs.list("game:di", &Names::add, &names), SL_ERROR_NOT_FOUND);
    CHECK_EQ(fs.list("game:DIR", &Names::add, &names), SL_ERROR_NOT_FOUND);

    sl_file_info info{};
    REQUIRE_EQ(fs.stat("game:dir/x.bin", &info), SL_OK);
    CHECK_EQ(info.size, uint64_t{big_size});
    CHECK_EQ(info.is_directory, 0);
    REQUIRE_EQ(fs.stat("game:dir/sub", &info), SL_OK);
    CHECK_EQ(info.is_directory, 1);
    REQUIRE_EQ(fs.stat("game:", &info), SL_OK);
    CHECK_EQ(info.is_directory, 1);
    CHECK_EQ(fs.stat("game:dir/x", &info), SL_ERROR_NOT_FOUND);
    CHECK_EQ(fs.stat("game:a.bin/inner", &info), SL_ERROR_NOT_FOUND);

    // Opening a directory is what it is on a host directory.
    sl_file file{};
    CHECK_EQ(fs.open("game:dir", 0, &file), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.open("game:dir/missing.bin", 0, &file), SL_ERROR_NOT_FOUND);
    fs.stop();
}

TEST_CASE("a case-insensitive package mount finds an entry under folding") {
    TempDir tmp("case");
    make_package(tmp);
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    REQUIRE_EQ(mount_package(fs, tmp / "good.slpack", SL_MOUNT_CASE_INSENSITIVE), SL_OK);
    CHECK(read_all(fs, "game:DIR/X.BIN") == pattern(big_size, 4));
    CHECK(read_all(fs, "game:diq") == pattern(3, 1));
    CHECK(read_all(fs, "game:Dir/Sub/Z.bin") == pattern(64, 6));
    sl_file_info info{};
    REQUIRE_EQ(fs.stat("game:DiR/sUb", &info), SL_OK);
    CHECK_EQ(info.is_directory, 1);
    CHECK(list(fs, "game:DIR") == std::vector<std::string>({"sub", "x.bin", "y.bin"}));
    CHECK_EQ(read_all(fs, "game:dir/missing.bin"), "<missing>");
    fs.stop();

    FileSystem exact;
    REQUIRE_EQ(exact.start(&desc), SL_OK);
    REQUIRE_EQ(mount_package(exact, tmp / "good.slpack"), SL_OK);
    CHECK_EQ(read_all(exact, "game:DIR/X.BIN"), "<missing>");
    CHECK_EQ(read_all(exact, "game:diq"), "<missing>");
    exact.stop();
}

TEST_CASE("layered with a host directory, the newer layer wins") {
    TempDir tmp("layers");
    make_package(tmp);
    write_host_file(tmp / "host/a.bin", "host a");
    write_host_file(tmp / "host/extra.txt", "extra");
    const sl_fs_desc desc = local_desc();

    FileSystem over;
    REQUIRE_EQ(over.start(&desc), SL_OK);
    sl_mount host{};
    const std::string host_dir = tmp / "host";
    const sl_mount_desc host_desc{
        .name = "game", .host_path = host_dir.c_str(), .flags = 0, .importer = nullptr, .importer_version = 0};
    REQUIRE_EQ(over.mount(&host_desc, &host), SL_OK);
    REQUIRE_EQ(mount_package(over, tmp / "good.slpack"), SL_OK);
    CHECK(read_all(over, "game:a.bin") == pattern(40, 2));
    CHECK_EQ(read_all(over, "game:extra.txt"), "extra");
    CHECK(list(over, "game:") == std::vector<std::string>({"DIQ", "a.bin", "b.bin", "dip", "dir", "extra.txt"}));
    over.stop();

    FileSystem under;
    REQUIRE_EQ(under.start(&desc), SL_OK);
    REQUIRE_EQ(mount_package(under, tmp / "good.slpack"), SL_OK);
    REQUIRE_EQ(under.mount(&host_desc, &host), SL_OK);
    CHECK_EQ(read_all(under, "game:a.bin"), "host a");
    CHECK(read_all(under, "game:b.bin") == pattern(33, 3));
    under.stop();
}

namespace {

struct LeftPath {
    const char* path;
    sl_import_left kind;
    const char* reason;
};

// A package of one entry, "a.bin", that records `left`.
void make_left_package(const TempDir& tmp, const char* name, const std::vector<LeftPath>& left) {
    const std::string image = tmp / "disc.iso";
    std::vector<unsigned char> disc = disc_image::make_image();
    write_host_file(image, std::string(disc.begin(), disc.end()));
    const std::string output = tmp / name;
    const std::string cache = tmp / "cache";
    const sl_import_desc desc{image.c_str(), output.c_str(), cache.c_str(), importer, importer_version};
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    const sl_import_entry entry{"a.bin", nullptr, 0, "a", 1, convert, &a_bin};
    CHECK_EQ(sl_import_add(imp, &entry), SL_OK);
    for (const LeftPath& l : left)
        CHECK_EQ(sl_import_leave(imp, l.path, l.kind, l.reason), SL_OK);
    REQUIRE_EQ(sl_import_finish(imp, nullptr), SL_OK);
}

} // namespace

TEST_CASE("a package mount tells why its importer left a path out, the newest layer's reason first") {
    TempDir tmp("left");
    const std::string longest(SL_IMPORT_REASON_SIZE - 1, 'r');
    make_left_package(tmp, "old.slpack",
                      {{"files/Scene/Map.rel", SL_IMPORT_LEFT_PENDING, "step 16: the scene's models"},
                       {"files/movie.rel", SL_IMPORT_LEFT_UNUSED, "the port plays no movies"},
                       {"Zeta.bin", SL_IMPORT_LEFT_PENDING, longest.c_str()},
                       {"files/shop.rel", SL_IMPORT_LEFT_DEFERRED, "step 17: the shop's stock"},
                       {"alpha.bin", SL_IMPORT_LEFT_UNUSED, "a"}});
    make_left_package(tmp, "new.slpack", {{"files/scene/map.rel", SL_IMPORT_LEFT_UNUSED, "replaced"}});
    make_package(tmp);
    write_host_file(tmp / "host/files/extra.txt", "extra");
    FileSystem fs;
    sl_fs_left_info info{};
    CHECK_EQ(fs.left_out("game:Zeta.bin", &info), SL_ERROR_NOT_INITIALIZED);
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    CHECK_EQ(fs.left_out("game:Zeta.bin", &info), SL_ERROR_NOT_FOUND);

    // Found without regard to case on a mount that is not case-insensitive, by the normalized path.
    REQUIRE_EQ(mount_package(fs, tmp / "old.slpack"), SL_OK);
    REQUIRE_EQ(fs.left_out("game:files/Scene/Map.rel", &info), SL_OK);
    CHECK_EQ(info.pending, 1);
    CHECK_EQ(info.deferred, 0);
    CHECK_EQ(info.reason, "step 16: the scene's models");
    info = {};
    REQUIRE_EQ(fs.left_out("game:FILES\\scene/./x/../MAP.REL", &info), SL_OK);
    CHECK_EQ(info.pending, 1);
    CHECK_EQ(info.reason, "step 16: the scene's models");
    REQUIRE_EQ(fs.left_out("game:files/movie.rel", &info), SL_OK);
    CHECK_EQ(info.pending, 0);
    CHECK_EQ(info.deferred, 0);
    CHECK_EQ(info.reason, "the port plays no movies");
    REQUIRE_EQ(fs.left_out("game:files/SHOP.rel", &info), SL_OK);
    CHECK_EQ(info.pending, 1);
    CHECK_EQ(info.deferred, 1);
    CHECK_EQ(info.reason, "step 17: the shop's stock");
    REQUIRE_EQ(fs.left_out("game:zeta.BIN", &info), SL_OK);
    CHECK_EQ(info.pending, 1);
    CHECK(longest == info.reason);
    REQUIRE_EQ(fs.left_out("game:Alpha.bin", &info), SL_OK);
    CHECK_EQ(info.reason, "a");

    // An entry, a directory, the root, a path beside a recorded one and another mount's are not recorded.
    for (const char* path : {"game:a.bin", "game:files", "game:files/Scene", "game:", "game:files/Scene/Map.re",
                             "game:files/Scene/Map.rel2", "game:files/Scene/Map.rel/x", "other:Zeta.bin"})
        CHECK_EQ(fs.left_out(path, &info), SL_ERROR_NOT_FOUND);
    CHECK_EQ(fs.left_out("game:Zeta.bin", nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.left_out("Zeta.bin", &info), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(fs.left_out(nullptr, &info), SL_ERROR_INVALID_ARGUMENT);

    // A newer layer's record is the answer; a layer without one, package or host directory, leaves the older's.
    REQUIRE_EQ(mount_package(fs, tmp / "new.slpack"), SL_OK);
    sl_mount host{};
    const std::string host_dir = tmp / "host";
    const sl_mount_desc host_desc{
        .name = "game", .host_path = host_dir.c_str(), .flags = 0, .importer = nullptr, .importer_version = 0};
    REQUIRE_EQ(fs.mount(&host_desc, &host), SL_OK);
    REQUIRE_EQ(mount_package(fs, tmp / "good.slpack"), SL_OK);
    REQUIRE_EQ(fs.left_out("game:files/Scene/Map.rel", &info), SL_OK);
    CHECK_EQ(info.pending, 0);
    CHECK_EQ(info.reason, "replaced");
    REQUIRE_EQ(fs.left_out("game:files/movie.rel", &info), SL_OK);
    CHECK_EQ(info.reason, "the port plays no movies");
    CHECK_EQ(fs.left_out("game:files/extra.txt", &info), SL_ERROR_NOT_FOUND);
    fs.stop();

    // sl-package lists the records after the source and before the entries.
    const std::string listed = tmp / "listed.txt";
    const std::string command = std::string("\"") + SL_TEST_PACKAGE_TOOL + "\" list \"" + (tmp / "old.slpack") +
                                "\" --provenance > \"" + listed + "\"";
    REQUIRE_EQ(sonar::test::run_shell_command(command), 0);
    const std::string list_text = sonar::test::strip_cr(read_host_file(listed));
    const size_t left_at = list_text.find("source SLTE01 0 2\n"
                                          "left pending Zeta.bin: " +
                                          longest +
                                          "\n"
                                          "left unused alpha.bin: a\n"
                                          "left pending files/Scene/Map.rel: step 16: the scene's models\n"
                                          "left unused files/movie.rel: the port plays no movies\n"
                                          "left deferred files/shop.rel: step 17: the shop's stock\n");
    CHECK(left_at != std::string::npos);
    const size_t entry_at = list_text.find(" a.bin\n    recipe a 1\n");
    CHECK(entry_at != std::string::npos);
    CHECK(left_at < entry_at);

    // A host directory alone records nothing.
    FileSystem plain;
    REQUIRE_EQ(plain.start(&desc), SL_OK);
    REQUIRE_EQ(plain.mount(&host_desc, &host), SL_OK);
    CHECK_EQ(plain.left_out("game:files/movie.rel", &info), SL_ERROR_NOT_FOUND);
    plain.stop();
}

TEST_CASE("each damage is an I/O error and each mismatch a version mismatch, for the mount and sl-package") {
    TempDir tmp("damage");
    const std::string good = make_package(tmp);
    const Layout l = layout(good);
    REQUIRE_EQ(l.entries.size(), size_t{7});
    CHECK_EQ(l.entries[0].first.c_str(), "DIQ");
    CHECK_EQ(l.entries[3].first.c_str(), "dip");
    CHECK_EQ(l.entries[4].first.c_str(), "dir/sub/z.bin");
    CHECK_EQ(verify(tmp / "good.slpack"), 0);
    // The gap after a.bin's 40 bytes.
    const uint64_t gap = l.data_offset(good, 1) + l.data_size(good, 1);
    REQUIRE(gap % 32 != 0);
    // The gap between the provenance and the first data, when there is one, else the one after DIQ.
    const uint64_t first_gap = l.provenance_end % 32 ? l.provenance_end : l.data_offset(good, 0) + 3;

    const auto at_entry = [&](size_t entry, size_t field) { return l.entries[entry].second + field; };
    std::string longer = good + std::string(1, '\0');
    const std::vector<std::pair<const char*, std::string>> damaged = {
        {"a flipped header byte", flipped(good, 30)},
        {"a flipped header hash", flipped(good, 121)},
        {"a bad magic", rehash(flipped(good, 2))},
        {"a header flag", rehash(flipped(good, 12))},
        {"a header size", rehash(flipped(good, 10))},
        {"an entry size", rehash(flipped(good, 28))},
        {"the header's zero byte", rehash(flipped(good, 19))},
        {"the header's reserved field", rehash(flipped(good, 115))},
        {"a byte after the id's NUL", rehash(flipped(good, 80 + 12))},
        {"an id that is not well formed", rehash(flipped(good, 81))},
        {"a shorter file", good.substr(0, good.size() - 1)},
        {"a longer file", longer},
        {"a longer file, its size in the header", rehash([&] {
             std::string out = longer;
             sl_store_le64(reinterpret_cast<uint8_t*>(out.data()) + 32, out.size());
             return out;
         }())},
        {"a flipped entry table byte", flipped(good, at_entry(2, 25))},
        {"a flipped name byte", flipped(good, static_cast<size_t>(l.names_offset) + 1)},
        {"a flipped provenance byte", flipped(good, static_cast<size_t>(l.provenance_offset) + 3)},
        {"a flipped gap byte", flipped(good, static_cast<size_t>(gap))},
        {"a flipped first gap byte", flipped(good, static_cast<size_t>(first_gap))},
        {"names past the file", rehash([&] {
             std::string out = good;
             sl_store_le64(reinterpret_cast<uint8_t*>(out.data()) + 48, uint64_t{1} << 40);
             return out;
         }())},
        {"an entry's data past the file", rehash([&] {
             std::string out = good;
             sl_store_le64(reinterpret_cast<uint8_t*>(out.data()) + at_entry(6, 24), uint64_t{1} << 40);
             return out;
         }())},
        {"an entry's data out of place", rehash([&] {
             std::string out = good;
             auto* p = reinterpret_cast<uint8_t*>(out.data());
             sl_store_le64(p + at_entry(2, 16), sl_load_le64(p + at_entry(2, 16)) + 32);
             return out;
         }())},
        {"an entry flag", rehash(flipped(good, at_entry(1, 12)))},
        {"an entry's reserved field", rehash(flipped(good, at_entry(1, 44)))},
        {"entries out of order", renamed(good, l, 1, "c.bin")},
        {"entries equal under folding", renamed(good, l, 0, "DIP")},
        {"a path not normalized", renamed(good, l, 6, "dir/y//in")},
        {"an entry under another entry's path", renamed(good, l, 3, "dir")},
        {"an entry under another entry's path, folded", renamed(good, l, 0, "DIR")},
    };
    const std::vector<std::pair<const char*, std::string>> newer = {
        {"a newer format version", rehash(flipped(good, 9))},
        {"a newer format version with damaged tables", rehash(flipped(flipped(good, at_entry(2, 25)), 9))},
        {"another pointer size", rehash(flipped(good, 16))},
        {"another long size", rehash(flipped(good, 17))},
        {"another byte order", rehash(flipped(good, 18))},
        {"another importer version", rehash(flipped(good, 20))},
        {"another importer id", rehash(flipped(good, 80))},
    };

    const sl_fs_desc desc = local_desc();
    FileSystem fs;
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    for (size_t i = 0; i < damaged.size() + newer.size(); ++i) {
        const bool is_damage = i < damaged.size();
        const auto& [what, bytes] = is_damage ? damaged[i] : newer[i - damaged.size()];
        const std::string path = tmp / "bad.slpack";
        write_host_file(path, bytes);
        const sl_result result = mount_package(fs, path);
        if (result != (is_damage ? SL_ERROR_IO : SL_ERROR_VERSION_MISMATCH)) {
            std::fprintf(stderr, "      mounting a package with %s: %s\n", what, sl_result_string(result));
            CHECK(false);
        }
        // sl-package has no importer to compare, so another one's package is good to it.
        const bool other_importer = std::strstr(what, "importer") != nullptr;
        if ((verify(path) == 0) != other_importer) {
            std::fprintf(stderr, "      sl-package verify of a package with %s\n", what);
            CHECK(false);
        }
    }

    // The mount's own importer and version.
    CHECK_EQ(mount_package(fs, tmp / "good.slpack", 0, "sl-other"), SL_ERROR_VERSION_MISMATCH);
    CHECK_EQ(mount_package(fs, tmp / "good.slpack", 0, importer, importer_version + 1), SL_ERROR_VERSION_MISMATCH);
    CHECK_EQ(mount_package(fs, tmp / "good.slpack", 0, importer, importer_version), SL_OK);
    fs.stop();
}

TEST_CASE("a flipped data byte fails that entry's open and no other") {
    TempDir tmp("data");
    const std::string good = make_package(tmp);
    const Layout l = layout(good);
    write_host_file(tmp / "bad.slpack", flipped(good, static_cast<size_t>(l.data_offset(good, 1)) + 5)); // a.bin
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    REQUIRE_EQ(mount_package(fs, tmp / "bad.slpack"), SL_OK);
    sl_file file{};
    CHECK_EQ(fs.open("game:a.bin", 0, &file), SL_ERROR_IO);
    CHECK_EQ(fs.open("game:a.bin", 0, &file), SL_ERROR_IO);
    CHECK(read_all(fs, "game:b.bin") == pattern(33, 3));
    CHECK(read_all(fs, "game:DIQ") == pattern(3, 1));
    CHECK(read_all(fs, "game:dir/x.bin") == pattern(big_size, 4));
    sl_file_info info{};
    CHECK_EQ(fs.stat("game:a.bin", &info), SL_OK);
    fs.stop();
    CHECK(verify(tmp / "bad.slpack") != 0);
}

TEST_CASE("a package mount refuses writes and bad descs") {
    TempDir tmp("writes");
    const std::string good = make_package(tmp);
    const std::string path = tmp / "good.slpack";
    FileSystem fs;
    const sl_fs_desc desc = local_desc();
    REQUIRE_EQ(fs.start(&desc), SL_OK);
    CHECK_EQ(mount_package(fs, path, SL_MOUNT_WRITABLE), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(mount_package(fs, path, SL_MOUNT_CREATE), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(mount_package(fs, path, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(mount_package(fs, path, 0, "Not-An-Id"), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(mount_package(fs, tmp / "missing.slpack"), SL_ERROR_NOT_FOUND);
    CHECK_EQ(mount_package(fs, tmp / "cache"), SL_ERROR_NOT_FOUND);
    sl_mount mount{};
    REQUIRE_EQ(mount_package(fs, path, 0, importer, importer_version, &mount), SL_OK);

    sl_file file{};
    CHECK_EQ(fs.open("game:a.bin", SL_FS_OPEN_WRITE, &file), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.open("game:new.bin", SL_FS_OPEN_WRITE, &file), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.write_atomic("game:a.bin", "x", 1), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.remove("game:a.bin"), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.create_directory("game:new"), SL_ERROR_UNSUPPORTED);
    PathBuf host;
    CHECK_EQ(fs.host_path("game:a.bin", host), SL_ERROR_UNSUPPORTED);
    REQUIRE_EQ(fs.open("game:a.bin", 0, &file), SL_OK);
    CHECK_EQ(fs.write(file, 0, "x", 1), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(fs.close(file), SL_OK);
    CHECK_EQ(fs.unmount(mount), SL_OK);
    fs.stop();
    CHECK(read_host_file(path) == good);
}

TEST_CASE("format v2 packed packages roundtrip, seek across LZ4 blocks, verify, extract and detect damage") {
    TempDir tmp("pack_v2");
    const std::string image = tmp / "disc.iso";
    std::vector<unsigned char> disc = disc_image::make_image();
    write_host_file(image, std::string(disc.begin(), disc.end()));
    const std::string raw_path = tmp / "raw.slpack";
    const std::string packed_path = tmp / "packed.slpack";
    const std::string cache = tmp / "cache";

    // Build a package with a highly compressible multi-block entry (200 KiB > 3 x 64 KiB blocks),
    // a small entry (< 256 B, stored raw), and an incompressible pseudo-random entry (stored raw).
    std::string compressible;
    compressible.reserve(200 * 1024);
    for (size_t i = 0; i < 200 * 1024; ++i)
        compressible.push_back(static_cast<char>((i % 37) + ((i / 4096) & 7)));
    std::string tiny = "small";
    std::string random_data(80 * 1024, '\0');
    uint32_t rng = 0x12345678u;
    for (char& c : random_data) {
        rng = rng * 1664525u + 1013904223u;
        c = static_cast<char>(rng >> 24);
    }

    auto write_str = [](void* user, const void* const*, const size_t*, sl_import_output* out) -> sl_result {
        const auto* s = static_cast<const std::string*>(user);
        return sl_import_write(out, s->data(), s->size());
    };

    const sl_import_desc idesc{image.c_str(), raw_path.c_str(), cache.c_str(), importer, importer_version};
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&idesc, &imp), SL_OK);
    const sl_import_entry entries[] = {
        {"big.bin", nullptr, 0, "big", 1, write_str, &compressible},
        {"tiny.bin", nullptr, 0, "tiny", 1, write_str, &tiny},
        {"rand.bin", nullptr, 0, "rand", 1, write_str, &random_data},
    };
    for (const sl_import_entry& e : entries)
        REQUIRE_EQ(sl_import_add(imp, &e), SL_OK);
    REQUIRE_EQ(sl_import_finish(imp, nullptr), SL_OK);

#if defined(_WIN32)
    const std::string pack_cmd =
        std::string("\"") + SL_TEST_PACKAGE_TOOL + "\" pack \"" + raw_path + "\" \"" + packed_path + "\" > NUL";
#else
    const std::string pack_cmd =
        std::string("\"") + SL_TEST_PACKAGE_TOOL + "\" pack \"" + raw_path + "\" \"" + packed_path + "\" > /dev/null";
#endif
    REQUIRE_EQ(sonar::test::run_shell_command(pack_cmd), 0);
    CHECK_EQ(verify(packed_path), 0);

    const std::string raw_bytes = read_host_file(raw_path);
    const std::string packed_bytes = read_host_file(packed_path);
    CHECK(packed_bytes.size() < raw_bytes.size());
    CHECK_EQ(sl_load_le16(reinterpret_cast<const uint8_t*>(packed_bytes.data()) + 8), uint16_t{2});

    // Mount the v2 package and verify full reads + cross-block random-access reads.
    FileSystem fs;
    const sl_fs_desc fdesc = local_desc();
    REQUIRE_EQ(fs.start(&fdesc), SL_OK);
    REQUIRE_EQ(mount_package(fs, packed_path), SL_OK);
    CHECK(read_all(fs, "game:big.bin") == compressible);
    CHECK(read_all(fs, "game:tiny.bin") == tiny);
    CHECK(read_all(fs, "game:rand.bin") == random_data);

    sl_file f{};
    REQUIRE_EQ(fs.open("game:big.bin", 0, &f), SL_OK);
    // Straddle the 64 KiB and 128 KiB block boundaries with unaligned offsets and sizes.
    const size_t offsets[] = {0, 65500, 65536, 131000, compressible.size() - 17};
    const size_t sizes[] = {100, 128, 70000, 1000, 17};
    for (size_t k = 0; k < 5; ++k) {
        std::string slice(sizes[k], '\0');
        size_t got = 0;
        REQUIRE_EQ(fs.read(f, offsets[k], slice.data(), slice.size(), &got), SL_OK);
        CHECK_EQ(got, sizes[k]);
        CHECK(slice == compressible.substr(offsets[k], sizes[k]));
    }
    CHECK_EQ(fs.close(f), SL_OK);
    fs.stop();

    // sl-package extract restores exact original bytes for compressed and uncompressed entries alike.
    const std::string extracted = tmp / "extracted";
    const std::string ext_cmd =
        std::string("\"") + SL_TEST_PACKAGE_TOOL + "\" extract \"" + packed_path + "\" \"" + extracted + "\"";
    REQUIRE_EQ(sonar::test::run_shell_command(ext_cmd), 0);
    CHECK(read_host_file(extracted + "/big.bin") == compressible);
    CHECK(read_host_file(extracted + "/tiny.bin") == tiny);
    CHECK(read_host_file(extracted + "/rand.bin") == random_data);

    // Flipping a byte inside the compressed entry payload fails open and verify with SL_ERROR_IO.
    const Layout pl = layout(packed_bytes);
    const std::string corrupt_path = tmp / "corrupt.slpack";
    write_host_file(corrupt_path, flipped(packed_bytes, static_cast<size_t>(pl.data_offset(packed_bytes, 0)) + 20));
    CHECK(verify(corrupt_path) != 0);
    REQUIRE_EQ(fs.start(&fdesc), SL_OK);
    REQUIRE_EQ(mount_package(fs, corrupt_path), SL_OK);
    sl_file bad{};
    CHECK_EQ(fs.open("game:big.bin", 0, &bad), SL_ERROR_IO);
    CHECK(read_all(fs, "game:tiny.bin") == tiny);
    fs.stop();
}

TEST_CASE("fs: lz4_decompress_prefix decodes leading bytes from truncated compressed stream") {
    std::vector<uint8_t> raw(16384u, 0u);
    for (size_t i = 0; i < 64u; ++i)
        raw[i] = static_cast<uint8_t>((i * 13u + 7u) & 0xFFu);
    for (size_t i = 64u; i < raw.size(); ++i)
        raw[i] = raw[i % 48u];

    std::vector<uint8_t> comp(package::lz4_compress_bound(raw.size()));
    const size_t csize = package::lz4_compress_block(raw.data(), raw.size(), comp.data(), comp.size());
    REQUIRE(csize > 0u);
    REQUIRE(csize < raw.size());

    uint8_t prefix[64] = {};
    const size_t chunk = std::min<size_t>(csize, 512u);
    const size_t got = package::lz4_decompress_prefix(comp.data(), chunk, prefix, sizeof prefix);
    CHECK_EQ(got, sizeof prefix);
    CHECK(std::memcmp(prefix, raw.data(), sizeof prefix) == 0);
}
