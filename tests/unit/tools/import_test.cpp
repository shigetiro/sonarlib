// SPDX-License-Identifier: GPL-3.0-or-later
// sonar::import: packages from a synthetic disc, as an image (disc_image.hpp) and as sl-disc's extracted directory;
// reuse, determinism, refusals and provenance.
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

// Writes the disc as an image at `image` and as sl-disc's extracted layout under `directory`.
void write_disc(const std::vector<unsigned char>& bytes, const std::string& image, const std::string& directory) {
    write_host_file(image, as_string(bytes));
    write_host_file(directory + "/sys/boot.bin", as_string(bytes, 0, 0x440));
    write_host_file(directory + "/files/opening.bnr", as_string(bytes, 0x5000, 0x20));
    write_host_file(directory + "/files/Data/Forest.ARC", as_string(bytes, 0x5100, 0x40));
    write_host_file(directory + "/files/Data/empty.bin", "");
    write_host_file(directory + "/files/last.bin", as_string(bytes, 0x5200, 0x10));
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

TEST_CASE("import.h compiles and works as C") {
    TempDir tmp("c");
    const Sources sources = make_sources(tmp);
    CHECK_EQ(sl_test_import_c(sources.image.c_str(), (tmp / "out/c.slpack").c_str(), (tmp / "cache").c_str()), 0);
    const Package package = read_package(tmp / "out/c.slpack");
    REQUIRE_EQ(package.entries.size(), size_t{1});
    CHECK_EQ(package.entries.begin()->first.c_str(), "c/last.bin");
    CHECK(package.entries.begin()->second == as_string(disc_bytes(), 0x5200, 0x10));
}
