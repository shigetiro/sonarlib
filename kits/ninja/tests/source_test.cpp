// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's reading: a resource's chunks as load_nj_chunk_model_resource walks them, a buffer served at an
// address, and an NJS_OBJECT's 0x38 bytes in the console's order and the host's, with a body's pointers offset by
// its base.
#include <sonar/kit/ninja/ninja.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int sl_test_ninja_c(void);

namespace {

void put_le32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i)
        v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}
void put_be32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 3; i >= 0; --i)
        v.push_back(static_cast<uint8_t>(x >> (8 * i)));
}
void put_host32(std::vector<uint8_t>& v, uint32_t x) {
    uint8_t b[4];
    std::memcpy(b, &x, 4);
    v.insert(v.end(), b, b + 4);
}
uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}
void put_tag(std::vector<uint8_t>& v, const char* tag) { v.insert(v.end(), tag, tag + 4); }

// An NJS_OBJECT: flags, model, position, angles, scale, child, sibling and the quaternion's w.
std::vector<uint8_t> object_bytes(bool host, uint32_t model, uint32_t child, uint32_t sibling) {
    std::vector<uint8_t> v;
    auto put = [&](uint32_t x) { host ? put_host32(v, x) : put_be32(v, x); };
    put(0x0805u);
    put(model);
    put(bits(1.5f));
    put(bits(-2.0f));
    put(bits(0.25f));
    put(0x4000u);
    put(0x12345678u);
    put(0xFFFF8000u);
    put(bits(2.0f));
    put(bits(3.0f));
    put(bits(4.0f));
    put(child);
    put(sibling);
    put(bits(0.5f));
    return v;
}

} // namespace

TEST_CASE("kit ninja: the header compiles as C") { CHECK_EQ(sl_test_ninja_c(), 0); }

TEST_CASE("kit ninja: chunks walk from the start, by tag, within the data") {
    std::vector<uint8_t> data;
    put_tag(data, "NJTL");
    put_le32(data, 4);
    put_be32(data, 0xAABBCCDDu);
    put_tag(data, "NJCM");
    put_le32(data, 8);
    put_be32(data, 1);
    put_be32(data, 2);
    put_tag(data, "POF0");
    put_le32(data, 0);

    sl_ninja_chunk chunk{};
    REQUIRE(sl_ninja_chunk_at(data.data(), data.size(), 0, &chunk) == 1);
    CHECK(std::memcmp(chunk.tag, "NJTL", 4) == 0);
    CHECK_EQ(chunk.size, 4u);
    CHECK(chunk.body == data.data() + 8);
    CHECK_EQ(chunk.next, size_t{12});

    REQUIRE(sl_ninja_find_chunk(data.data(), data.size(), "NJCM", &chunk) == 1);
    CHECK(chunk.body == data.data() + 20);
    CHECK_EQ(chunk.size, 8u);
    REQUIRE(sl_ninja_find_chunk(data.data(), data.size(), "POF0", &chunk) == 1);
    CHECK_EQ(chunk.size, 0u);
    CHECK_EQ(chunk.next, data.size());
    // GJCM is not NJCM: each tag is its own.
    CHECK(sl_ninja_find_chunk(data.data(), data.size(), "GJCM", &chunk) == 0);
    CHECK(chunk.body == nullptr);
    // The walk ends at the data's end.
    CHECK(sl_ninja_chunk_at(data.data(), data.size(), data.size(), &chunk) == 0);
    CHECK(sl_ninja_chunk_at(data.data(), data.size(), data.size() + 1, &chunk) == 0);
}

TEST_CASE("kit ninja: a chunk that passes the data's end is refused and ends the walk") {
    std::vector<uint8_t> data;
    put_tag(data, "NJTL");
    put_le32(data, 16); // the body is 4 bytes
    put_be32(data, 0);
    put_tag(data, "NJCM");
    put_le32(data, 0);
    sl_ninja_chunk chunk{};
    CHECK(sl_ninja_chunk_at(data.data(), 12, 0, &chunk) == 0);
    CHECK(chunk.body == nullptr);
    CHECK(sl_ninja_find_chunk(data.data(), data.size(), "NJCM", &chunk) == 0);
    // A header cut short.
    CHECK(sl_ninja_chunk_at(data.data(), 7, 0, &chunk) == 0);
    CHECK(sl_ninja_chunk_at(nullptr, 16, 0, &chunk) == 0);
    CHECK(sl_ninja_chunk_at(data.data(), data.size(), 0, nullptr) == 0);
    CHECK(sl_ninja_find_chunk(data.data(), data.size(), nullptr, &chunk) == 0);
    CHECK(sl_ninja_find_chunk(data.data(), data.size(), "NJTL", nullptr) == 0);
}

TEST_CASE("kit ninja: a buffer serves the bytes at its addresses and nothing past them") {
    const uint8_t bytes[16] = {};
    sl_ninja_buffer buffer{bytes, sizeof bytes, 0x1000};
    CHECK(sl_ninja_buffer_memory(&buffer, 0x1000, 16) == bytes);
    CHECK(sl_ninja_buffer_memory(&buffer, 0x100C, 4) == bytes + 12);
    CHECK(sl_ninja_buffer_memory(&buffer, 0x1010, 0) == bytes + 16);
    CHECK(sl_ninja_buffer_memory(&buffer, 0x100D, 4) == nullptr);
    CHECK(sl_ninja_buffer_memory(&buffer, 0x0FFF, 1) == nullptr);
    CHECK(sl_ninja_buffer_memory(&buffer, 0x1011, 0) == nullptr);
    CHECK(sl_ninja_buffer_memory(&buffer, 0, 1) == nullptr);
    CHECK(sl_ninja_buffer_memory(nullptr, 0x1000, 1) == nullptr);
    // Address 0 is never served, even from a buffer at 0.
    sl_ninja_buffer at_zero{bytes, sizeof bytes, 0};
    CHECK(sl_ninja_buffer_memory(&at_zero, 0, 1) == nullptr);
    CHECK(sl_ninja_buffer_memory(&at_zero, 4, 4) == bytes + 4);
}

TEST_CASE("kit ninja: an object reads in the console's order, its pointers offset by the body's base") {
    const std::vector<uint8_t> bytes = object_bytes(false, 0x40, 0x38, 0);
    sl_ninja_buffer buffer{bytes.data(), bytes.size(), 0x10000};
    sl_ninja_source source{};
    source.memory = sl_ninja_buffer_memory;
    source.user = &buffer;
    source.pointer_base = 0x10000;
    sl_ninja_object object{};
    REQUIRE(sl_ninja_read_object(&source, 0x10000, &object) == SL_OK);
    CHECK_EQ(object.node.flags, 0x0805u);
    CHECK_EQ(object.node.position[0], 1.5f);
    CHECK_EQ(object.node.position[1], -2.0f);
    CHECK_EQ(object.node.position[2], 0.25f);
    CHECK_EQ(object.node.angles[0], 0x4000);
    CHECK_EQ(object.node.angles[1], 0x12345678);
    CHECK_EQ(object.node.angles[2], static_cast<int32_t>(0xFFFF8000u));
    CHECK_EQ(object.node.scale[0], 2.0f);
    CHECK_EQ(object.node.scale[2], 4.0f);
    // The quaternion's x, y and z are the angles' words as floats.
    CHECK_EQ(bits(object.node.quaternion[0]), 0x4000u);
    CHECK_EQ(bits(object.node.quaternion[1]), 0x12345678u);
    CHECK_EQ(object.node.quaternion[3], 0.5f);
    CHECK_EQ(object.model, 0x10040u);
    CHECK_EQ(object.child, 0x10038u);
    // 0 stays none.
    CHECK_EQ(object.sibling, 0u);
}

TEST_CASE("kit ninja: an object reads in the host's order from relocated memory") {
    const std::vector<uint8_t> bytes = object_bytes(true, 0x80401000u, 0, 0x80402000u);
    sl_ninja_buffer buffer{bytes.data(), bytes.size(), 0x80400000u};
    sl_ninja_source source{};
    source.memory = sl_ninja_buffer_memory;
    source.user = &buffer;
    source.flags = SL_NINJA_SOURCE_HOST_ORDER;
    sl_ninja_object object{};
    REQUIRE(sl_ninja_read_object(&source, 0x80400000u, &object) == SL_OK);
    CHECK_EQ(object.node.flags, 0x0805u);
    CHECK_EQ(object.node.position[0], 1.5f);
    CHECK_EQ(object.node.scale[1], 3.0f);
    CHECK_EQ(object.model, 0x80401000u);
    CHECK_EQ(object.child, 0u);
    CHECK_EQ(object.sibling, 0x80402000u);
}

TEST_CASE("kit ninja: an object the source cannot serve, or a bad source, reads as nothing") {
    const std::vector<uint8_t> bytes = object_bytes(false, 0, 0, 0);
    sl_ninja_buffer buffer{bytes.data(), bytes.size(), 0x100};
    sl_ninja_source source{};
    source.memory = sl_ninja_buffer_memory;
    source.user = &buffer;
    sl_ninja_object object{};
    object.model = 7;
    // The object's last byte is past the buffer.
    CHECK_EQ(sl_ninja_read_object(&source, 0x101, &object), SL_ERROR_NOT_FOUND);
    CHECK_EQ(object.model, 0u);
    CHECK_EQ(sl_ninja_read_object(&source, 0, &object), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_read_object(nullptr, 0x100, &object), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_read_object(&source, 0x100, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_source unsized = source;
    unsized.struct_size = 3;
    CHECK_EQ(sl_ninja_read_object(&unsized, 0x100, &object), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_source no_memory = source;
    no_memory.memory = nullptr;
    CHECK_EQ(sl_ninja_read_object(&no_memory, 0x100, &object), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_ninja_read_object(&source, 0x100, &object), SL_OK);
}
