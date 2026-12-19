// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>
#include <sonar/fmt/card/card.h>

#include "image.hpp"
#include "sl_test.hpp"

#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_card_format_c(void);

namespace {

constexpr size_t block_size = SL_CARD_BLOCK_SIZE;

// An opened image, closed when it goes out of scope or is opened again. The tests read its fields through image.hpp.
struct Opened {
    sl_card_image* image = nullptr;
    Opened() = default;
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;
    ~Opened() { sl_card_image_close(image); }
    sl_card_result open(const void* data, size_t size) {
        sl_card_image_close(image);
        return sl_card_image_open(data, size, &image);
    }
    const sl_card_image* operator->() const { return image; }
    operator const sl_card_image*() const { return image; }
};

sl_card_dir_entry make_entry(const char* game, const char* maker, const char* name, uint16_t blocks) {
    sl_card_dir_entry e;
    std::memset(&e, 0, sizeof e);
    std::memcpy(e.game_code, game, 4);
    std::memcpy(e.maker_code, maker, 2);
    e.reserved0 = 0xff;
    std::strncpy(reinterpret_cast<char*>(e.file_name), name, SL_CARD_NAME_MAX_LEN);
    e.time = 0x2a5b3c4d;
    e.icon_address = SL_CARD_ADDRESS_NONE;
    e.comment_address = SL_CARD_ADDRESS_NONE;
    e.permissions = SL_CARD_PERM_PUBLIC;
    e.block_count = blocks;
    e.reserved1 = 0xffff;
    return e;
}

std::vector<uint8_t> file_blocks(uint16_t blocks, uint8_t seed) {
    std::vector<uint8_t> data(blocks * block_size);
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<uint8_t>(seed + i * 7 + i / block_size);
    return data;
}

std::vector<uint8_t> formatted(uint16_t mbits) {
    std::vector<uint8_t> card(size_t{mbits} * SL_CARD_MBIT_BYTES);
    sl_card_format_desc desc{};
    desc.size_mbits = mbits;
    desc.device_id = 0;
    for (size_t i = 0; i < sizeof desc.serial; ++i)
        desc.serial[i] = static_cast<uint8_t>(i);
    REQUIRE(sl_card_image_format(card.data(), card.size(), &desc) == SL_CARD_OK);
    return card;
}

uint16_t be16(const std::vector<uint8_t>& card, size_t at) { return sl_load_be16(card.data() + at); }

// Rewrites a block table copy's sums after the test changed it, as a card would have written them.
void reseal_table(std::vector<uint8_t>& card, uint32_t which) {
    uint8_t* table = card.data() + which * block_size;
    uint16_t sum, inverse;
    sl_card_checksum(table + 4, block_size - 4, &sum, &inverse);
    sl_store_be16(table, sum);
    sl_store_be16(table + 2, inverse);
}

// The name sl_card_gci_file_name gives an entry, or "(failed)".
std::string gci_name(const sl_card_dir_entry& e, uint16_t encoding) {
    char name[SL_CARD_GCI_NAME_SIZE];
    size_t length = 0;
    if (sl_card_gci_file_name(&e, encoding, name, sizeof name, &length) != SL_CARD_OK || length != std::strlen(name))
        return "(failed)";
    return name;
}

} // namespace

TEST_CASE("card checksums sum words and their complements, storing 0xFFFF as 0") {
    const uint8_t words[] = {0x12, 0x34, 0xab, 0xcd};
    uint16_t sum, inverse;
    sl_card_checksum(words, sizeof words, &sum, &inverse);
    CHECK_EQ(sum, static_cast<uint16_t>(0x1234u + 0xabcdu));
    CHECK_EQ(inverse, static_cast<uint16_t>((0xedcbu + 0x5432u) & 0xffffu));

    const uint8_t all_ones[] = {0xff, 0xff};
    sl_card_checksum(all_ones, sizeof all_ones, &sum, &inverse);
    CHECK_EQ(sum, 0u);
    CHECK_EQ(inverse, 0u);
    const uint8_t zeros[] = {0, 0};
    sl_card_checksum(zeros, sizeof zeros, &sum, &inverse);
    CHECK_EQ(sum, 0u);
    CHECK_EQ(inverse, 0u); // ~0 is 0xFFFF, stored as 0
}

TEST_CASE("card directory entries keep their stored layout") {
    sl_card_dir_entry e = make_entry("GAFE", "01", "DobutsunomoriP_MURA", 15);
    e.banner_format = SL_CARD_GRAPHIC_C8 | SL_CARD_ANIM_BOUNCE;
    e.icon_address = 0x40;
    e.icon_formats = 0x0005;
    e.icon_speeds = 0x000f;
    e.copy_count = 3;
    e.first_block = 0x1234;
    e.comment_address = 0x2000;
    uint8_t bytes[SL_CARD_DIR_ENTRY_SIZE];
    sl_card_dir_entry_encode(&e, bytes);
    CHECK(std::memcmp(bytes, "GAFE01\xff", 7) == 0);
    CHECK_EQ(bytes[7], 0x05);
    CHECK(std::memcmp(bytes + 8, "DobutsunomoriP_MURA", 19) == 0);
    CHECK_EQ(sl_load_be32(bytes + 0x28), 0x2a5b3c4du);
    CHECK_EQ(sl_load_be32(bytes + 0x2c), 0x40u);
    CHECK_EQ(sl_load_be16(bytes + 0x30), 0x0005u);
    CHECK_EQ(sl_load_be16(bytes + 0x32), 0x000fu);
    CHECK_EQ(bytes[0x34], SL_CARD_PERM_PUBLIC);
    CHECK_EQ(bytes[0x35], 3);
    CHECK_EQ(sl_load_be16(bytes + 0x36), 0x1234u);
    CHECK_EQ(sl_load_be16(bytes + 0x38), 15u);
    CHECK_EQ(sl_load_be16(bytes + 0x3a), 0xffffu);
    CHECK_EQ(sl_load_be32(bytes + 0x3c), 0x2000u);

    sl_card_dir_entry back;
    sl_card_dir_entry_decode(bytes, &back);
    uint8_t again[SL_CARD_DIR_ENTRY_SIZE];
    sl_card_dir_entry_encode(&back, again);
    CHECK(std::memcmp(bytes, again, sizeof bytes) == 0);
    CHECK(!sl_card_dir_entry_is_free(&back));

    std::memset(bytes, 0xff, sizeof bytes);
    sl_card_dir_entry_decode(bytes, &back);
    CHECK(sl_card_dir_entry_is_free(&back));
}

TEST_CASE("card file names compare up to the first NUL, case included") {
    sl_card_dir_entry a = make_entry("GAFE", "01", "save", 1);
    sl_card_dir_entry b = make_entry("GAFE", "01", "save", 1);
    b.file_name[10] = 'x'; // after the NUL
    CHECK(sl_card_dir_entry_same_file(&a, &b));
    b = make_entry("GAFE", "01", "Save", 1);
    CHECK(!sl_card_dir_entry_same_file(&a, &b));
    b = make_entry("GAFJ", "01", "save", 1);
    CHECK(!sl_card_dir_entry_same_file(&a, &b));
    b = make_entry("GAFE", "8P", "save", 1);
    CHECK(!sl_card_dir_entry_same_file(&a, &b));

    // A name of all 32 bytes has no NUL.
    std::memset(a.file_name, 'n', SL_CARD_NAME_MAX_LEN);
    std::memset(b.file_name, 'n', SL_CARD_NAME_MAX_LEN);
    std::memcpy(b.game_code, "GAFE", 4);
    std::memcpy(b.maker_code, "01", 2);
    CHECK(sl_card_dir_entry_same_file(&a, &b));
    b.file_name[31] = 'm';
    CHECK(!sl_card_dir_entry_same_file(&a, &b));
}

TEST_CASE("card graphics follow the banner, then the icons, then their shared palette") {
    sl_card_dir_entry e = make_entry("GAFE", "01", "f", 1);
    sl_card_graphics g;
    sl_card_graphics_layout(&e, &g);
    CHECK_EQ(g.banner, SL_CARD_ADDRESS_NONE);
    CHECK_EQ(g.icons[0], SL_CARD_ADDRESS_NONE);
    CHECK_EQ(g.data, 0u);

    // A C8 banner, a C8 icon, an RGB5A3 icon, no icon, a C8 icon.
    e.icon_address = 0x40;
    e.banner_format = SL_CARD_GRAPHIC_C8;
    e.icon_formats = 1u | (2u << 2) | (0u << 4) | (1u << 6);
    sl_card_graphics_layout(&e, &g);
    CHECK_EQ(g.banner, 0x40u);
    CHECK_EQ(g.banner_palette, 0x40u + 96 * 32);
    CHECK_EQ(g.icons[0], 0x40u + 96 * 32 + 512);
    CHECK_EQ(g.icons[1], g.icons[0] + 1024);
    CHECK_EQ(g.icons[2], SL_CARD_ADDRESS_NONE);
    CHECK_EQ(g.icons[3], g.icons[1] + 2048);
    CHECK_EQ(g.icons[4], SL_CARD_ADDRESS_NONE);
    CHECK_EQ(g.icon_palette, g.icons[3] + 1024);
    CHECK_EQ(g.data, g.icon_palette + 512);

    // An RGB5A3 banner and RGB5A3 icons: no palettes.
    e.banner_format = SL_CARD_GRAPHIC_RGB5A3 | SL_CARD_ANIM_BOUNCE;
    e.icon_formats = 2u | (2u << 2);
    sl_card_graphics_layout(&e, &g);
    CHECK_EQ(g.banner, 0x40u);
    CHECK_EQ(g.banner_palette, SL_CARD_ADDRESS_NONE);
    CHECK_EQ(g.icons[0], 0x40u + 2 * 96 * 32);
    CHECK_EQ(g.icons[1], g.icons[0] + 2048);
    CHECK_EQ(g.icon_palette, SL_CARD_ADDRESS_NONE);
    CHECK_EQ(g.data, g.icons[1] + 2048);
}

TEST_CASE("GCI files are an entry and exactly its blocks") {
    sl_card_dir_entry e = make_entry("GAFE", "01", "DobutsunomoriP_MURA", 2);
    std::vector<uint8_t> gci(SL_CARD_GCI_HEADER_SIZE + 2 * block_size);
    sl_card_dir_entry_encode(&e, gci.data());
    sl_card_dir_entry read;
    CHECK(sl_card_gci_read(gci.data(), gci.size(), &read) == SL_CARD_OK);
    CHECK_EQ(read.block_count, 2u);
    CHECK(sl_card_gci_read(gci.data(), gci.size() - 1, &read) == SL_CARD_TRUNCATED);
    CHECK(sl_card_gci_read(gci.data(), 10, &read) == SL_CARD_TRUNCATED);
    gci.push_back(0);
    CHECK(sl_card_gci_read(gci.data(), gci.size(), &read) == SL_CARD_TRUNCATED);
    CHECK(sl_card_gci_read(nullptr, 0, &read) == SL_CARD_INVALID_ARGUMENT);

    e.block_count = 0;
    sl_card_dir_entry_encode(&e, gci.data());
    CHECK(sl_card_gci_read(gci.data(), SL_CARD_GCI_HEADER_SIZE, &read) == SL_CARD_BAD_FILE);
    std::memset(gci.data(), 0xff, SL_CARD_GCI_HEADER_SIZE);
    CHECK(sl_card_gci_read(gci.data(), SL_CARD_GCI_HEADER_SIZE + 0xffff * block_size, &read) == SL_CARD_BAD_FILE);
}

TEST_CASE("GCI file names are Dolphin's GCI folder's, escaped as it escapes them") {
    sl_card_dir_entry e = make_entry("GAFE", "01", "DobutsunomoriP_MURA", 1);
    CHECK_EQ(gci_name(e, 0), std::string("01-GAFE-DobutsunomoriP_MURA.gci"));
    CHECK_EQ(gci_name(e, 1), std::string("01-GAFE-DobutsunomoriP_MURA.gci"));

    // Every byte EscapeFileName escapes, in lowercase hexadecimal; a game code with a control byte.
    e = make_entry("GAFE", "01",
                   "a/b:c\"d\\e|f?g*h<i>j\x7f"
                   "k\x01l",
                   1);
    CHECK_EQ(gci_name(e, 0),
             std::string("01-GAFE-a__2f__b__3a__c__22__d__5c__e__7c__f__3f__g__2a__h__3c__i__3e__j__7f__k__01__l.gci"));
    e = make_entry("GP\x01"
                   "E",
                   "8P", "a*?\"<>|e", 1);
    CHECK_EQ(gci_name(e, 0), std::string("8P-GP__01__E-a__2a____3f____22____3c____3e____7c__e.gci"));

    // "__" becomes "__5f____5f__", left to right; a third '_' stays.
    e = make_entry("GAFE", "01", "a__b", 1);
    CHECK_EQ(gci_name(e, 0), std::string("01-GAFE-a__5f____5f__b.gci"));
    e = make_entry("GAFE", "01", "a___b", 1);
    CHECK_EQ(gci_name(e, 0), std::string("01-GAFE-a__5f____5f___b.gci"));
    e = make_entry("GAFE", "01", "a____b", 1);
    CHECK_EQ(gci_name(e, 0), std::string("01-GAFE-a__5f____5f____5f____5f__b.gci"));

    // A name of all 32 bytes, and one cut at a NUL with bytes after it.
    std::memset(e.file_name, 'z', SL_CARD_NAME_MAX_LEN);
    CHECK_EQ(gci_name(e, 0), "01-GAFE-" + std::string(32, 'z') + ".gci");
    std::memcpy(e.file_name, "ab\0cd", 5);
    CHECK_EQ(gci_name(e, 0), std::string("01-GAFE-ab.gci"));

    // Codes cut at a NUL.
    e = make_entry("GA\0E", "0\0", "save", 1);
    CHECK_EQ(gci_name(e, 0), std::string("0-GA-save.gci"));

    // Two files that take one name, as in Dolphin: a dash in the game code, and one in the name after a game code cut
    // at a NUL.
    const sl_card_dir_entry dashed = make_entry("CD-E", "01", "x", 1);
    const sl_card_dir_entry cut = make_entry("CD\0\0", "01", "E-x", 1);
    CHECK(!sl_card_dir_entry_same_file(&dashed, &cut));
    CHECK_EQ(gci_name(dashed, 0), std::string("01-CD-E-x.gci"));
    CHECK_EQ(gci_name(cut, 0), std::string("01-CD-E-x.gci"));

    // CP1252 decoded to UTF-8: 0xE9 is U+00E9, 0x80 U+20AC; 0x81 is undefined. On a Shift JIS card all three are
    // escaped.
    e = make_entry("GAFE", "01", "caf\xe9\x80\x81", 1);
    CHECK_EQ(gci_name(e, 0), std::string("01-GAFE-caf\xc3\xa9\xe2\x82\xac__81__.gci"));
    CHECK_EQ(gci_name(e, 1), std::string("01-GAFE-caf__e9____80____81__.gci"));

    // The longest name: 38 bytes of 6 each, two dashes and ".gci", 234 bytes and the NUL.
    std::memset(e.maker_code, 0x81, sizeof e.maker_code);
    std::memset(e.game_code, 0x81, sizeof e.game_code);
    std::memset(e.file_name, 0x81, SL_CARD_NAME_MAX_LEN);
    char name[SL_CARD_GCI_NAME_SIZE];
    size_t length = 0;
    CHECK(sl_card_gci_file_name(&e, 0, name, SL_CARD_GCI_NAME_SIZE - 1, &length) == SL_CARD_INVALID_ARGUMENT);
    CHECK_EQ(length, 234u);
    length = 0;
    REQUIRE(sl_card_gci_file_name(&e, 0, name, SL_CARD_GCI_NAME_SIZE, &length) == SL_CARD_OK);
    CHECK_EQ(length, 234u);
    std::string longest = "__81____81__-";
    for (int i = 0; i < 4; ++i)
        longest += "__81__";
    longest += "-";
    for (int i = 0; i < 32; ++i)
        longest += "__81__";
    CHECK_EQ(std::string(name), longest + ".gci");

    // Too small: the length still comes back.
    e = make_entry("GAFE", "01", "save", 1);
    length = 0;
    CHECK(sl_card_gci_file_name(&e, 0, name, 16, &length) == SL_CARD_INVALID_ARGUMENT);
    CHECK_EQ(length, 16u);
    CHECK(sl_card_gci_file_name(&e, 0, name, 17, &length) == SL_CARD_OK);
    CHECK(sl_card_gci_file_name(&e, 0, nullptr, 0, &length) == SL_CARD_INVALID_ARGUMENT);
    CHECK_EQ(length, 16u);
}

TEST_CASE("GCI, GCS and SAV files are read as Dolphin reads them") {
    sl_card_dir_entry e = make_entry("GAFE", "01", "DobutsunomoriP_MURA", 2);
    e.banner_format = 0x06;
    e.icon_address = 0x00001234;
    e.icon_formats = 0x0102;
    e.icon_speeds = 0x0304;
    e.permissions = SL_CARD_PERM_NO_COPY;
    e.copy_count = 7;
    e.first_block = 0x0105;
    e.comment_address = 0x00005678;
    const std::vector<uint8_t> blocks = file_blocks(2, 5);
    uint8_t entry_bytes[SL_CARD_DIR_ENTRY_SIZE];
    sl_card_dir_entry_encode(&e, entry_bytes);

    sl_card_dir_entry read;
    size_t offset = 0;
    std::vector<uint8_t> gci(entry_bytes, entry_bytes + sizeof entry_bytes);
    gci.insert(gci.end(), blocks.begin(), blocks.end());
    REQUIRE(sl_card_savefile_read(gci.data(), gci.size(), &read, &offset) == SL_CARD_OK);
    CHECK_EQ(offset, 64u);
    CHECK(std::memcmp(&read, &e, sizeof e) == 0);
    CHECK(std::memcmp(gci.data() + offset, blocks.data(), blocks.size()) == 0);

    // A GCS: "GCSAVE", the entry at 0x110 with the block count 1 its makers store, the blocks at 0x150.
    std::vector<uint8_t> gcs(0x150 + blocks.size());
    std::memcpy(gcs.data(), "GCSAVE", 6);
    std::memcpy(gcs.data() + 0x110, entry_bytes, sizeof entry_bytes);
    gcs[0x110 + 0x38] = 0x00;
    gcs[0x110 + 0x39] = 0x01;
    std::memcpy(gcs.data() + 0x150, blocks.data(), blocks.size());
    REQUIRE(sl_card_savefile_read(gcs.data(), gcs.size(), &read, &offset) == SL_CARD_OK);
    CHECK_EQ(offset, 0x150u);
    CHECK(std::memcmp(&read, &e, sizeof e) == 0);
    CHECK(std::memcmp(gcs.data() + offset, blocks.data(), blocks.size()) == 0);

    // A SAV: "DATELGC_SAVE", the entry at 0x80 with the bytes of each pair from 0x2C to 0x3E and at 0x06 swapped,
    // the blocks at 0xC0.
    std::vector<uint8_t> sav(0xc0 + blocks.size());
    std::memcpy(sav.data(), "DATELGC_SAVE", 12);
    std::memcpy(sav.data() + 0x80, entry_bytes, sizeof entry_bytes);
    constexpr size_t swapped[] = {0x06, 0x2c, 0x2e, 0x30, 0x32, 0x34, 0x36, 0x38, 0x3a, 0x3c, 0x3e};
    for (size_t p : swapped) {
        sav[0x80 + p] = entry_bytes[p + 1];
        sav[0x80 + p + 1] = entry_bytes[p];
    }
    CHECK_EQ(sav[0x80 + 0x38], 0x02); // the block count, little-end first
    CHECK_EQ(sav[0x80 + 0x39], 0x00);
    std::memcpy(sav.data() + 0xc0, blocks.data(), blocks.size());
    REQUIRE(sl_card_savefile_read(sav.data(), sav.size(), &read, &offset) == SL_CARD_OK);
    CHECK_EQ(offset, 0xc0u);
    CHECK(std::memcmp(&read, &e, sizeof e) == 0);
    CHECK(std::memcmp(sav.data() + offset, blocks.data(), blocks.size()) == 0);

    // Refused: a wrong magic, a SAV a block short, a size no format has.
    gcs[5] = 'F';
    CHECK(sl_card_savefile_read(gcs.data(), gcs.size(), &read, &offset) == SL_CARD_BAD_HEADER);
    CHECK(sl_card_savefile_read(sav.data(), sav.size() - block_size, &read, &offset) == SL_CARD_TRUNCATED);
    std::vector<uint8_t> odd(block_size + 100);
    CHECK(sl_card_savefile_read(odd.data(), odd.size(), &read, &offset) == SL_CARD_BAD_FILE);
    CHECK(sl_card_savefile_read(gci.data(), gci.size() - block_size, &read, &offset) == SL_CARD_TRUNCATED);
}

TEST_CASE("a file goes onto a card at the slot given") {
    std::vector<uint8_t> card = formatted(4);
    const sl_card_dir_entry a = make_entry("GAFE", "01", "a", 3);
    const sl_card_dir_entry b = make_entry("GAFE", "01", "b", 2);
    const std::vector<uint8_t> a_data = file_blocks(3, 1);
    const std::vector<uint8_t> b_data = file_blocks(2, 9);
    REQUIRE(sl_card_image_add_file_at(card.data(), card.size(), &a, a_data.data(), 5) == SL_CARD_OK);
    REQUIRE(sl_card_image_add_file_at(card.data(), card.size(), &b, b_data.data(), 2) == SL_CARD_OK);

    // Blocks as sl_card_image_add_file allocates them: 5 to 7, then 8 and 9.
    Opened image;
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->info.file_count, 2u);
    CHECK_EQ(image->info.free_blocks, 54u);
    sl_card_dir_entry e;
    REQUIRE(sl_card_image_entry(image, 5, &e) == SL_CARD_OK);
    CHECK(sl_card_dir_entry_same_file(&e, &a));
    CHECK_EQ(e.first_block, 5u);
    REQUIRE(sl_card_image_entry(image, 2, &e) == SL_CARD_OK);
    CHECK(sl_card_dir_entry_same_file(&e, &b));
    CHECK_EQ(e.first_block, 8u);
    for (uint32_t slot : {0u, 1u, 3u, 4u, 6u})
        CHECK(sl_card_image_entry(image, slot, &e) == SL_CARD_NOT_FOUND);
    std::vector<uint8_t> read(3 * block_size);
    REQUIRE(sl_card_image_read_file(image, 5, read.data(), read.size()) == SL_CARD_OK);
    CHECK(read == a_data);
    REQUIRE(sl_card_image_read_file(image, 2, read.data(), 2 * block_size) == SL_CARD_OK);
    CHECK(std::memcmp(read.data(), b_data.data(), b_data.size()) == 0);

    // A taken slot, the same file at a free one, and a slot past the directory.
    const sl_card_dir_entry c = make_entry("GAFE", "01", "c", 1);
    CHECK(sl_card_image_add_file_at(card.data(), card.size(), &c, b_data.data(), 5) == SL_CARD_EXISTS);
    CHECK(sl_card_image_add_file_at(card.data(), card.size(), &a, a_data.data(), 0) == SL_CARD_EXISTS);
    CHECK(sl_card_image_add_file_at(card.data(), card.size(), &c, b_data.data(), 127) == SL_CARD_INVALID_ARGUMENT);
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->info.file_count, 2u);
}

TEST_CASE("a formatted card opens empty, with every size's block count") {
    const struct {
        uint16_t mbits, blocks;
    } sizes[] = {{4, 59}, {8, 123}, {16, 251}, {32, 507}, {64, 1019}, {128, 2043}};
    for (const auto& size : sizes) {
        std::vector<uint8_t> card = formatted(size.mbits);
        Opened image;
        REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
        CHECK_EQ(image->info.size_mbits, size.mbits);
        CHECK_EQ(image->info.blocks, size.blocks);
        CHECK_EQ(image->info.free_blocks, size.blocks);
        CHECK_EQ(image->info.file_count, 0u);
        CHECK_EQ(image->info.serial[31], 31);
        // The card library's format: the backups carry counter 1, so they are current.
        CHECK_EQ(image->directory, 2u);
        CHECK_EQ(image->block_table, 4u);
    }

    sl_card_format_desc desc{};
    std::vector<uint8_t> card(16 * SL_CARD_MBIT_BYTES);
    CHECK(sl_card_image_format(card.data(), card.size(), &desc) == SL_CARD_OK); // 0 means 16 Mbit
    CHECK(sl_card_image_format(card.data(), card.size() - 1, &desc) == SL_CARD_TRUNCATED);
    desc.size_mbits = 12;
    CHECK(sl_card_image_format(card.data(), card.size(), &desc) == SL_CARD_INVALID_ARGUMENT);
    CHECK(sl_card_image_format(nullptr, 0, &desc) == SL_CARD_INVALID_ARGUMENT);
}

TEST_CASE("a card image's damage is found") {
    std::vector<uint8_t> card = formatted(4);
    Opened image;
    CHECK(image.open(card.data(), card.size() - 1) == SL_CARD_TRUNCATED);
    CHECK(image.open(card.data(), 4 * block_size) == SL_CARD_TRUNCATED);

    std::vector<uint8_t> bad = card;
    bad[0x22 + 1] ^= 1; // the size, without fixing the sum
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_HEADER);

    // One directory copy damaged: the other serves. Both: the card is unreadable.
    bad = card;
    bad[2 * block_size + 5] ^= 1;
    REQUIRE(image.open(bad.data(), bad.size()) == SL_CARD_OK);
    CHECK_EQ(image->directory, 1u);
    bad[1 * block_size + 5] ^= 1;
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_DIRECTORY);

    bad = card;
    bad[4 * block_size + 100] ^= 1;
    REQUIRE(image.open(bad.data(), bad.size()) == SL_CARD_OK);
    CHECK_EQ(image->block_table, 3u);
    bad[3 * block_size + 100] ^= 1;
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_BLOCK_TABLE);
}

TEST_CASE("files go onto a card and come back") {
    std::vector<uint8_t> card = formatted(4);
    const sl_card_dir_entry town = make_entry("GAFE", "01", "DobutsunomoriP_MURA", 3);
    const std::vector<uint8_t> town_data = file_blocks(3, 1);
    uint32_t slot = 99;
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &town, town_data.data(), &slot) == SL_CARD_OK);
    CHECK_EQ(slot, 0u);

    Opened image;
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    // The older copies took the change, one counter past the copies they replaced.
    CHECK_EQ(image->directory, 1u);
    CHECK_EQ(image->block_table, 3u);
    CHECK_EQ(be16(card, 1 * block_size + 0x1ffa), 2u);
    CHECK_EQ(be16(card, 3 * block_size + 4), 2u);
    CHECK_EQ(image->info.free_blocks, 56u);
    CHECK_EQ(image->info.file_count, 1u);
    CHECK_EQ(be16(card, 3 * block_size + 8), 7u); // the last block allocated

    sl_card_dir_entry e;
    REQUIRE(sl_card_image_entry(image, 0, &e) == SL_CARD_OK);
    CHECK(sl_card_dir_entry_same_file(&e, &town));
    CHECK_EQ(e.first_block, 5u);
    CHECK_EQ(e.time, town.time);
    CHECK(sl_card_image_entry(image, 1, &e) == SL_CARD_NOT_FOUND);
    CHECK(sl_card_image_entry(image, SL_CARD_MAX_FILES, &e) == SL_CARD_INVALID_ARGUMENT);

    std::vector<uint8_t> read(3 * block_size);
    CHECK(sl_card_image_read_file(image, 0, read.data(), read.size() - 1) == SL_CARD_INVALID_ARGUMENT);
    REQUIRE(sl_card_image_read_file(image, 0, read.data(), read.size()) == SL_CARD_OK);
    CHECK(read == town_data);

    // The same file again, and a second file after the first.
    CHECK(sl_card_image_add_file(card.data(), card.size(), &town, town_data.data(), &slot) == SL_CARD_EXISTS);
    const sl_card_dir_entry other = make_entry("GAFE", "01", "DobutsunomoriP_F_SAVE", 2);
    const std::vector<uint8_t> other_data = file_blocks(2, 9);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &other, other_data.data(), &slot) == SL_CARD_OK);
    CHECK_EQ(slot, 1u);
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->directory, 2u);
    REQUIRE(sl_card_image_entry(image, 1, &e) == SL_CARD_OK);
    CHECK_EQ(e.first_block, 8u);

    // Removing the first frees its blocks and slot; the next file still goes after the last block allocated.
    REQUIRE(sl_card_image_remove_file(card.data(), card.size(), 0) == SL_CARD_OK);
    CHECK(sl_card_image_remove_file(card.data(), card.size(), 0) == SL_CARD_NOT_FOUND);
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->info.free_blocks, 57u);
    CHECK_EQ(image->info.file_count, 1u);
    const sl_card_dir_entry third = make_entry("GAFE", "01", "third", 1);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &third, other_data.data(), &slot) == SL_CARD_OK);
    CHECK_EQ(slot, 0u);
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    REQUIRE(sl_card_image_entry(image, 0, &e) == SL_CARD_OK);
    CHECK_EQ(e.first_block, 10u);
    REQUIRE(sl_card_image_read_file(image, 1, read.data(), read.size()) == SL_CARD_OK);
    CHECK(std::memcmp(read.data(), other_data.data(), other_data.size()) == 0);
}

TEST_CASE("allocation wraps past the card's end and fills its gaps") {
    std::vector<uint8_t> card = formatted(4);
    const std::vector<uint8_t> data = file_blocks(59, 3);
    uint32_t slot;
    // Fill the card with files of 20, 20 and 19 blocks, free the first, then add one of 20.
    sl_card_dir_entry a = make_entry("GAFE", "01", "a", 20);
    sl_card_dir_entry b = make_entry("GAFE", "01", "b", 20);
    sl_card_dir_entry c = make_entry("GAFE", "01", "c", 19);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &a, data.data(), &slot) == SL_CARD_OK);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &b, data.data(), &slot) == SL_CARD_OK);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &c, data.data(), &slot) == SL_CARD_OK);
    const sl_card_dir_entry d = make_entry("GAFE", "01", "d", 1);
    CHECK(sl_card_image_add_file(card.data(), card.size(), &d, data.data(), &slot) == SL_CARD_NO_SPACE);
    REQUIRE(sl_card_image_remove_file(card.data(), card.size(), 0) == SL_CARD_OK);
    a = make_entry("GAFE", "01", "a2", 20);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &a, data.data() + block_size, &slot) == SL_CARD_OK);

    Opened image;
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->info.free_blocks, 0u);
    sl_card_dir_entry e;
    REQUIRE(sl_card_image_entry(image, 0, &e) == SL_CARD_OK);
    CHECK_EQ(e.first_block, 5u);
    std::vector<uint8_t> read(20 * block_size);
    REQUIRE(sl_card_image_read_file(image, 0, read.data(), read.size()) == SL_CARD_OK);
    CHECK(std::memcmp(read.data(), data.data() + block_size, read.size()) == 0);
}

TEST_CASE("a card's directory holds 127 files") {
    std::vector<uint8_t> card = formatted(16);
    const std::vector<uint8_t> data = file_blocks(1, 0);
    uint32_t slot = 0;
    for (int i = 0; i < 127; ++i) {
        const std::string name = "file" + std::to_string(i);
        const sl_card_dir_entry e = make_entry("GAFE", "01", name.c_str(), 1);
        REQUIRE(sl_card_image_add_file(card.data(), card.size(), &e, data.data(), &slot) == SL_CARD_OK);
        CHECK_EQ(slot, static_cast<uint32_t>(i));
    }
    const sl_card_dir_entry extra = make_entry("GAFE", "01", "extra", 1);
    CHECK(sl_card_image_add_file(card.data(), card.size(), &extra, data.data(), &slot) == SL_CARD_NO_ENTRY);
    Opened image;
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->info.file_count, 127u);
    CHECK_EQ(image->info.free_blocks, 251u - 127u);
}

TEST_CASE("a file whose chain is broken is damage") {
    std::vector<uint8_t> card = formatted(4);
    const sl_card_dir_entry e = make_entry("GAFE", "01", "f", 2);
    const std::vector<uint8_t> data = file_blocks(2, 0);
    REQUIRE(sl_card_image_add_file(card.data(), card.size(), &e, data.data(), nullptr) == SL_CARD_OK);
    Opened image;
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    const uint32_t table = image->block_table;
    const size_t link5 = table * block_size + 2 * 5;

    std::vector<uint8_t> bad = card;
    sl_store_be16(bad.data() + link5, 0xffff); // ends after one block of two
    reseal_table(bad, table);
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_FILE);
    sl_store_be16(bad.data() + link5, 5); // loops onto itself
    reseal_table(bad, table);
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_FILE);
    sl_store_be16(bad.data() + link5, 3); // into the system area
    reseal_table(bad, table);
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_FILE);
    sl_store_be16(bad.data() + link5, 64); // past the card's end
    reseal_table(bad, table);
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_FILE);
    sl_store_be16(bad.data() + link5, 6);
    sl_store_be16(bad.data() + link5 + 2, 7); // runs on past its length
    reseal_table(bad, table);
    CHECK(image.open(bad.data(), bad.size()) == SL_CARD_BAD_FILE);
}

TEST_CASE("the newer copy is the one whose signed counter is greater") {
    std::vector<uint8_t> card = formatted(4);
    Opened image;
    // Counters 0x7FFF and 0x8000: the console reads 0x8000 as -32768, so the 0x7FFF copy is current.
    sl_store_be16(card.data() + 1 * block_size + 0x1ffa, 0x7fff);
    sl_store_be16(card.data() + 2 * block_size + 0x1ffa, 0x8000);
    for (uint32_t which = 1; which <= 2; ++which) {
        uint8_t* dir = card.data() + which * block_size;
        uint16_t sum, inverse;
        sl_card_checksum(dir, 0x1ffc, &sum, &inverse);
        sl_store_be16(dir + 0x1ffc, sum);
        sl_store_be16(dir + 0x1ffe, inverse);
    }
    REQUIRE(image.open(card.data(), card.size()) == SL_CARD_OK);
    CHECK_EQ(image->directory, 1u);
}

TEST_CASE("card arguments are checked") {
    std::vector<uint8_t> card = formatted(4);
    const std::vector<uint8_t> data = file_blocks(1, 0);
    sl_card_dir_entry e = make_entry("GAFE", "01", "f", 0);
    CHECK(sl_card_image_add_file(card.data(), card.size(), &e, data.data(), nullptr) == SL_CARD_INVALID_ARGUMENT);
    e.block_count = 1;
    e.game_code[0] = 0xff;
    CHECK(sl_card_image_add_file(card.data(), card.size(), &e, data.data(), nullptr) == SL_CARD_INVALID_ARGUMENT);
    CHECK(sl_card_image_remove_file(card.data(), card.size(), SL_CARD_MAX_FILES) == SL_CARD_INVALID_ARGUMENT);
    CHECK(sl_card_image_open(nullptr, 0, nullptr) == SL_CARD_INVALID_ARGUMENT);
}

TEST_CASE("card results have descriptions") {
    for (int r = SL_CARD_OK; r <= SL_CARD_OUT_OF_MEMORY; ++r)
        CHECK(std::strcmp(sl_card_result_string(static_cast<sl_card_result>(r)), "unknown result") != 0);
    CHECK(std::strcmp(sl_card_result_string(static_cast<sl_card_result>(SL_CARD_OUT_OF_MEMORY + 1)),
                      "unknown result") == 0);
}

TEST_CASE("fmt/card/card.h compiles as C") { CHECK_EQ(sl_test_card_format_c(), 0); }
