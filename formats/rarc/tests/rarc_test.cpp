// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>
#include <sonar/fmt/rarc/bti.h>
#include <sonar/fmt/rarc/rarc.h>

#include "sl_test.hpp"

#include <cstring>
#include <vector>

extern "C" int sl_test_rarc_c(void);

TEST_CASE("rarc compiles in C") { CHECK_EQ(sl_test_rarc_c(), 0); }

TEST_CASE("rarc parses root directory and locates files by path and ID") {
    // Build a minimal valid big-endian RARC archive with 1 node ("root") and 1 file ("hello.txt").
    std::vector<uint8_t> buf(32 + 32 + 16 + 20 + 32 + 16, 0);
    std::memcpy(buf.data(), "RARC", 4);
    sl_store_be32(buf.data() + 4, static_cast<uint32_t>(buf.size()));
    sl_store_be32(buf.data() + 8, 32); // header_length
    const uint32_t data_off = 32 + 16 + 20 + 32;
    sl_store_be32(buf.data() + 12, data_off); // file_data_offset (from end of header)
    sl_store_be32(buf.data() + 16, 16);       // file_data_length

    uint8_t* info = buf.data() + 32;
    sl_store_be32(info + 0, 1);             // num_nodes
    sl_store_be32(info + 4, 32);            // node_offset (from info)
    sl_store_be32(info + 8, 1);             // num_entries
    sl_store_be32(info + 12, 32 + 16);      // entry_offset
    sl_store_be32(info + 16, 32);           // string_table_length
    sl_store_be32(info + 20, 32 + 16 + 20); // string_table_offset

    uint8_t* node = info + 32;
    std::memcpy(node + 0, "ROOT", 4);
    sl_store_be32(node + 4, 0);
    sl_store_be16(node + 8, sl_rarc_hash_name("root"));
    sl_store_be16(node + 10, 1);
    sl_store_be32(node + 12, 0);

    uint8_t* entry = info + 32 + 16;
    sl_store_be16(entry + 0, 7);
    sl_store_be16(entry + 2, sl_rarc_hash_name("hello.txt"));
    sl_store_be32(entry + 4, (static_cast<uint32_t>(SL_RARC_ATTR_FILE | SL_RARC_ATTR_MRAM) << 24) | 5u);
    sl_store_be32(entry + 8, 0);
    sl_store_be32(entry + 12, 5);

    char* strings = reinterpret_cast<char*>(info + 32 + 16 + 20);
    std::memcpy(strings + 0, "root", 5);
    std::memcpy(strings + 5, "hello.txt", 10);

    std::memcpy(info + data_off, "TP123", 5);

    sl_rarc_view view{};
    REQUIRE_EQ(sl_rarc_parse(buf.data(), buf.size(), &view), SL_OK);
    CHECK_EQ(view.node_count, 1u);
    CHECK_EQ(view.entry_count, 1u);

    sl_rarc_entry found{};
    REQUIRE_EQ(sl_rarc_find_file(&view, "/HELLO.TXT", &found), SL_OK);
    CHECK_EQ(found.file_id, 7u);
    CHECK_EQ(found.data_size, 5u);
    CHECK(std::memcmp(found.data, "TP123", 5) == 0);

    sl_rarc_entry by_id{};
    REQUIRE_EQ(sl_rarc_find_by_id(&view, 7, &by_id), SL_OK);
    CHECK(std::strcmp(by_id.name, "hello.txt") == 0);
}

TEST_CASE("bti decodes big-endian ResTIMG header") {
    uint8_t raw[SL_BTI_HEADER_SIZE]{};
    raw[0x00] = 0x0E; // CMPR
    raw[0x01] = 1;
    sl_store_be16(raw + 0x02, 256);
    sl_store_be16(raw + 0x04, 128);
    raw[0x06] = 1; // repeat
    raw[0x07] = 2; // mirror
    raw[0x18] = 3; // mipmaps
    sl_store_be32(raw + 0x1C, 32);

    sl_bti_header hdr{};
    REQUIRE_EQ(sl_bti_read_be(raw, sizeof(raw), &hdr), SL_OK);
    CHECK_EQ(hdr.format, 0x0Eu);
    CHECK_EQ(hdr.width, 256u);
    CHECK_EQ(hdr.height, 128u);
    CHECK_EQ(hdr.wrap_s, 1u);
    CHECK_EQ(hdr.wrap_t, 2u);
    CHECK_EQ(hdr.mipmap_count, 3u);
    CHECK_EQ(hdr.image_offset, 32u);
}
