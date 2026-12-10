// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/pipeline_cache_file.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>

#include "fs_test_util.hpp"

#include <cstring>
#include <filesystem>
#include <string>

using namespace sonar::render;
using sonar::ByteBuffer;
using sonar::test::TempDir;

namespace {

constexpr uint64_t hash_seed = 0x534c5044u;
constexpr size_t header_size = 48;

// A Vulkan device's identity, with distinct bytes.
sonar::gpu::PipelineCacheId vulkan_id() {
    sonar::gpu::PipelineCacheId id{};
    id.format = sonar::gpu::pipeline_cache_vulkan;
    id.vendor = 0x10de;
    id.device = 0x2684;
    id.driver_version = 0x89a0c000u;
    for (uint8_t i = 0; i < 16; ++i)
        id.cache_uuid[i] = static_cast<uint8_t>(0xa0 + i);
    return id;
}

// Data as a driver's, with distinct bytes.
std::string driver_data(size_t size, uint8_t salt) {
    std::string data(size, '\0');
    for (size_t i = 0; i < size; ++i)
        data[i] = static_cast<char>(i * 13 + salt);
    return data;
}

bool same_id(const sonar::gpu::PipelineCacheId& a, const sonar::gpu::PipelineCacheId& b) {
    return a.format == b.format && a.vendor == b.vendor && a.device == b.device &&
           a.driver_version == b.driver_version && std::memcmp(a.cache_uuid, b.cache_uuid, 16) == 0;
}

// The bytes given, without the hash a file ends with, hashed again.
std::string rehashed(std::string bytes) {
    bytes.resize(bytes.size() - 8);
    uint8_t hash[8];
    sl_store_le64(hash, sl_hash_xxh3(bytes.data(), bytes.size(), hash_seed));
    return bytes.append(reinterpret_cast<const char*>(hash), sizeof hash);
}

void store32(std::string& file, size_t offset, uint32_t value) {
    REQUIRE(offset + sizeof value <= file.size());
    sl_store_le32(reinterpret_cast<uint8_t*>(file.data()) + offset, value);
}

void store64(std::string& file, size_t offset, uint64_t value) {
    REQUIRE(offset + sizeof value <= file.size());
    sl_store_le64(reinterpret_cast<uint8_t*>(file.data()) + offset, value);
}

// A read that fails leaves nothing of a file read before it.
void check_empty(const ByteBuffer& file, const PipelineCacheFile& out) {
    CHECK(file.empty());
    CHECK(out.data == nullptr);
    CHECK(out.size == 0);
    CHECK(out.id.format == sonar::gpu::pipeline_cache_none);
}

std::string cache_path(const char* list) {
    sonar::fs::PathBuf out;
    return pipeline_cache_path(list, out) ? std::string(out.c_str()) : std::string("(none)");
}

} // namespace

TEST_CASE("a pipeline cache round-trips its identity and data") {
    TempDir tmp("round_trip");
    const std::string path = tmp / "cache/sub/pipelines.slpd";
    const sonar::gpu::PipelineCacheId id = vulkan_id();
    const std::string data = driver_data(1000, 1);
    REQUIRE(write_pipeline_cache(path.c_str(), id, data.data(), data.size()) == SL_OK);

    ByteBuffer file;
    PipelineCacheFile out{};
    REQUIRE(read_pipeline_cache(path.c_str(), file, out) == SL_OK);
    CHECK(same_id(out.id, id));
    REQUIRE(out.size == data.size());
    CHECK(std::memcmp(out.data, data.data(), data.size()) == 0);
    CHECK(out.data == file.data() + header_size);

    // Writing again replaces the cache, with another device's identity as readily: the device judges it.
    sonar::gpu::PipelineCacheId other = id;
    other.vendor = 0x1002;
    other.cache_uuid[3] ^= 0xff;
    const std::string more = driver_data(37, 9);
    REQUIRE(write_pipeline_cache(path.c_str(), other, more.data(), more.size()) == SL_OK);
    REQUIRE(read_pipeline_cache(path.c_str(), file, out) == SL_OK);
    CHECK(same_id(out.id, other));
    REQUIRE(out.size == more.size());
    CHECK(std::memcmp(out.data, more.data(), more.size()) == 0);
    CHECK(!sonar::test::host_exists(path + ".tmp"));
}

// The layout docs/file-formats.md describes under "Pipeline cache".
TEST_CASE("the pipeline cache matches its documented layout") {
    TempDir tmp("layout");
    const std::string path = tmp / "pipelines.slpd";
    const sonar::gpu::PipelineCacheId id = vulkan_id();
    const std::string data = driver_data(100, 5);
    REQUIRE(write_pipeline_cache(path.c_str(), id, data.data(), data.size()) == SL_OK);
    const std::string file = sonar::test::read_host_file(path);
    REQUIRE(file.size() == 48 + 100 + 8);
    const auto* bytes = reinterpret_cast<const uint8_t*>(file.data());
    CHECK(std::memcmp(bytes, "SLPD", 4) == 0);
    CHECK(sl_load_le32(bytes + 4) == 1);
    CHECK(sl_load_le32(bytes + 8) == 1);
    CHECK(sl_load_le32(bytes + 12) == 0x10de);
    CHECK(sl_load_le32(bytes + 16) == 0x2684);
    CHECK(sl_load_le32(bytes + 20) == 0x89a0c000u);
    CHECK(std::memcmp(bytes + 24, id.cache_uuid, 16) == 0);
    CHECK(sl_load_le64(bytes + 40) == 100);
    CHECK(std::memcmp(bytes + 48, data.data(), 100) == 0);
    CHECK(sl_load_le64(bytes + 148) == sl_hash_xxh3(bytes, 148, hash_seed));
}

TEST_CASE("a pipeline cache of another format version is a version mismatch") {
    TempDir tmp("version");
    const std::string path = tmp / "pipelines.slpd";
    const std::string data = driver_data(64, 2);
    REQUIRE(write_pipeline_cache(path.c_str(), vulkan_id(), data.data(), data.size()) == SL_OK);
    std::string file = sonar::test::read_host_file(path);
    store32(file, 4, 2);
    sonar::test::write_host_file(path, rehashed(file));

    ByteBuffer buffer;
    PipelineCacheFile out{};
    CHECK(read_pipeline_cache(path.c_str(), buffer, out) == SL_ERROR_VERSION_MISMATCH);
    check_empty(buffer, out);

    // Damage is found first, whatever the version says.
    sonar::test::write_host_file(path, file);
    CHECK(read_pipeline_cache(path.c_str(), buffer, out) == SL_ERROR_IO);
}

TEST_CASE("a missing or damaged pipeline cache is left out") {
    TempDir tmp("damaged");
    const std::string path = tmp / "pipelines.slpd";
    ByteBuffer file;
    PipelineCacheFile out{};
    CHECK(read_pipeline_cache(path.c_str(), file, out) == SL_ERROR_NOT_FOUND);
    check_empty(file, out);

    const std::string data = driver_data(256, 3);
    REQUIRE(write_pipeline_cache(path.c_str(), vulkan_id(), data.data(), data.size()) == SL_OK);
    const std::string good = sonar::test::read_host_file(path);
    const auto read_fails = [&](const std::string& bytes) {
        // What the last read held must not survive a failed one.
        sonar::test::write_host_file(path, good);
        REQUIRE(read_pipeline_cache(path.c_str(), file, out) == SL_OK);
        sonar::test::write_host_file(path, bytes);
        const sl_result result = read_pipeline_cache(path.c_str(), file, out);
        check_empty(file, out);
        return result;
    };

    std::string flipped = good;
    flipped[100] = static_cast<char>(flipped[100] ^ 1);
    CHECK(read_fails(flipped) == SL_ERROR_IO);
    flipped = good;
    flipped[30] = static_cast<char>(flipped[30] ^ 0x40); // the identity is under the hash too
    CHECK(read_fails(flipped) == SL_ERROR_IO);

    CHECK(read_fails(good.substr(0, good.size() - 1)) == SL_ERROR_IO);
    CHECK(read_fails(rehashed(good.substr(0, good.size() - 9))) == SL_ERROR_IO); // shorter than its size says
    CHECK(read_fails(rehashed(good + "xx")) == SL_ERROR_IO);                     // longer
    CHECK(read_fails("not a cache") == SL_ERROR_IO);
    CHECK(read_fails("") == SL_ERROR_IO);

    std::string magic = good;
    magic[3] = 'L';
    CHECK(read_fails(rehashed(magic)) == SL_ERROR_IO);

    // No data, and more than the most a file holds, each with a hash that agrees.
    std::string none = good.substr(0, header_size) + good.substr(good.size() - 8);
    store64(none, 40, 0);
    CHECK(read_fails(rehashed(none)) == SL_ERROR_IO);
    std::string huge = good;
    store64(huge, 40, uint64_t{pipeline_cache_max_size} + 1);
    CHECK(read_fails(rehashed(huge)) == SL_ERROR_IO);

    // A directory where the file goes.
    const std::string folder = tmp / "folder.slpd";
    std::filesystem::create_directories(folder);
    CHECK(read_pipeline_cache(folder.c_str(), file, out) == SL_ERROR_IO);
}

#if defined(__linux__)
// Refused from its size alone: the file is sparse, so nothing is read or held.
TEST_CASE("a pipeline cache file larger than any cache is refused before it is read") {
    TempDir tmp("oversize");
    const std::string path = tmp / "pipelines.slpd";
    sonar::test::write_host_file(path, "SLPD");
    std::filesystem::resize_file(path, header_size + pipeline_cache_max_size + 8 + 1);
    ByteBuffer file;
    PipelineCacheFile out{};
    CHECK(read_pipeline_cache(path.c_str(), file, out) == SL_ERROR_IO);
    check_empty(file, out);
}
#endif

TEST_CASE("a pipeline cache rejects bad arguments") {
    TempDir tmp("arguments");
    const std::string path = tmp / "pipelines.slpd";
    const sonar::gpu::PipelineCacheId id = vulkan_id();
    const std::string data = driver_data(16, 4);
    CHECK(write_pipeline_cache(nullptr, id, data.data(), data.size()) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_cache(path.c_str(), id, nullptr, data.size()) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(write_pipeline_cache(path.c_str(), id, data.data(), 0) == SL_ERROR_INVALID_ARGUMENT);
    // The size alone decides: nothing past the 16 bytes is read.
    CHECK(write_pipeline_cache(path.c_str(), id, data.data(), pipeline_cache_max_size + 1) ==
          SL_ERROR_INVALID_ARGUMENT);
    sonar::gpu::PipelineCacheId none = id;
    none.format = sonar::gpu::pipeline_cache_none;
    CHECK(write_pipeline_cache(path.c_str(), none, data.data(), data.size()) == SL_ERROR_INVALID_ARGUMENT);
    CHECK(!sonar::test::host_exists(path));

    ByteBuffer file;
    PipelineCacheFile out{};
    CHECK(read_pipeline_cache(nullptr, file, out) == SL_ERROR_INVALID_ARGUMENT);
    check_empty(file, out);
}

TEST_CASE("the pipeline cache sits beside its list") {
    CHECK(cache_path("cache/pipelines.slpc") == "cache/pipelines.slpd");
    CHECK(cache_path("pipelines.slpc") == "pipelines.slpd");
    CHECK(cache_path("cache/pipelines") == "cache/pipelines.slpd");
    CHECK(cache_path("cache.d/list") == "cache.d/list.slpd");
    CHECK(cache_path("C:\\cache.d\\list") == "C:\\cache.d\\list.slpd");
    CHECK(cache_path("cache/game.v2.slpc") == "cache/game.v2.slpd");
    CHECK(cache_path("cache/list.") == "cache/list.slpd");
    // A hidden file's leading dot is no extension, and a list named .slpd keeps its own name.
    CHECK(cache_path(".pipelines") == ".pipelines.slpd");
    CHECK(cache_path("cache/.pipelines") == "cache/.pipelines.slpd");
    CHECK(cache_path("cache/pipelines.slpd") == "cache/pipelines.slpd.slpd");
    CHECK(cache_path("") == "(none)");
    CHECK(cache_path(nullptr) == "(none)");
    const std::string long_path(sonar::fs::max_host_path - 3, 'a');
    CHECK(cache_path(long_path.c_str()) == "(none)");
}
