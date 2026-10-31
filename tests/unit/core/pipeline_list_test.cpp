#include "render/pipeline_list.hpp"

#include <sonar/base/endian.h>
#include <sonar/base/hash.h>

#include "fs_test_util.hpp"

#include <cstring>
#include <string>

using namespace sonar::render;
using sonar::ByteBuffer;
using sonar::test::TempDir;

namespace {

constexpr PipelineListHeader header{7, 12};

// Three 12-byte records with distinct bytes.
struct Records {
    uint8_t bytes[36];
    Records() {
        for (uint8_t i = 0; i < 36; ++i)
            bytes[i] = static_cast<uint8_t>(i * 7 + 1);
    }
};

} // namespace

TEST_CASE("a pipeline list round-trips its records") {
    TempDir tmp("round_trip");
    const std::string path = tmp / "cache/sub/pipelines.slpc";
    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.bytes, 3) == SL_OK);

    ByteBuffer out;
    REQUIRE(read_pipeline_list(path.c_str(), header, 16, out) == SL_OK);
    REQUIRE(out.size() == sizeof records.bytes);
    CHECK(std::memcmp(out.data(), records.bytes, sizeof records.bytes) == 0);

    // Writing again replaces the list, and an empty list is valid.
    REQUIRE(write_pipeline_list(path.c_str(), header, nullptr, 0) == SL_OK);
    REQUIRE(read_pipeline_list(path.c_str(), header, 16, out) == SL_OK);
    CHECK(out.empty());
    CHECK(!sonar::test::host_exists(path + ".tmp"));
}

TEST_CASE("the pipeline list matches its documented layout") {
    TempDir tmp("layout");
    const std::string path = tmp / "pipelines.slpc";
    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.bytes, 3) == SL_OK);
    const std::string file = sonar::test::read_host_file(path);
    REQUIRE(file.size() == 20 + 36 + 8);
    const auto* data = reinterpret_cast<const uint8_t*>(file.data());
    CHECK(std::memcmp(data, "SLPL", 4) == 0);
    CHECK(sl_load_le32(data + 4) == 1);
    CHECK(sl_load_le32(data + 8) == 7);
    CHECK(sl_load_le32(data + 12) == 12);
    CHECK(sl_load_le32(data + 16) == 3);
    CHECK(std::memcmp(data + 20, records.bytes, 36) == 0);
    CHECK(sl_load_le64(data + 56) == sl_hash64(data, 56, 0x534c504cu));
}

TEST_CASE("a missing, damaged or foreign pipeline list reads as empty") {
    TempDir tmp("damaged");
    const std::string path = tmp / "pipelines.slpc";
    ByteBuffer out;
    CHECK(read_pipeline_list(path.c_str(), header, 16, out) == SL_ERROR_NOT_FOUND);
    CHECK(out.empty());

    const Records records;
    REQUIRE(write_pipeline_list(path.c_str(), header, records.bytes, 3) == SL_OK);
    const std::string good = sonar::test::read_host_file(path);

    // A record from the last run must not survive a failed read.
    REQUIRE(out.resize(5));
    sonar::test::write_host_file(path, good.substr(0, good.size() - 1));
    CHECK(read_pipeline_list(path.c_str(), header, 16, out) == SL_ERROR_IO);
    CHECK(out.empty());

    std::string flipped = good;
    flipped[25] = static_cast<char>(flipped[25] ^ 1);
    sonar::test::write_host_file(path, flipped);
    CHECK(read_pipeline_list(path.c_str(), header, 16, out) == SL_ERROR_IO);

    sonar::test::write_host_file(path, "not a list");
    CHECK(read_pipeline_list(path.c_str(), header, 16, out) == SL_ERROR_IO);

    sonar::test::write_host_file(path, good);
    CHECK(read_pipeline_list(path.c_str(), PipelineListHeader{8, 12}, 16, out) == SL_ERROR_VERSION_MISMATCH);
    CHECK(read_pipeline_list(path.c_str(), PipelineListHeader{7, 16}, 16, out) == SL_ERROR_VERSION_MISMATCH);
    CHECK(read_pipeline_list(path.c_str(), header, 2, out) == SL_ERROR_IO);
    CHECK(out.empty());
    CHECK(read_pipeline_list(path.c_str(), header, 3, out) == SL_OK);
    CHECK(out.size() == 36);
}

TEST_CASE("a pipeline list rejects bad arguments") {
    ByteBuffer out;
    CHECK(read_pipeline_list(nullptr, header, 16, out) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(read_pipeline_list("x", PipelineListHeader{7, 0}, 16, out) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_list(nullptr, header, nullptr, 0) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_list("x", header, nullptr, 1) == SL_ERROR_INVALID_ARGUMENT);
}
