// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/pipeline_list.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>

#include "fs_test_util.hpp"

#include <cstring>
#include <string>

using namespace sonar::render;
using sonar::ByteBuffer;
using sonar::test::TempDir;

namespace {

// The GPU sink's two tables, 316-byte specializations and 62-byte keys, and an empty third.
constexpr PipelineListHeader header{7, 3, {{316, 16}, {62, 16}, {8, 16}, {}}};
constexpr uint64_t hash_seed = 0x534c504cu;

// Two 316-byte records and three 62-byte ones, with distinct bytes.
struct Records {
    uint8_t first[2 * 316];
    uint8_t second[3 * 62];
    PipelineListRecords tables[3];
    Records() : tables{{first, 2}, {second, 3}, {nullptr, 0}} {
        for (size_t i = 0; i < sizeof first; ++i)
            first[i] = static_cast<uint8_t>(i * 7 + 1);
        for (size_t i = 0; i < sizeof second; ++i)
            second[i] = static_cast<uint8_t>(i * 11 + 3);
    }
};

// The bytes given, then sl_hash_xxh3 of them, as a list ends.
std::string hashed(std::string bytes) {
    uint8_t hash[8];
    sl_store_le64(hash, sl_hash_xxh3(bytes.data(), bytes.size(), hash_seed));
    return bytes.append(reinterpret_cast<const char*>(hash), sizeof hash);
}

std::string le32(uint32_t value) {
    uint8_t bytes[4];
    sl_store_le32(bytes, value);
    return std::string(reinterpret_cast<const char*>(bytes), sizeof bytes);
}

bool all_empty(const ByteBuffer* out) { return out[0].empty() && out[1].empty() && out[2].empty(); }

} // namespace

TEST_CASE("a pipeline list round-trips its tables") {
    TempDir tmp("round_trip");
    const std::string path = tmp / "cache/sub/pipelines.slpc";
    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.tables) == SL_OK);

    ByteBuffer out[3];
    REQUIRE(read_pipeline_list(path.c_str(), header, out) == SL_OK);
    REQUIRE(out[0].size() == sizeof records.first);
    CHECK(std::memcmp(out[0].data(), records.first, sizeof records.first) == 0);
    REQUIRE(out[1].size() == sizeof records.second);
    CHECK(std::memcmp(out[1].data(), records.second, sizeof records.second) == 0);
    CHECK(out[2].empty());

    // Writing again replaces the list, and a list of empty tables is valid.
    const PipelineListRecords empty[3] = {};
    REQUIRE(write_pipeline_list(path.c_str(), header, empty) == SL_OK);
    REQUIRE(read_pipeline_list(path.c_str(), header, out) == SL_OK);
    CHECK(all_empty(out));
    CHECK(!sonar::test::host_exists(path + ".tmp"));
}

// The layout docs/file-formats.md describes under "Pipeline list".
TEST_CASE("the pipeline list matches its documented layout") {
    TempDir tmp("layout");
    const std::string path = tmp / "pipelines.slpc";
    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.tables) == SL_OK);
    const std::string file = sonar::test::read_host_file(path);
    REQUIRE(file.size() == 16 + 3 * 8 + 632 + 186 + 8);
    const auto* data = reinterpret_cast<const uint8_t*>(file.data());
    CHECK(std::memcmp(data, "SLPL", 4) == 0);
    CHECK(sl_load_le32(data + 4) == 2);
    CHECK(sl_load_le32(data + 8) == 7);
    CHECK(sl_load_le32(data + 12) == 3);
    CHECK(sl_load_le32(data + 16) == 316);
    CHECK(sl_load_le32(data + 20) == 2);
    CHECK(sl_load_le32(data + 24) == 62);
    CHECK(sl_load_le32(data + 28) == 3);
    CHECK(sl_load_le32(data + 32) == 8);
    CHECK(sl_load_le32(data + 36) == 0);
    CHECK(std::memcmp(data + 40, records.first, 632) == 0);
    CHECK(std::memcmp(data + 672, records.second, 186) == 0);
    CHECK(sl_load_le64(data + 858) == sl_hash_xxh3(data, 858, hash_seed));
}

TEST_CASE("a pipeline list of another format or layout is a version mismatch") {
    TempDir tmp("foreign");
    const std::string path = tmp / "pipelines.slpc";
    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.tables) == SL_OK);
    ByteBuffer out[3];
    REQUIRE(out[0].resize(5));

    // Format 1: one table, its record size and count in the header, an empty list of 12-byte records.
    sonar::test::write_host_file(path, hashed("SLPL" + le32(1) + le32(7) + le32(12) + le32(0)));
    CHECK(read_pipeline_list(path.c_str(), header, out) == SL_ERROR_VERSION_MISMATCH);
    CHECK(all_empty(out));

    REQUIRE(write_pipeline_list(path.c_str(), header, records.tables) == SL_OK);
    PipelineListHeader other = header;
    other.key_version = 8;
    CHECK(read_pipeline_list(path.c_str(), other, out) == SL_ERROR_VERSION_MISMATCH);
    other = header;
    other.table_count = 2;
    CHECK(read_pipeline_list(path.c_str(), other, out) == SL_ERROR_VERSION_MISMATCH);
    other = header;
    other.tables[1].record_size = 60;
    CHECK(read_pipeline_list(path.c_str(), other, out) == SL_ERROR_VERSION_MISMATCH);
    CHECK(all_empty(out));
}

TEST_CASE("a missing or damaged pipeline list reads as empty") {
    TempDir tmp("damaged");
    const std::string path = tmp / "pipelines.slpc";
    ByteBuffer out[3];
    CHECK(read_pipeline_list(path.c_str(), header, out) == SL_ERROR_NOT_FOUND);
    CHECK(all_empty(out));

    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.tables) == SL_OK);
    const std::string good = sonar::test::read_host_file(path);

    // A record from the last run must not survive a failed read.
    REQUIRE(out[1].resize(5));
    std::string flipped = good;
    flipped[700] = static_cast<char>(flipped[700] ^ 1);
    sonar::test::write_host_file(path, flipped);
    CHECK(read_pipeline_list(path.c_str(), header, out) == SL_ERROR_IO);
    CHECK(all_empty(out));

    // Short: the last record's bytes gone, the hash recomputed, so only the counts disagree with the size.
    sonar::test::write_host_file(path, hashed(good.substr(0, good.size() - 8 - 62)));
    CHECK(read_pipeline_list(path.c_str(), header, out) == SL_ERROR_IO);
    sonar::test::write_host_file(path, good.substr(0, good.size() - 1));
    CHECK(read_pipeline_list(path.c_str(), header, out) == SL_ERROR_IO);
    sonar::test::write_host_file(path, "not a list");
    CHECK(read_pipeline_list(path.c_str(), header, out) == SL_ERROR_IO);

    // A table past its maximum.
    sonar::test::write_host_file(path, good);
    PipelineListHeader tight = header;
    tight.tables[1].max_records = 2;
    REQUIRE(out[0].resize(5));
    CHECK(read_pipeline_list(path.c_str(), tight, out) == SL_ERROR_IO);
    CHECK(all_empty(out));
    tight.tables[1].max_records = 3;
    CHECK(read_pipeline_list(path.c_str(), tight, out) == SL_OK);
    CHECK(out[1].size() == 186);
}

TEST_CASE("a pipeline list rejects bad arguments") {
    ByteBuffer out[pipeline_list_max_tables];
    const Records records;
    CHECK(read_pipeline_list(nullptr, header, out) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(read_pipeline_list("x", header, nullptr) == SL_ERROR_INVALID_ARGUMENT);
    PipelineListHeader bad = header;
    bad.tables[2].record_size = 0;
    CHECK(read_pipeline_list("x", bad, out) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_list("x", bad, records.tables) == SL_ERROR_INVALID_ARGUMENT);
    bad = header;
    bad.table_count = 0;
    CHECK(read_pipeline_list("x", bad, out) == SL_ERROR_INVALID_ARGUMENT);
    bad.table_count = pipeline_list_max_tables + 1;
    CHECK(read_pipeline_list("x", bad, out) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_list(nullptr, header, records.tables) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_list("x", header, nullptr) == SL_ERROR_INVALID_ARGUMENT);
    const PipelineListRecords missing[3] = {{nullptr, 1}, {}, {}};
    CHECK(write_pipeline_list("x", header, missing) == SL_ERROR_INVALID_ARGUMENT);
}
