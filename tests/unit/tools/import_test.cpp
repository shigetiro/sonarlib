// SPDX-License-Identifier: GPL-3.0-or-later
// sonar::import: packages from a synthetic disc, as an image (disc_image.hpp) and as sl-disc's extracted directory;
// reuse, determinism, refusals and provenance; the source's listing, reads and checks; copies.
#include <sonar/import.h>

#include "fs/host_io.hpp"
#include "fs/package_format.hpp"

#include <sonar/base/sha1.h>

#include "disc_image.hpp"
#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

using sonar::test::host_exists;
using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;

extern "C" int sl_test_import_c(const char* source, const char* output, const char* cache);

namespace {

namespace package = sonar::fs::package;

constexpr const char* importer = "sl-test";
constexpr uint32_t importer_version = 3;

// The synthetic disc's bytes, with its files filled: opening.bnr 0x80 + i, Data/Forest.ARC i, last.bin 0xf0 + i.
std::vector<unsigned char> disc_bytes(const std::vector<disc_image::Entry>& entries = disc_image::standard_entries) {
    std::vector<unsigned char> image = disc_image::make_image(entries);
    for (size_t i = 0; i < 0x20; ++i)
        image[0x5000 + i] = static_cast<unsigned char>(0x80 + i);
    for (size_t i = 0; i < 0x10; ++i)
        image[0x5200 + i] = static_cast<unsigned char>(0xf0 + i);
    return image;
}

std::string as_string(const std::vector<unsigned char>& bytes, size_t at = 0, size_t size = std::string::npos) {
    const size_t end = size == std::string::npos ? bytes.size() : at + size;
    return std::string(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                       bytes.begin() + static_cast<std::ptrdiff_t>(end));
}

// A system area of the synthetic image, by its name in sys/.
struct Area {
    const char* name;
    size_t offset, size;
};

std::vector<Area> system_areas(const std::vector<unsigned char>& bytes) {
    const size_t fst_size =
        (size_t{bytes[0x428]} << 24) | (size_t{bytes[0x429]} << 16) | (size_t{bytes[0x42a]} << 8) | bytes[0x42b];
    return {{"boot.bin", 0, 0x440},
            {"bi2.bin", 0x440, 0x2000},
            {"apploader.img", 0x2440, 0x140},
            {"main.dol", 0x3000, 0x380},
            {"fst.bin", disc_image::fst_at, fst_size}};
}

// Writes the disc as an image at `image` and as sl-disc's extracted layout under `directory`: the system areas in
// sys/ and the table's files under files/.
void write_disc(const std::vector<unsigned char>& bytes, const std::string& image, const std::string& directory,
                const std::vector<disc_image::Entry>& entries = disc_image::standard_entries) {
    write_host_file(image, as_string(bytes));
    for (const Area& area : system_areas(bytes))
        write_host_file(directory + "/sys/" + area.name, as_string(bytes, area.offset, area.size));
    // The directories the table has open at an entry, each with the index after its last.
    std::vector<std::pair<std::string, uint32_t>> open = {{directory + "/files", entries[0].b}};
    std::filesystem::create_directories(open.back().first);
    for (uint32_t i = 1; i < entries.size(); ++i) {
        while (i >= open.back().second)
            open.pop_back();
        const std::string path = open.back().first + "/" + entries[i].name;
        if (entries[i].kind == 1) {
            std::filesystem::create_directories(path);
            open.emplace_back(path, entries[i].b);
        } else {
            write_host_file(path, as_string(bytes, entries[i].a, entries[i].b));
        }
    }
}

// Each source kind the tests import from.
struct Sources {
    std::string image;
    std::string directory;
};

Sources make_sources(const TempDir& tmp) {
    Sources sources{tmp / "disc.iso", tmp / "extracted"};
    write_disc(disc_bytes(), sources.image, sources.directory);
    return sources;
}

// Counts each convert's runs, by entry path.
std::map<std::string, int> runs;

// A convert's user data: the entry it converts and its input count.
struct Convert {
    const char* path;
    uint32_t inputs;
};

Convert forest_convert{"stage/forest.bin", 1};
Convert banner_convert{"banner.bin", 1};
Convert both_convert{"stage/both.bin", 2};
Convert empty_convert{"empty.bin", 1};
Convert notes_convert{"notes.txt", 0};

// The inputs, one after the other.
sl_result copy(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    const auto* convert = static_cast<const Convert*>(user);
    ++runs[convert->path];
    for (uint32_t i = 0; i < convert->inputs; ++i) {
        const sl_result result = sl_import_write(out, inputs[i], sizes[i]);
        if (result != SL_OK)
            return result;
    }
    return SL_OK;
}

// The inputs, each reversed.
sl_result reverse(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    const auto* convert = static_cast<const Convert*>(user);
    ++runs[convert->path];
    for (uint32_t i = 0; i < convert->inputs; ++i) {
        const auto* bytes = static_cast<const unsigned char*>(inputs[i]);
        std::vector<unsigned char> reversed(bytes, bytes + sizes[i]);
        std::reverse(reversed.begin(), reversed.end());
        const sl_result result = sl_import_write(out, reversed.data(), reversed.size());
        if (result != SL_OK)
            return result;
    }
    return SL_OK;
}

// "hello", in two writes.
sl_result text(void* user, const void* const*, const size_t*, sl_import_output* out) {
    ++runs[static_cast<const Convert*>(user)->path];
    const sl_result result = sl_import_write(out, "hel", 3);
    return result != SL_OK ? result : sl_import_write(out, "lo", 2);
}

// Writes, then fails.
sl_result fail(void* user, const void* const*, const size_t*, sl_import_output* out) {
    ++runs[static_cast<const Convert*>(user)->path];
    (void)sl_import_write(out, "partial", 7);
    return SL_ERROR_IO;
}

const sl_import_input forest_input[] = {{"Data/Forest.ARC", 0x10, 0x20}};
const sl_import_input banner_input[] = {{"opening.bnr", 0, 0}};
const sl_import_input both_inputs[] = {{"data/FOREST.arc", 0, 4}, {"./Data/../LAST.BIN", 0, 0}};
const sl_import_input empty_input[] = {{"Data/empty.bin", 0, 0}};

// The test's entries: paths, inputs and converts. `copy_version` is the "copy" recipe's version.
std::vector<sl_import_entry> standard_entries(uint32_t copy_version = 1) {
    return {
        {"stage/forest.bin", forest_input, 1, "copy", copy_version, copy, &forest_convert},
        {"banner.bin", banner_input, 1, "copy", copy_version, copy, &banner_convert},
        {"stage//./both.bin", both_inputs, 2, "reverse", 1, reverse, &both_convert},
        {"empty.bin", empty_input, 1, "copy", copy_version, copy, &empty_convert},
        {"notes.txt", nullptr, 0, "text", 1, text, &notes_convert},
    };
}

// The desc points into the strings, which must outlive it.
sl_import_desc desc_for(const std::string& source, const std::string& output, const std::string& cache) {
    sl_import_desc desc{};
    desc.source = source.c_str();
    desc.output = output.c_str();
    desc.cache = cache.c_str();
    desc.importer = importer;
    desc.importer_version = importer_version;
    return desc;
}

// Imports `entries` from `source`, every add expected to pass.
sl_import_stats import(const std::string& source, const std::string& output, const std::string& cache,
                       const std::vector<sl_import_entry>& entries) {
    const sl_import_desc desc = desc_for(source, output, cache);
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    for (const sl_import_entry& entry : entries)
        CHECK_EQ(sl_import_add(imp, &entry), SL_OK);
    sl_import_stats stats{};
    REQUIRE_EQ(sl_import_finish(imp, &stats), SL_OK);
    return stats;
}

struct Package {
    package::Index index;
    std::map<std::string, std::string> entries;
    std::string provenance;
};

// Reads a package as the mount checks it, every entry's data included.
Package read_package(const std::string& path) {
    Package out;
    sonar::fs::HostFile file;
    REQUIRE_EQ(file.open_read(path.c_str()), SL_OK);
    REQUIRE_EQ(package::read_index(file, importer, importer_version, out.index), SL_OK);
    for (const package::Index::File& entry : out.index.files) {
        CHECK_EQ(package::check_data(file, entry), SL_OK);
        std::string data(static_cast<size_t>(entry.data_size), '\0');
        size_t read = 0;
        CHECK_EQ(file.read_at(entry.data_offset, data.data(), data.size(), &read), SL_OK);
        out.entries[std::string(entry.path, entry.path_size)] = data;
    }
    out.provenance.assign(out.index.provenance, static_cast<size_t>(out.index.header.provenance_size));
    return out;
}

// What the converts write.
std::map<std::string, std::string> expected_entries(const std::vector<unsigned char>& disc) {
    std::string both = as_string(disc, 0x5100, 4);
    std::reverse(both.begin(), both.end());
    std::string last = as_string(disc, 0x5200, 0x10);
    std::reverse(last.begin(), last.end());
    return {
        {"banner.bin", as_string(disc, 0x5000, 0x20)},
        {"empty.bin", ""},
        {"notes.txt", "hello"},
        {"stage/both.bin", both + last},
        {"stage/forest.bin", as_string(disc, 0x5110, 0x20)},
    };
}

size_t count_files(const std::string& directory) {
    size_t count = 0;
    for (const auto& item : std::filesystem::directory_iterator(directory)) {
        (void)item;
        ++count;
    }
    return count;
}

} // namespace

TEST_CASE("an import gives a package of the converts' bytes, the same from an image and a directory") {
    TempDir tmp("import");
    const Sources sources = make_sources(tmp);
    runs.clear();
    const sl_import_stats stats = import(sources.image, tmp / "out/image.slpack", tmp / "cache", standard_entries());
    CHECK_EQ(stats.entries, 5u);
    CHECK_EQ(stats.converted, 5u);
    CHECK_EQ(stats.reused, 0u);
    const std::string bytes = read_host_file(tmp / "out/image.slpack");
    CHECK_EQ(stats.package_size, static_cast<uint64_t>(bytes.size()));
    CHECK(!host_exists(tmp / "out/image.slpack.tmp"));
    for (const auto& [path, count] : runs)
        CHECK_EQ(count, 1);

    const Package image = read_package(tmp / "out/image.slpack");
    CHECK(image.entries == expected_entries(disc_bytes()));
    CHECK_EQ(image.index.header.importer, importer);
    CHECK_EQ(image.index.header.importer_version, importer_version);
    CHECK_EQ(image.index.header.pointer_size, uint8_t{sizeof(void*)});

    // The extracted directory is the same disc: the same package, from a fresh cache and from the image's.
    import(sources.directory, tmp / "out/directory.slpack", tmp / "cache2", standard_entries());
    CHECK(read_host_file(tmp / "out/directory.slpack") == bytes);
    const sl_import_stats reused =
        import(sources.directory, tmp / "out/reused.slpack", tmp / "cache", standard_entries());
    CHECK_EQ(reused.converted, 0u);
    CHECK(read_host_file(tmp / "out/reused.slpack") == bytes);

    // An import with no entries writes a package with none.
    import(sources.image, tmp / "out/none.slpack", tmp / "cache", {});
    CHECK(read_package(tmp / "out/none.slpack").entries.empty());
}

TEST_CASE("a second run reuses every entry and writes the same bytes") {
    TempDir tmp("reuse");
    const Sources sources = make_sources(tmp);
    for (const std::string& source : {sources.image, sources.directory}) {
        std::filesystem::remove_all(tmp.path() / "cache");
        import(source, tmp / "first.slpack", tmp / "cache", standard_entries());
        runs.clear();
        const sl_import_stats stats = import(source, tmp / "second.slpack", tmp / "cache", standard_entries());
        CHECK_EQ(stats.entries, 5u);
        CHECK_EQ(stats.converted, 0u);
        CHECK_EQ(stats.reused, 5u);
        CHECK(runs.empty());
        CHECK(read_host_file(tmp / "second.slpack") == read_host_file(tmp / "first.slpack"));
    }
}

TEST_CASE("a changed input byte converts only the entries that read it") {
    TempDir tmp("changed");
    const Sources sources = make_sources(tmp);
    for (const bool image : {true, false}) {
        const std::string source = image ? sources.image : sources.directory;
        // Changes Data/Forest.ARC's byte at `at` on both forms of the disc.
        const auto change = [&](size_t at) {
            std::vector<unsigned char> disc;
            const std::string old = read_host_file(sources.image);
            disc.assign(old.begin(), old.end());
            disc[0x5100 + at] ^= 0x5a;
            write_disc(disc, sources.image, sources.directory);
            return disc;
        };
        std::filesystem::remove_all(tmp.path() / "cache");
        write_disc(disc_bytes(), sources.image, sources.directory);
        import(source, tmp / "a.slpack", tmp / "cache", standard_entries());

        // Byte 0x15 is in stage/forest.bin's range only.
        std::vector<unsigned char> disc = change(0x15);
        runs.clear();
        sl_import_stats stats = import(source, tmp / "b.slpack", tmp / "cache", standard_entries());
        CHECK_EQ(stats.converted, 1u);
        CHECK_EQ(stats.reused, 4u);
        CHECK_EQ(runs.size(), size_t{1});
        CHECK_EQ(runs["stage/forest.bin"], 1);
        CHECK(read_package(tmp / "b.slpack").entries == expected_entries(disc));

        // Byte 2 is in stage/both.bin's range only.
        disc = change(2);
        runs.clear();
        stats = import(source, tmp / "c.slpack", tmp / "cache", standard_entries());
        CHECK_EQ(stats.converted, 1u);
        CHECK_EQ(runs["stage/both.bin"], 1);
        CHECK(read_package(tmp / "c.slpack").entries == expected_entries(disc));

        // Byte 8 is in no entry's range.
        change(8);
        stats = import(source, tmp / "d.slpack", tmp / "cache", standard_entries());
        CHECK_EQ(stats.converted, 0u);
        CHECK(read_host_file(tmp / "d.slpack") == read_host_file(tmp / "c.slpack"));
    }
}

TEST_CASE("a new recipe version converts only its entries") {
    TempDir tmp("recipe");
    const Sources sources = make_sources(tmp);
    import(sources.image, tmp / "a.slpack", tmp / "cache", standard_entries(1));
    runs.clear();
    const sl_import_stats stats = import(sources.image, tmp / "b.slpack", tmp / "cache", standard_entries(2));
    CHECK_EQ(stats.converted, 3u);
    CHECK_EQ(stats.reused, 2u);
    CHECK_EQ(runs.count("stage/both.bin"), size_t{0});
    CHECK_EQ(runs.count("notes.txt"), size_t{0});
    const Package b = read_package(tmp / "b.slpack");
    CHECK(b.entries == expected_entries(disc_bytes()));
    CHECK(b.provenance.find("entry\tbanner.bin\tcopy\t2\n") != std::string::npos);
}

TEST_CASE("a finished import removes the cache files no add of its used, and only those") {
    TempDir tmp("prune");
    const Sources sources = make_sources(tmp);
    const std::string cache = tmp / "cache";
    import(sources.image, tmp / "a.slpack", cache, standard_entries(1));
    REQUIRE_EQ(count_files(cache), size_t{5});
    // Not a cache file's name: kept.
    write_host_file(tmp / "cache/options", "kept");
    write_host_file(tmp / "cache/0123456789abcdef0123456789abcdef01234567.x", "kept");

    // An abort removes nothing; its adds' files stay with the earlier ones.
    const std::string output = tmp / "b.slpack"; // the desc keeps its characters, so it lives as long
    const sl_import_desc desc = desc_for(sources.image, output, cache);
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    for (const sl_import_entry& entry : standard_entries(2))
        CHECK_EQ(sl_import_add(imp, &entry), SL_OK);
    sl_import_abort(imp);
    CHECK_EQ(count_files(cache), size_t{10});

    // A finished import of version 2 keeps its five and the two that are no cache file's.
    const sl_import_stats stats = import(sources.image, tmp / "b.slpack", cache, standard_entries(2));
    CHECK_EQ(stats.converted, 0u);
    CHECK_EQ(count_files(cache), size_t{7});
    CHECK_EQ(read_host_file(tmp / "cache/options"), "kept");
    runs.clear();
    const sl_import_stats again = import(sources.image, tmp / "c.slpack", cache, standard_entries(2));
    CHECK_EQ(again.converted, 0u);
    CHECK(runs.empty());
    CHECK(read_host_file(tmp / "c.slpack") == read_host_file(tmp / "b.slpack"));
    // Version 1's were removed: they are converted again.
    const sl_import_stats first = import(sources.image, tmp / "d.slpack", cache, standard_entries(1));
    CHECK_EQ(first.converted, 3u);
    CHECK(read_host_file(tmp / "d.slpack") == read_host_file(tmp / "a.slpack"));
}

TEST_CASE("entries added in another order give the same bytes") {
    TempDir tmp("order");
    const Sources sources = make_sources(tmp);
    std::vector<sl_import_entry> entries = standard_entries();
    import(sources.image, tmp / "a.slpack", tmp / "cache_a", entries);
    std::reverse(entries.begin(), entries.end());
    import(sources.image, tmp / "b.slpack", tmp / "cache_b", entries);
    std::rotate(entries.begin(), entries.begin() + 2, entries.end());
    import(sources.image, tmp / "c.slpack", tmp / "cache_a", entries);
    const std::string a = read_host_file(tmp / "a.slpack");
    CHECK(!a.empty());
    CHECK(read_host_file(tmp / "b.slpack") == a);
    CHECK(read_host_file(tmp / "c.slpack") == a);
}

TEST_CASE("a failed convert, or an abort, leaves an existing output unchanged") {
    TempDir tmp("failed");
    const Sources sources = make_sources(tmp);
    const std::string output = tmp / "out.slpack";
    const std::string cache = tmp / "cache";
    import(sources.image, output, cache, standard_entries());
    const std::string before = read_host_file(output);

    const sl_import_desc desc = desc_for(sources.image, output, cache);
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    const std::vector<sl_import_entry> entries = standard_entries(4);
    CHECK_EQ(sl_import_add(imp, &entries[0]), SL_OK);
    Convert failing_convert{"fails.bin", 1};
    const sl_import_entry failing{"fails.bin", forest_input, 1, "fail", 1, fail, &failing_convert};
    CHECK_EQ(sl_import_add(imp, &failing), SL_ERROR_IO);
    CHECK_EQ(sl_import_add(imp, &entries[1]), SL_OK);
    CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_IO);
    CHECK(read_host_file(tmp / "out.slpack") == before);
    CHECK(!host_exists(tmp / "out.slpack.tmp"));

    // An abort writes nothing, and creates no output directory.
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    CHECK_EQ(sl_import_add(imp, &entries[0]), SL_OK);
    sl_import_abort(imp);
    CHECK(read_host_file(tmp / "out.slpack") == before);
    const std::string new_output = tmp / "new/out.slpack";
    const sl_import_desc fresh = desc_for(sources.image, new_output, cache);
    REQUIRE_EQ(sl_import_begin(&fresh, &imp), SL_OK);
    sl_import_abort(imp);
    CHECK(!host_exists(tmp / "new"));
    sl_import_abort(nullptr);
}

TEST_CASE("each refusal returns its result and fails the finish") {
    TempDir tmp("refusals");
    const Sources sources = make_sources(tmp);
    const std::string output = tmp / "out.slpack";
    const std::string cache = tmp / "cache";

    // Begin.
    sl_import* imp = nullptr;
    CHECK_EQ(sl_import_begin(nullptr, &imp), SL_ERROR_INVALID_ARGUMENT);
    sl_import_desc desc = desc_for(sources.image, output, cache);
    CHECK_EQ(sl_import_begin(&desc, nullptr), SL_ERROR_INVALID_ARGUMENT);
    for (const char* id : {"", "Upper", "has space", "abcdefghijklmnopqrstuvwxyz012345"}) {
        desc.importer = id;
        CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_INVALID_ARGUMENT);
    }
    desc.importer = nullptr;
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_INVALID_ARGUMENT);
    desc = desc_for(sources.image, output, cache);
    desc.source = nullptr;
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_INVALID_ARGUMENT);
    desc = desc_for(sources.image, output, cache);
    desc.output = "";
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_INVALID_ARGUMENT);
    desc = desc_for(sources.image, output, cache);
    desc.cache = nullptr;
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_INVALID_ARGUMENT);
    const std::string missing = tmp / "missing.iso";
    desc = desc_for(missing, output, cache);
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_NOT_FOUND);
    write_host_file(tmp / "junk.iso", std::string(0x6000, 'j'));
    const std::string junk = tmp / "junk.iso";
    desc = desc_for(junk, output, cache);
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_IO);
    std::filesystem::create_directories(tmp.path() / "no_boot/files");
    const std::string no_boot = tmp / "no_boot";
    desc = desc_for(no_boot, output, cache);
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_IO);
    write_host_file(tmp / "bad_boot/sys/boot.bin", std::string(0x440, 'b'));
    const std::string bad_boot = tmp / "bad_boot";
    desc = desc_for(bad_boot, output, cache);
    CHECK_EQ(sl_import_begin(&desc, &imp), SL_ERROR_IO);
    CHECK(!host_exists(cache));
    CHECK(imp == nullptr);

    // Add, on both forms of a disc with a control byte in a file name.
    std::vector<disc_image::Entry> control_entries = disc_image::standard_entries;
    control_entries[5].name = "last\x01.bin";
    const std::vector<unsigned char> control_disc = disc_bytes(control_entries);
    write_host_file(tmp / "control.iso", as_string(control_disc));
    std::vector<std::string> control_sources = {tmp / "control.iso"};
    write_host_file(tmp / "control/files/Data/Forest.ARC", as_string(control_disc, 0x5100, 0x40));
    write_host_file(tmp / "control/sys/boot.bin", as_string(control_disc, 0, 0x440));
    {
        // The extracted form too, where the host can name such a file.
        std::ofstream file(tmp / "control/files/last\x01.bin", std::ios::binary);
        file << as_string(control_disc, 0x5200, 0x10);
        if (file.good())
            control_sources.push_back(tmp / "control");
    }
    for (const std::string& source : control_sources) {
        desc = desc_for(source, output, cache);
        REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
        const std::vector<sl_import_entry> entries = standard_entries();
        CHECK_EQ(sl_import_add(imp, &entries[0]), SL_OK); // stage/forest.bin
        const auto add = [&](const char* path, const sl_import_input* inputs, uint32_t count,
                             const char* recipe = "copy", sl_import_convert_fn convert = copy) {
            Convert user{"refused", count};
            const sl_import_entry entry{path, inputs, count, recipe, 1, convert, &user};
            return sl_import_add(imp, &entry);
        };
        // The path: fs refuses it, it is equal under folding to an earlier path or its directory, or an earlier path
        // is its directory.
        for (const char* path : {"", "/", "../up.bin", "a:b.bin", "con\x01trol.bin"})
            CHECK_EQ(add(path, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add(nullptr, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("Stage/Forest.BIN", nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("STAGE", nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("stage/forest.bin/inner.bin", nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("Stage/FOREST.bin/inner.bin", nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        // The recipe and the convert.
        CHECK_EQ(add("a.bin", nullptr, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("a.bin", nullptr, 0, ""), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("a.bin", nullptr, 0, "Copy"), SL_ERROR_INVALID_ARGUMENT);
        const std::string long_recipe(64, 'r');
        CHECK_EQ(add("a.bin", nullptr, 0, long_recipe.c_str()), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("a.bin", nullptr, 0, std::string(63, 'r').c_str()), SL_OK);
        CHECK_EQ(add("b.bin", nullptr, 0, "copy", nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(add("b.bin", nullptr, 1), SL_ERROR_INVALID_ARGUMENT);
        // The inputs: a range past the file's end, a missing file, a directory, a control byte as found.
        const sl_import_input past_end[] = {{"Data/Forest.ARC", 0x30, 0x11}};
        CHECK_EQ(add("b.bin", past_end, 1), SL_ERROR_INVALID_ARGUMENT);
        const sl_import_input past_end_offset[] = {{"Data/Forest.ARC", 0x41, 0}};
        CHECK_EQ(add("b.bin", past_end_offset, 1), SL_ERROR_INVALID_ARGUMENT);
        const sl_import_input to_end[] = {{"Data/Forest.ARC", 0x40, 0}};
        CHECK_EQ(add("b.bin", to_end, 1), SL_OK);
        const sl_import_input missing_input[] = {{"Data/missing.bin", 0, 0}};
        CHECK_EQ(add("c.bin", missing_input, 1), SL_ERROR_NOT_FOUND);
        const sl_import_input directory_input[] = {{"Data", 0, 0}};
        CHECK_EQ(add("c.bin", directory_input, 1), SL_ERROR_NOT_FOUND);
        const sl_import_input control_input[] = {{"LAST\x01.BIN", 0, 0}};
        CHECK_EQ(add("c.bin", control_input, 1), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_add_copy(imp, "c.bin", control_input), SL_ERROR_INVALID_ARGUMENT);
        // The first failure is finish's, and nothing is written.
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK(!host_exists(output));
        CHECK(!host_exists(output + ".tmp"));
    }

    // A failure past the refusals: a missing input first.
    desc = desc_for(sources.image, output, cache);
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    const sl_import_input missing_input[] = {{"nope.bin", 0, 0}};
    Convert user{"x.bin", 1};
    const sl_import_entry entry{"x.bin", missing_input, 1, "copy", 1, copy, &user};
    CHECK_EQ(sl_import_add(imp, &entry), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_import_add(imp, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_NOT_FOUND);
    CHECK(!host_exists(output));
    CHECK_EQ(sl_import_add(nullptr, &entry), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_import_finish(nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("a damaged cache file is converted again") {
    TempDir tmp("damaged");
    const Sources sources = make_sources(tmp);
    import(sources.image, tmp / "a.slpack", tmp / "cache", standard_entries());
    const std::string good = read_host_file(tmp / "a.slpack");
    REQUIRE_EQ(count_files(tmp / "cache"), size_t{5});

    std::vector<std::string> files;
    for (const auto& item : std::filesystem::directory_iterator(tmp.path() / "cache"))
        files.push_back(item.path().string());
    std::sort(files.begin(), files.end());
    // One with a flipped byte in its bytes or its hash, one cut short of its hash.
    std::string flipped = read_host_file(files[0]);
    flipped.back() = static_cast<char>(flipped.back() ^ 1);
    write_host_file(files[0], flipped);
    write_host_file(files[1], "1234");
    std::string hash = read_host_file(files[2]);
    hash[0] = static_cast<char>(hash[0] ^ 1);
    write_host_file(files[2], hash);

    runs.clear();
    const sl_import_stats stats = import(sources.image, tmp / "b.slpack", tmp / "cache", standard_entries());
    CHECK_EQ(stats.converted, 3u);
    CHECK_EQ(stats.reused, 2u);
    CHECK(read_host_file(tmp / "b.slpack") == good);
    // Replaced: a third run reuses every one.
    const sl_import_stats third = import(sources.image, tmp / "c.slpack", tmp / "cache", standard_entries());
    CHECK_EQ(third.converted, 0u);
    CHECK_EQ(count_files(tmp / "cache"), size_t{5});
}

TEST_CASE("the provenance names the source and each input's path, offset, size and SHA-1") {
    TempDir tmp("provenance");
    const Sources sources = make_sources(tmp);
    import(sources.directory, tmp / "a.slpack", tmp / "cache", standard_entries());
    const std::vector<unsigned char> disc = disc_bytes();
    const auto sha1 = [&](size_t at, size_t size) {
        unsigned char digest[SL_SHA1_SIZE];
        char hex[2 * SL_SHA1_SIZE + 1];
        sl_sha1(disc.data() + at, size, digest);
        sl_sha1_hex(digest, hex);
        return std::string(hex);
    };
    const std::string expected = "source\tSLTE01\t0\t2\n"
                                 "entry\tbanner.bin\tcopy\t1\n"
                                 "input\topening.bnr\t0\t32\t" +
                                 sha1(0x5000, 0x20) +
                                 "\n"
                                 "entry\tempty.bin\tcopy\t1\n"
                                 "input\tData/empty.bin\t0\t0\tda39a3ee5e6b4b0d3255bfef95601890afd80709\n"
                                 "entry\tnotes.txt\ttext\t1\n"
                                 "entry\tstage/both.bin\treverse\t1\n"
                                 "input\tData/Forest.ARC\t0\t4\t" +
                                 sha1(0x5100, 4) +
                                 "\n"
                                 "input\tlast.bin\t0\t16\t" +
                                 sha1(0x5200, 0x10) +
                                 "\n"
                                 "entry\tstage/forest.bin\tcopy\t1\n"
                                 "input\tData/Forest.ARC\t16\t32\t" +
                                 sha1(0x5110, 0x20) + "\n";
    CHECK_EQ(read_package(tmp / "a.slpack").provenance.c_str(), expected.c_str());
    import(sources.image, tmp / "b.slpack", tmp / "cache", standard_entries());
    CHECK_EQ(read_package(tmp / "b.slpack").provenance.c_str(), expected.c_str());
}

TEST_CASE("a path left out is recorded after the source in path order, whatever the order of the calls") {
    TempDir tmp("left");
    const Sources sources = make_sources(tmp);
    struct Left {
        const char* path;
        sl_import_left kind;
        const char* reason;
    };
    const std::string longest(SL_IMPORT_REASON_SIZE - 1, 'r');
    const std::vector<Left> left = {
        {"stage/later.bin", SL_IMPORT_LEFT_PENDING, "step 16: the scene's models"},
        {"Boot.dol", SL_IMPORT_LEFT_UNUSED, "the console's executable"},
        {"stage//./a.bin", SL_IMPORT_LEFT_PENDING, longest.c_str()},
        {"shop.bin", SL_IMPORT_LEFT_DEFERRED, "step 17: the shop's stock"},
    };
    const auto run = [&](const std::string& output, const std::string& cache, bool left_first) {
        const sl_import_desc desc = desc_for(sources.image, output, cache);
        sl_import* imp = nullptr;
        REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
        const std::vector<sl_import_entry> entries = standard_entries();
        if (left_first) {
            for (size_t i = left.size(); i-- > 0;)
                CHECK_EQ(sl_import_leave(imp, left[i].path, left[i].kind, left[i].reason), SL_OK);
        }
        for (const sl_import_entry& entry : entries)
            CHECK_EQ(sl_import_add(imp, &entry), SL_OK);
        if (!left_first) {
            for (const Left& l : left)
                CHECK_EQ(sl_import_leave(imp, l.path, l.kind, l.reason), SL_OK);
        }
        sl_import_stats stats{};
        REQUIRE_EQ(sl_import_finish(imp, &stats), SL_OK);
        CHECK_EQ(stats.entries, 5u);
    };
    run(tmp / "a.slpack", tmp / "cache_a", false);
    run(tmp / "b.slpack", tmp / "cache_b", true);
    const std::string a = read_host_file(tmp / "a.slpack");
    CHECK(read_host_file(tmp / "b.slpack") == a);

    const Package package = read_package(tmp / "a.slpack");
    const std::string expected = "source\tSLTE01\t0\t2\n"
                                 "left\tBoot.dol\tunused\tthe console's executable\n"
                                 "left\tshop.bin\tdeferred\tstep 17: the shop's stock\n"
                                 "left\tstage/a.bin\tpending\t" +
                                 longest +
                                 "\n"
                                 "left\tstage/later.bin\tpending\tstep 16: the scene's models\n"
                                 "entry\tbanner.bin\tcopy\t1\n";
    CHECK_EQ(package.provenance.substr(0, expected.size()).c_str(), expected.c_str());
    // The entries are what they are without the records.
    CHECK(package.entries == expected_entries(disc_bytes()));
    import(sources.image, tmp / "plain.slpack", tmp / "cache_a", standard_entries());
    CHECK(read_host_file(tmp / "plain.slpack") != a);
    CHECK(read_package(tmp / "plain.slpack").provenance.find("left\t") == std::string::npos);
}

TEST_CASE("a left path is claimed as an entry's is, and each refusal of one fails the finish") {
    TempDir tmp("left_refusals");
    const Sources sources = make_sources(tmp);
    const std::string output = tmp / "out.slpack";
    const std::string cache = tmp / "cache";
    const sl_import_desc desc = desc_for(sources.image, output, cache);
    const sl_import_entry forest = standard_entries()[0]; // stage/forest.bin
    const std::string too_long(SL_IMPORT_REASON_SIZE, 'r');
    CHECK_EQ(sl_import_leave(nullptr, "a.bin", SL_IMPORT_LEFT_UNUSED, "why"), SL_ERROR_INVALID_ARGUMENT);
    // A value that is no sl_import_left, as a C caller can pass.
    sl_import_left no_kind{};
    const int three = 3;
    std::memcpy(&no_kind, &three, sizeof no_kind);

    // Each call that is refused, after an entry at stage/forest.bin and a left path at Scene/Map.rel.
    const std::vector<std::function<sl_result(sl_import*)>> refused = {
        [](sl_import* imp) { return sl_import_leave(imp, nullptr, SL_IMPORT_LEFT_UNUSED, "why"); },
        [](sl_import* imp) { return sl_import_leave(imp, "", SL_IMPORT_LEFT_UNUSED, "why"); },
        [](sl_import* imp) { return sl_import_leave(imp, "a\tb.bin", SL_IMPORT_LEFT_UNUSED, "why"); },
        [&](sl_import* imp) { return sl_import_leave(imp, "a.bin", no_kind, "why"); },
        [](sl_import* imp) { return sl_import_leave(imp, "a.bin", SL_IMPORT_LEFT_UNUSED, nullptr); },
        [](sl_import* imp) { return sl_import_leave(imp, "a.bin", SL_IMPORT_LEFT_UNUSED, ""); },
        [](sl_import* imp) { return sl_import_leave(imp, "a.bin", SL_IMPORT_LEFT_UNUSED, "two\nlines"); },
        [&](sl_import* imp) { return sl_import_leave(imp, "a.bin", SL_IMPORT_LEFT_UNUSED, too_long.c_str()); },
        // An entry's path, in any case, a directory of one, and a path under one.
        [](sl_import* imp) { return sl_import_leave(imp, "STAGE/Forest.bin", SL_IMPORT_LEFT_PENDING, "why"); },
        [](sl_import* imp) { return sl_import_leave(imp, "stage", SL_IMPORT_LEFT_PENDING, "why"); },
        [](sl_import* imp) { return sl_import_leave(imp, "stage/forest.bin/x", SL_IMPORT_LEFT_PENDING, "why"); },
        // A left path a second time, in any case.
        [](sl_import* imp) { return sl_import_leave(imp, "scene/map.REL", SL_IMPORT_LEFT_UNUSED, "again"); },
        // An entry at a left path, at a directory of one, and under one.
        [&](sl_import* imp) {
            sl_import_entry entry = forest;
            entry.path = "scene/MAP.rel";
            return sl_import_add(imp, &entry);
        },
        [&](sl_import* imp) {
            sl_import_entry entry = forest;
            entry.path = "Scene";
            return sl_import_add(imp, &entry);
        },
        [](sl_import* imp) { return sl_import_add_copy(imp, "Scene/Map.rel/x", forest_input); },
    };
    for (size_t i = 0; i < refused.size(); ++i) {
        sl_import* imp = nullptr;
        REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
        CHECK_EQ(sl_import_add(imp, &forest), SL_OK);
        CHECK_EQ(sl_import_leave(imp, "Scene/Map.rel", SL_IMPORT_LEFT_PENDING, "why"), SL_OK);
        const sl_result result = refused[i](imp);
        if (result != SL_ERROR_INVALID_ARGUMENT) {
            const std::string what = "call " + std::to_string(i) + " returned " + std::to_string(result);
            sonar::test::fail(__FILE__, __LINE__, what.c_str());
        }
        // The import goes on taking calls, and its finish reports the refusal.
        CHECK_EQ(sl_import_leave(imp, "other.bin", SL_IMPORT_LEFT_UNUSED, "why"), SL_OK);
        sl_import_stats stats{};
        CHECK_EQ(sl_import_finish(imp, &stats), SL_ERROR_INVALID_ARGUMENT);
        CHECK(!std::filesystem::exists(output));
    }
}

namespace {

std::string sha1_of(const std::string& bytes) {
    unsigned char digest[SL_SHA1_SIZE];
    char hex[2 * SL_SHA1_SIZE + 1];
    sl_sha1(bytes.data(), bytes.size(), digest);
    sl_sha1_hex(digest, hex);
    return hex;
}

sl_import* begin_import(const std::string& source, const std::string& output, const std::string& cache) {
    const sl_import_desc desc = desc_for(source, output, cache);
    sl_import* imp = nullptr;
    REQUIRE_EQ(sl_import_begin(&desc, &imp), SL_OK);
    return imp;
}

// The source's listing, as its paths and sizes.
std::vector<std::pair<std::string, uint64_t>> listing_of(const sl_import* imp) {
    std::vector<std::pair<std::string, uint64_t>> out;
    for (uint32_t i = 0; i < sl_import_source_count(imp); ++i) {
        sl_import_file file{};
        REQUIRE_EQ(sl_import_source_file(imp, i, &file), SL_OK);
        out.emplace_back(file.path, file.size);
    }
    return out;
}

// The path of the file a path finds, or "" when it finds none.
std::string found_path(const sl_import* imp, const char* path) {
    uint32_t index = 0;
    sl_import_file file{};
    if (sl_import_source_find(imp, path, &index) != SL_OK || sl_import_source_file(imp, index, &file) != SL_OK)
        return "";
    return file.path;
}

// What a convert that writes its one input makes of the inputs, and the copies of them.
struct CopyCase {
    const char* path;
    sl_import_input input;
};

std::vector<sl_import_entry> converted_copies(const std::vector<CopyCase>& cases) {
    static Convert one_input{"copied", 1};
    std::vector<sl_import_entry> entries;
    for (const CopyCase& c : cases)
        entries.push_back({c.path, &c.input, 1, "copy", 1, copy, &one_input});
    return entries;
}

sl_import_stats import_copies(const std::string& source, const std::string& output, const std::string& cache,
                              const std::vector<CopyCase>& cases) {
    sl_import* imp = begin_import(source, output, cache);
    for (const CopyCase& c : cases)
        CHECK_EQ(sl_import_add_copy(imp, c.path, &c.input), SL_OK);
    sl_import_stats stats{};
    REQUIRE_EQ(sl_import_finish(imp, &stats), SL_OK);
    return stats;
}

} // namespace

TEST_CASE("the source's listing, finds and reads are the same from an image and a directory") {
    TempDir tmp("source");
    const Sources sources = make_sources(tmp);
    const std::vector<unsigned char> disc = disc_bytes();
    const std::vector<std::pair<std::string, uint64_t>> expected = {
        {"Data/Forest.ARC", 0x40}, {"Data/empty.bin", 0},        {"last.bin", 0x10},
        {"opening.bnr", 0x20},     {"sys/apploader.img", 0x140}, {"sys/bi2.bin", 0x2000},
        {"sys/boot.bin", 0x440},   {"sys/fst.bin", 6 * 12 + 48}, {"sys/main.dol", 0x380},
    };
    for (const bool image : {true, false}) {
        sl_import* imp = begin_import(image ? sources.image : sources.directory, tmp / "out.slpack", tmp / "cache");
        sl_import_source_info info{};
        REQUIRE_EQ(sl_import_get_source_info(imp, &info), SL_OK);
        CHECK_EQ(info.id, "SLTE01");
        CHECK_EQ(info.disc_number, 0);
        CHECK_EQ(info.revision, 2);
        CHECK_EQ(info.kind, image ? SL_IMPORT_SOURCE_IMAGE : SL_IMPORT_SOURCE_DIRECTORY);
        CHECK(listing_of(imp) == expected);
        sl_import_file file{"unchanged", 7};
        CHECK_EQ(sl_import_source_file(imp, static_cast<uint32_t>(expected.size()), &file), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(file.size, 7u);
        CHECK_EQ(sl_import_source_file(imp, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);

        // A path finds a file as an input's does: without regard to case, "." and ".." resolved, a system area
        // under sys/.
        CHECK_EQ(found_path(imp, "data/FOREST.arc"), "Data/Forest.ARC");
        CHECK_EQ(found_path(imp, "./Data/../LAST.BIN"), "last.bin");
        CHECK_EQ(found_path(imp, "/opening.bnr"), "opening.bnr");
        CHECK_EQ(found_path(imp, "SYS/Main.DOL"), "sys/main.dol");
        CHECK_EQ(found_path(imp, "Data/./../sys/fst.bin"), "sys/fst.bin");
        uint32_t index = 99;
        for (const char* path : {"", "/", "Data", "missing.bin", "sys", "sys/other.bin", "last.bin/inner"})
            CHECK_EQ(sl_import_source_find(imp, path, &index), SL_ERROR_NOT_FOUND);
        CHECK_EQ(index, 99u);
        CHECK_EQ(sl_import_source_find(imp, nullptr, &index), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_source_find(imp, "last.bin", nullptr), SL_ERROR_INVALID_ARGUMENT);

        // Reads: whole, a range, a system area, none at the end; refused past the end.
        std::string bytes(0x40, '\0');
        CHECK_EQ(sl_import_source_read(imp, "Data/Forest.ARC", 0, bytes.data(), 0x40), SL_OK);
        CHECK(bytes == as_string(disc, 0x5100, 0x40));
        CHECK_EQ(sl_import_source_read(imp, "data/forest.arc", 0x10, bytes.data(), 0x30), SL_OK);
        CHECK(bytes.substr(0, 0x30) == as_string(disc, 0x5110, 0x30));
        std::string dol(0x380, '\0');
        CHECK_EQ(sl_import_source_read(imp, "sys/main.dol", 0, dol.data(), dol.size()), SL_OK);
        CHECK(dol == as_string(disc, 0x3000, 0x380));
        CHECK_EQ(sl_import_source_read(imp, "last.bin", 0x10, nullptr, 0), SL_OK);
        CHECK_EQ(sl_import_source_read(imp, "last.bin", 0x8, bytes.data(), 9), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_source_read(imp, "last.bin", 0x11, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_source_read(imp, "last.bin", 0, nullptr, 1), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_source_read(imp, nullptr, 0, bytes.data(), 1), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_source_read(imp, "Data", 0, bytes.data(), 1), SL_ERROR_NOT_FOUND);
        // None of these fails the finish.
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_OK);
    }
    sl_import_source_info info{};
    CHECK_EQ(sl_import_get_source_info(nullptr, &info), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_import_source_count(nullptr), 0u);
    CHECK_EQ(sl_import_source_find(nullptr, "last.bin", nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_import_source_read(nullptr, "last.bin", 0, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("a system area's path reads the area, not the disc's file of that path") {
    TempDir tmp("shadowed");
    const std::vector<disc_image::Entry> entries = {
        {1, "", 0, 4}, {1, "SYS", 0, 4}, {0, "Boot.bin", 0x5000, 0x20}, {0, "notes.txt", 0x5100, 0x40}};
    const std::vector<unsigned char> disc = disc_bytes(entries);
    write_disc(disc, tmp / "disc.iso", tmp / "extracted", entries);
    for (const std::string& source : {tmp / "disc.iso", tmp / "extracted"}) {
        sl_import* imp = begin_import(source, tmp / "out.slpack", tmp / "cache");
        const std::vector<std::pair<std::string, uint64_t>> listing = listing_of(imp);
        REQUIRE_EQ(listing.size(), size_t{6});
        CHECK_EQ(listing[0].first, "SYS/notes.txt");
        CHECK_EQ(found_path(imp, "sys/boot.bin"), "sys/boot.bin");
        CHECK_EQ(found_path(imp, "sys/NOTES.txt"), "SYS/notes.txt");
        std::string boot(0x20, '\0');
        CHECK_EQ(sl_import_source_read(imp, "SYS/Boot.bin", 0, boot.data(), boot.size()), SL_OK);
        CHECK(boot == as_string(disc, 0, 0x20));
        const sl_import_input whole{"sys/Boot.bin", 0, 0};
        CHECK_EQ(sl_import_add_copy(imp, "boot.bin", &whole), SL_OK);
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_OK);
        const Package package = read_package(tmp / "out.slpack");
        CHECK(package.entries.at("boot.bin") == as_string(disc, 0, 0x440));
        CHECK(package.provenance.find("input\tsys/boot.bin\t0\t1088\t" + sha1_of(as_string(disc, 0, 0x440))) !=
              std::string::npos);
    }
}

TEST_CASE("a verify checks each file's SHA-1 and reports each that differs") {
    TempDir tmp("verify");
    const Sources sources = make_sources(tmp);
    const std::vector<unsigned char> disc = disc_bytes();
    std::string forest = sha1_of(as_string(disc, 0x5100, 0x40));
    std::transform(forest.begin(), forest.end(), forest.begin(), [](char c) { return static_cast<char>(toupper(c)); });
    const std::string boot = sha1_of(as_string(disc, 0, 0x440));
    const std::string last = sha1_of(as_string(disc, 0x5200, 0x10));
    const std::string wrong(40, 'a');
    for (const std::string& source : {sources.image, sources.directory}) {
        sl_import* imp = begin_import(source, tmp / "out.slpack", tmp / "cache");
        const sl_import_check good[] = {{"Data/Forest.ARC", forest.c_str()}, {"SYS/BOOT.BIN", boot.c_str()}};
        sl_import_check_result results[4];
        CHECK_EQ(sl_import_verify(imp, good, 2, results), SL_OK);
        CHECK_EQ(results[0].result, SL_OK);
        CHECK_EQ(results[0].sha1, sha1_of(as_string(disc, 0x5100, 0x40)));
        CHECK_EQ(results[1].sha1, boot);
        CHECK_EQ(sl_import_verify(imp, good, 2, nullptr), SL_OK);
        CHECK_EQ(sl_import_verify(imp, nullptr, 0, nullptr), SL_OK);

        // Every check is made: a file with another SHA-1, and one missing, which ranks above it.
        const sl_import_check bad[] = {{"last.bin", wrong.c_str()},
                                       {"Data/Forest.ARC", forest.c_str()},
                                       {"nope.bin", wrong.c_str()},
                                       {"Data", wrong.c_str()}};
        CHECK_EQ(sl_import_verify(imp, bad, 2, results), SL_ERROR_VERSION_MISMATCH);
        CHECK_EQ(results[0].result, SL_ERROR_VERSION_MISMATCH);
        CHECK_EQ(results[0].sha1, last);
        CHECK_EQ(results[1].result, SL_OK);
        CHECK_EQ(sl_import_verify(imp, bad, 4, results), SL_ERROR_NOT_FOUND);
        CHECK_EQ(results[2].result, SL_ERROR_NOT_FOUND);
        CHECK_EQ(results[2].sha1, "");
        CHECK_EQ(results[3].result, SL_ERROR_NOT_FOUND);

        // Refusals read nothing and write no result.
        results[0] = sl_import_check_result{SL_ERROR_BUSY, "x"};
        const std::string short_hex(39, 'a');
        const std::string long_hex(41, 'a');
        const std::string not_hex = std::string(39, 'a') + "g";
        for (const char* sha1 :
             {short_hex.c_str(), long_hex.c_str(), not_hex.c_str(), static_cast<const char*>(nullptr)}) {
            const sl_import_check refused[] = {{"last.bin", last.c_str()}, {"last.bin", sha1}};
            CHECK_EQ(sl_import_verify(imp, refused, 2, results), SL_ERROR_INVALID_ARGUMENT);
        }
        const sl_import_check no_path[] = {{nullptr, last.c_str()}};
        CHECK_EQ(sl_import_verify(imp, no_path, 1, results), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_verify(imp, nullptr, 1, results), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(results[0].result, SL_ERROR_BUSY);
        CHECK_EQ(results[0].sha1, "x");
        CHECK_EQ(sl_import_verify(nullptr, good, 2, results), SL_ERROR_INVALID_ARGUMENT);

        // A failed check does not fail the finish.
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_OK);
    }

    // A file cut short since begin cannot be read, which ranks above a missing one.
    for (const std::string& cut : {sources.image, sources.directory + "/files/last.bin"}) {
        write_disc(disc, sources.image, sources.directory);
        sl_import* imp =
            begin_import(cut == sources.image ? sources.image : sources.directory, tmp / "out.slpack", tmp / "cache");
        std::filesystem::resize_file(cut, cut == sources.image ? 0x5208 : 8);
        const sl_import_check checks[] = {{"nope.bin", last.c_str()}, {"last.bin", last.c_str()}};
        sl_import_check_result results[2];
        CHECK_EQ(sl_import_verify(imp, checks, 2, results), SL_ERROR_IO);
        CHECK_EQ(results[1].result, SL_ERROR_IO);
        CHECK_EQ(results[1].sha1, "");
        sl_import_abort(imp);
    }
}

TEST_CASE("a copy makes the package a convert of its input would, and the cache keeps nothing of it") {
    TempDir tmp("copies");
    const Sources sources = make_sources(tmp);
    const std::vector<CopyCase> cases = {
        {"stage/forest.bin", {"Data/Forest.ARC", 0x10, 0x20}},
        {"banner.bin", {"OPENING.bnr", 0, 0}},
        {"empty.bin", {"Data/empty.bin", 0, 0}},
        {"sys/dol.bin", {"sys/main.dol", 0x100, 0}},
        {"end.bin", {"last.bin", 0x10, 0}},
    };
    for (const std::string& source : {sources.image, sources.directory}) {
        std::filesystem::remove_all(tmp.path() / "converted");
        std::filesystem::remove_all(tmp.path() / "copied");
        import(source, tmp / "converted.slpack", tmp / "converted", converted_copies(cases));
        const sl_import_stats stats = import_copies(source, tmp / "copied.slpack", tmp / "copied", cases);
        CHECK_EQ(stats.entries, 5u);
        CHECK_EQ(stats.converted, 0u);
        CHECK_EQ(stats.reused, 0u);
        const std::string bytes = read_host_file(tmp / "copied.slpack");
        CHECK_EQ(stats.package_size, static_cast<uint64_t>(bytes.size()));
        CHECK(bytes == read_host_file(tmp / "converted.slpack"));
        CHECK_EQ(count_files(tmp / "copied"), size_t{0});
        const Package package = read_package(tmp / "copied.slpack");
        CHECK(package.entries.at("sys/dol.bin") == as_string(disc_bytes(), 0x3100, 0x280));
        CHECK(package.entries.at("end.bin").empty());

        // Copies and converted entries together, in any order, give the same package.
        sl_import* imp = begin_import(source, tmp / "mixed.slpack", tmp / "converted");
        const std::vector<sl_import_entry> converted = converted_copies(cases);
        CHECK_EQ(sl_import_add_copy(imp, cases[3].path, &cases[3].input), SL_OK);
        CHECK_EQ(sl_import_add(imp, &converted[0]), SL_OK);
        CHECK_EQ(sl_import_add_copy(imp, cases[4].path, &cases[4].input), SL_OK);
        CHECK_EQ(sl_import_add(imp, &converted[2]), SL_OK);
        CHECK_EQ(sl_import_add_copy(imp, cases[1].path, &cases[1].input), SL_OK);
        sl_import_stats mixed{};
        REQUIRE_EQ(sl_import_finish(imp, &mixed), SL_OK);
        CHECK_EQ(mixed.entries, 5u);
        CHECK_EQ(mixed.reused, 2u);
        CHECK(read_host_file(tmp / "mixed.slpack") == bytes);
    }
}

TEST_CASE("a copy streams a file larger than a read, and a verify checks it whole") {
    TempDir tmp("large");
    const Sources sources = make_sources(tmp);
    std::string large(size_t{5} << 19 | 0x123, '\0'); // 2.5 MiB and a little more
    for (size_t i = 0; i < large.size(); ++i)
        large[i] = static_cast<char>((i * 131) ^ (i >> 11));
    write_host_file(sources.directory + "/files/movie/large.sfd", large);
    const std::vector<CopyCase> cases = {
        {"large.sfd", {"movie/large.sfd", 0, 0}},
        {"across.bin", {"Movie/LARGE.sfd", (size_t{1} << 20) - 0x10, (size_t{1} << 20) + 0x20}},
    };
    import(sources.directory, tmp / "converted.slpack", tmp / "converted", converted_copies(cases));
    import_copies(sources.directory, tmp / "copied.slpack", tmp / "copied", cases);
    CHECK(read_host_file(tmp / "copied.slpack") == read_host_file(tmp / "converted.slpack"));
    const Package package = read_package(tmp / "copied.slpack");
    CHECK(package.entries.at("large.sfd") == large);
    CHECK(package.entries.at("across.bin") == large.substr((size_t{1} << 20) - 0x10, (size_t{1} << 20) + 0x20));

    sl_import* imp = begin_import(sources.directory, tmp / "out.slpack", tmp / "cache");
    const std::string sha1 = sha1_of(large);
    const sl_import_check check{"movie/large.sfd", sha1.c_str()};
    CHECK_EQ(sl_import_verify(imp, &check, 1, nullptr), SL_OK);
    sl_import_abort(imp);
}

TEST_CASE("a copy's refusals fail the finish, as does a source cut short before it") {
    TempDir tmp("copy_refusals");
    const Sources sources = make_sources(tmp);
    const std::string output = tmp / "out.slpack";
    const std::string cache = tmp / "cache";
    for (const std::string& source : {sources.image, sources.directory}) {
        sl_import* imp = begin_import(source, output, cache);
        const sl_import_input whole{"last.bin", 0, 0};
        CHECK_EQ(sl_import_add_copy(imp, "a/last.bin", &whole), SL_OK);
        for (const char* path : {"", "/", "../up.bin", "a:b.bin", "con\x01trol.bin", "A/LAST.BIN", "a", "a/last.bin/x"})
            CHECK_EQ(sl_import_add_copy(imp, path, &whole), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_add_copy(imp, nullptr, &whole), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_add_copy(imp, "b.bin", nullptr), SL_ERROR_INVALID_ARGUMENT);
        const sl_import_input no_path{nullptr, 0, 0};
        CHECK_EQ(sl_import_add_copy(imp, "b.bin", &no_path), SL_ERROR_INVALID_ARGUMENT);
        const sl_import_input past_end{"last.bin", 8, 9};
        CHECK_EQ(sl_import_add_copy(imp, "b.bin", &past_end), SL_ERROR_INVALID_ARGUMENT);
        const sl_import_input missing{"nope.bin", 0, 0};
        CHECK_EQ(sl_import_add_copy(imp, "b.bin", &missing), SL_ERROR_NOT_FOUND);
        const sl_import_input directory{"Data", 0, 0};
        CHECK_EQ(sl_import_add_copy(imp, "b.bin", &directory), SL_ERROR_NOT_FOUND);
        // The first failure is finish's.
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK(!host_exists(output));
        imp = begin_import(source, output, cache);
        CHECK_EQ(sl_import_add_copy(imp, "b.bin", &missing), SL_ERROR_NOT_FOUND);
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_NOT_FOUND);
        CHECK_EQ(sl_import_add_copy(nullptr, "b.bin", &whole), SL_ERROR_INVALID_ARGUMENT);
    }

    // A source cut short after the add: finish cannot read the copy whole, and the output is as it was.
    import(sources.image, output, cache, standard_entries());
    const std::string before = read_host_file(output);
    for (const std::string& cut : {sources.image, sources.directory + "/files/last.bin"}) {
        write_disc(disc_bytes(), sources.image, sources.directory);
        sl_import* imp = begin_import(cut == sources.image ? sources.image : sources.directory, output, cache);
        const sl_import_input whole{"last.bin", 0, 0};
        CHECK_EQ(sl_import_add_copy(imp, "last.bin", &whole), SL_OK);
        std::filesystem::resize_file(cut, cut == sources.image ? 0x5208 : 8);
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_IO);
        CHECK(read_host_file(output) == before);
        CHECK(!host_exists(output + ".tmp"));
    }
}

TEST_CASE("import.h compiles and works as C") {
    TempDir tmp("c");
    const Sources sources = make_sources(tmp);
    CHECK_EQ(sl_test_import_c(sources.image.c_str(), (tmp / "out/c.slpack").c_str(), (tmp / "cache").c_str()), 0);
    const Package package = read_package(tmp / "out/c.slpack");
    REQUIRE_EQ(package.entries.size(), size_t{3});
    CHECK(package.entries.at("c/copy.bin") == as_string(disc_bytes(), 0x5200, 0x10));
    CHECK(package.entries.at("c/derived.bin") == as_string(disc_bytes(), 0x5200, 2));
    CHECK(package.entries.at("c/last.bin") == as_string(disc_bytes(), 0x5200, 0x10));
}

namespace {

// A convert that writes its input, and derives from it: models/head.bin, its first four bytes; models/back.bin, its
// bytes reversed; and models/none.bin, empty.
sl_result derive(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    ++runs[static_cast<const Convert*>(user)->path];
    const auto* bytes = static_cast<const unsigned char*>(inputs[0]);
    std::vector<unsigned char> back(bytes, bytes + sizes[0]);
    std::reverse(back.begin(), back.end());
    sl_result result = sl_import_write_entry(out, "models/head.bin", bytes, 4);
    if (result == SL_OK)
        result = sl_import_write(out, bytes, sizes[0]);
    if (result == SL_OK)
        result = sl_import_write_entry(out, "./models//back.bin", back.data(), back.size());
    return result != SL_OK ? result : sl_import_write_entry(out, "models/none.bin", nullptr, 0);
}

Convert derive_convert{"stage/forest.bin", 1};

std::vector<sl_import_entry> derived_entries() {
    return {
        {"stage/forest.bin", forest_input, 1, "derive", 1, derive, &derive_convert},
        {"banner.bin", banner_input, 1, "copy", 1, copy, &banner_convert},
    };
}

std::map<std::string, std::string> expected_derived() {
    const std::string forest = as_string(disc_bytes(), 0x5110, 0x20);
    return {
        {"banner.bin", as_string(disc_bytes(), 0x5000, 0x20)},
        {"models/back.bin", std::string(forest.rbegin(), forest.rend())},
        {"models/head.bin", forest.substr(0, 4)},
        {"models/none.bin", ""},
        {"stage/forest.bin", forest},
    };
}

// The provenance's line after the one that starts with `line`.
std::string line_after(const std::string& provenance, const std::string& line) {
    const size_t at = provenance.find(line);
    REQUIRE(at != std::string::npos);
    const size_t start = at + line.size();
    return provenance.substr(start, provenance.find('\n', start) + 1 - start);
}

// Writes each path in turn, keeping each result, and then tries one more write.
struct Writes {
    std::vector<const char*> paths;
    const void* data = "abc";
    size_t size = 3;
    std::vector<sl_result> results;
    sl_result after = SL_OK;
};

sl_result write_each(void* user, const void* const*, const size_t*, sl_import_output* out) {
    auto& writes = *static_cast<Writes*>(user);
    for (const char* path : writes.paths)
        writes.results.push_back(sl_import_write_entry(out, path, writes.data, writes.size));
    writes.after = sl_import_write(out, "x", 1);
    return SL_OK;
}

} // namespace

TEST_CASE("a convert's derived entries are in the package beside its own, and reused with it") {
    TempDir tmp("derived");
    const Sources sources = make_sources(tmp);
    runs.clear();
    const sl_import_stats stats = import(sources.image, tmp / "a.slpack", tmp / "cache", derived_entries());
    CHECK_EQ(stats.entries, 5u);
    CHECK_EQ(stats.converted, 2u);
    CHECK_EQ(stats.reused, 0u);
    CHECK_EQ(runs["stage/forest.bin"], 1);
    const Package first = read_package(tmp / "a.slpack");
    CHECK(first.entries == expected_derived());
    // A derived entry's provenance is its convert's: the recipe and the inputs.
    const std::string input = line_after(first.provenance, "entry\tstage/forest.bin\tderive\t1\n");
    CHECK_EQ(input.rfind("input\tData/Forest.ARC\t16\t32\t", 0), 0u);
    for (const char* path : {"models/back.bin", "models/head.bin", "models/none.bin"})
        CHECK_EQ(line_after(first.provenance, std::string("entry\t") + path + "\tderive\t1\n"), input);
    // Two converts' files, and one for each derived entry.
    CHECK_EQ(count_files(tmp / "cache"), size_t{5});

    // Reused: the same package, with no convert run.
    runs.clear();
    const sl_import_stats second = import(sources.directory, tmp / "b.slpack", tmp / "cache", derived_entries());
    CHECK_EQ(second.entries, 5u);
    CHECK_EQ(second.converted, 0u);
    CHECK_EQ(second.reused, 2u);
    CHECK(runs.empty());
    const std::string good = read_host_file(tmp / "a.slpack");
    CHECK(read_host_file(tmp / "b.slpack") == good);

    // A derived entry's file damaged or missing converts its entry again, and only it.
    std::vector<std::string> derived_files;
    for (const auto& item : std::filesystem::directory_iterator(tmp.path() / "cache")) {
        if (item.path().extension() == ".1" || item.path().extension() == ".2")
            derived_files.push_back(item.path().string());
    }
    REQUIRE_EQ(derived_files.size(), size_t{2});
    std::string flipped = read_host_file(derived_files[0]);
    flipped.back() = static_cast<char>(flipped.back() ^ 1);
    write_host_file(derived_files[0], flipped);
    runs.clear();
    CHECK_EQ(import(sources.image, tmp / "c.slpack", tmp / "cache", derived_entries()).converted, 1u);
    CHECK_EQ(runs["stage/forest.bin"], 1);
    CHECK(read_host_file(tmp / "c.slpack") == good);
    std::filesystem::remove(derived_files[1]);
    CHECK_EQ(import(sources.image, tmp / "d.slpack", tmp / "cache", derived_entries()).converted, 1u);
    CHECK(read_host_file(tmp / "d.slpack") == good);

    // A reused derived entry whose path an entry added before it holds fails the add, and the finish.
    const std::string output = tmp / "e.slpack";
    sl_import* imp = begin_import(sources.image, output, tmp / "cache");
    const sl_import_entry taken{"MODELS/head.bin", banner_input, 1, "copy", 1, copy, &banner_convert};
    CHECK_EQ(sl_import_add(imp, &taken), SL_OK);
    runs.clear();
    CHECK_EQ(sl_import_add(imp, &derived_entries()[0]), SL_ERROR_INVALID_ARGUMENT);
    CHECK(runs.empty());
    CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK(!host_exists(output));
    // And an entry added after one that derived its path is refused.
    imp = begin_import(sources.image, output, tmp / "cache");
    CHECK_EQ(sl_import_add(imp, &derived_entries()[0]), SL_OK);
    for (const char* path : {"models/HEAD.bin", "models", "models/none.bin/x"}) {
        const sl_import_entry clash{path, banner_input, 1, "copy", 1, copy, &banner_convert};
        CHECK_EQ(sl_import_add(imp, &clash), SL_ERROR_INVALID_ARGUMENT);
    }
    sl_import_abort(imp);
}

TEST_CASE("each of a derived entry's refusals fails its write, the later writes and the add") {
    TempDir tmp("derived-refusals");
    const Sources sources = make_sources(tmp);
    const std::string output = tmp / "out.slpack";
    const std::string cache = tmp / "cache";
    CHECK_EQ(sl_import_write_entry(nullptr, "a.bin", "abc", 3), SL_ERROR_INVALID_ARGUMENT);

    // Each refused path: none, empty, a control byte, the entry's own, folded or not, its directory, one under it,
    // an earlier entry's, and one a write before it derived.
    const std::vector<std::vector<const char*>> refused = {
        {nullptr},
        {""},
        {"a\x01.bin"},
        {"stage/forest.bin"},
        {"STAGE/Forest.BIN"},
        {"stage"},
        {"stage/forest.bin/x"},
        {"banner.bin"},
        {"m/a.bin", "M/A.bin"},
        {"m/a.bin", "m/a.bin/b"},
        {"m/a.bin", "m"},
    };
    for (const std::vector<const char*>& paths : refused) {
        sl_import* imp = begin_import(sources.image, output, cache);
        const sl_import_entry banner{"banner.bin", banner_input, 1, "copy", 1, copy, &banner_convert};
        CHECK_EQ(sl_import_add(imp, &banner), SL_OK);
        Writes writes;
        writes.paths = paths;
        const sl_import_entry entry{"stage/forest.bin", forest_input, 1, "writes", 1, write_each, &writes};
        CHECK_EQ(sl_import_add(imp, &entry), SL_ERROR_INVALID_ARGUMENT);
        REQUIRE_EQ(writes.results.size(), paths.size());
        for (size_t i = 0; i + 1 < paths.size(); ++i)
            CHECK_EQ(writes.results[i], SL_OK);
        CHECK_EQ(writes.results.back(), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(writes.after, SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_import_finish(imp, nullptr), SL_ERROR_INVALID_ARGUMENT);
        CHECK(!host_exists(output));
    }

    // NULL data with a size; and with none, an empty entry.
    sl_import* imp = begin_import(sources.image, output, cache);
    Writes null_data;
    null_data.paths = {"a.bin"};
    null_data.data = nullptr;
    const sl_import_entry refused_entry{"one.bin", forest_input, 1, "writes", 1, write_each, &null_data};
    CHECK_EQ(sl_import_add(imp, &refused_entry), SL_ERROR_INVALID_ARGUMENT);
    sl_import_abort(imp);
    imp = begin_import(sources.image, output, cache);
    Writes empty;
    empty.paths = {"b.bin"};
    empty.data = nullptr;
    empty.size = 0;
    const sl_import_entry empty_entry{"two.bin", forest_input, 1, "writes", 1, write_each, &empty};
    CHECK_EQ(sl_import_add(imp, &empty_entry), SL_OK);
    CHECK_EQ(empty.after, SL_OK);
    REQUIRE_EQ(sl_import_finish(imp, nullptr), SL_OK);
    const Package package = read_package(output);
    const std::map<std::string, std::string> expected{{"b.bin", ""}, {"two.bin", "x"}};
    CHECK(package.entries == expected);
}

namespace {

// A convert that writes its input, and derives `path` of `first`'s bytes and then of `second`'s.
struct Shared {
    const char* runs_as;
    const char* path;
    const char* first;
    const char* second;
};

sl_result share(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    const auto& shared = *static_cast<const Shared*>(user);
    ++runs[shared.runs_as];
    sl_result result = sl_import_write_entry(out, shared.path, shared.first, std::strlen(shared.first));
    if (result == SL_OK)
        result = sl_import_write(out, inputs[0], sizes[0]);
    return result != SL_OK ? result
                           : sl_import_write_entry(out, shared.path, shared.second, std::strlen(shared.second));
}

} // namespace

TEST_CASE("a derived entry at an earlier one's path with its bytes is that entry, kept once, and with others refused") {
    TempDir tmp("derived-shared");
    const Sources sources = make_sources(tmp);
    Shared forest_shared{"forest", "models/shared.bin", "same", "same"};
    Shared banner_shared{"banner", "models/shared.bin", "same", "same"};
    const sl_import_entry forest{"stage/forest.bin", forest_input, 1, "share", 1, share, &forest_shared};
    const sl_import_entry banner{"banner.bin", banner_input, 1, "share", 1, share, &banner_shared};
    runs.clear();
    const sl_import_stats stats = import(sources.image, tmp / "a.slpack", tmp / "cache", {forest, banner});
    CHECK_EQ(stats.entries, 3u);
    CHECK_EQ(stats.converted, 2u);
    const std::string good = read_host_file(tmp / "a.slpack");
    const Package first = read_package(tmp / "a.slpack");
    const std::map<std::string, std::string> expected{{"banner.bin", as_string(disc_bytes(), 0x5000, 0x20)},
                                                      {"models/shared.bin", "same"},
                                                      {"stage/forest.bin", as_string(disc_bytes(), 0x5110, 0x20)}};
    CHECK(first.entries == expected);
    // Its provenance is the first add's, and the package names it once.
    const std::string line = "entry\tmodels/shared.bin\tshare\t1\n";
    CHECK_EQ(line_after(first.provenance, line).rfind("input\tData/Forest.ARC\t16\t32\t", 0), 0u);
    CHECK_EQ(first.provenance.find(line, first.provenance.find(line) + 1), std::string::npos);
    // Each convert's cache keeps it, once: the converts' files and one derived file each.
    CHECK_EQ(count_files(tmp / "cache"), size_t{4});

    // Reused, the same package; the second add reused alone gives it too; and the first converted again beside the
    // second reused, the same entries.
    runs.clear();
    CHECK_EQ(import(sources.directory, tmp / "b.slpack", tmp / "cache", {forest, banner}).reused, 2u);
    CHECK(runs.empty());
    CHECK(read_host_file(tmp / "b.slpack") == good);
    const sl_import_stats alone = import(sources.image, tmp / "c.slpack", tmp / "cache", {banner});
    CHECK_EQ(alone.reused, 1u);
    CHECK_EQ(alone.entries, 2u);
    CHECK(read_package(tmp / "c.slpack").entries.at("models/shared.bin") == "same");
    const sl_import_entry forest_again{"stage/forest.bin", forest_input, 1, "share", 2, share, &forest_shared};
    const sl_import_stats mixed = import(sources.image, tmp / "d.slpack", tmp / "cache", {forest_again, banner});
    CHECK_EQ(mixed.converted, 1u);
    CHECK_EQ(mixed.reused, 1u);
    CHECK(read_package(tmp / "d.slpack").entries == expected);

    // Refused: other bytes, written or reused; another spelling of the path; and other bytes in the same convert.
    Shared other{"other", "models/shared.bin", "else", "else"};
    Shared spelled{"spelled", "Models/shared.bin", "same", "same"};
    Shared twice{"twice", "models/shared.bin", "same", "else"};
    const sl_import_entry other_entry{"banner.bin", banner_input, 1, "share", 1, share, &other};
    const sl_import_entry spelled_entry{"banner.bin", banner_input, 1, "share", 1, share, &spelled};
    const sl_import_entry twice_entry{"stage/forest.bin", forest_input, 1, "share", 1, share, &twice};
    const std::string output = tmp / "e.slpack";
    for (const sl_import_entry* refused : {&other_entry, &spelled_entry}) {
        sl_import* imp = begin_import(sources.image, output, tmp / "fresh");
        CHECK_EQ(sl_import_add(imp, &forest), SL_OK);
        CHECK_EQ(sl_import_add(imp, refused), SL_ERROR_INVALID_ARGUMENT);
        sl_import_abort(imp);
    }
    CHECK_EQ(import(sources.image, tmp / "f.slpack", tmp / "other", {other_entry}).converted, 1u);
    runs.clear();
    sl_import* imp = begin_import(sources.image, output, tmp / "other");
    CHECK_EQ(sl_import_add(imp, &forest), SL_OK);
    CHECK_EQ(sl_import_add(imp, &other_entry), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(runs["other"], 0);
    sl_import_abort(imp);
    imp = begin_import(sources.image, output, tmp / "twice");
    CHECK_EQ(sl_import_add(imp, &twice_entry), SL_ERROR_INVALID_ARGUMENT);
    sl_import_abort(imp);
    CHECK(!host_exists(output));
}
