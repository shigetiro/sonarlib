// SPDX-License-Identifier: GPL-3.0-or-later
// card_dolphin's inputs (card_dolphin.cmake), written through formats/card and kits/card:
//
//   card_fixtures gci <folder>   three GCIs of 1, 3 and 9 blocks: one.gci, three.gci and nine.gci
//   card_fixtures kit <folder>   the game's own writes, through kits/card on a file store in <folder> with core os
//
// Exits 0 when done and 1 when a call fails, naming it.
#include <sonar/fmt/card/card.h>
#include <sonar/kit/card/card.h>
#include <sonar/fs.h>
#include <sonar/save.h>
#include <sonar/os.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr uint8_t game[4] = {'G', 'S', 'L', 'E'};
constexpr uint8_t maker[2] = {'S', 'L'};

bool failed(const char* what) {
    std::fprintf(stderr, "card_fixtures: %s failed\n", what);
    return false;
}

sl_card_dir_entry entry(const char* name, uint16_t blocks) {
    sl_card_dir_entry e{};
    std::memcpy(e.game_code, game, 4);
    std::memcpy(e.maker_code, maker, 2);
    e.reserved0 = 0xFF;
    std::memcpy(e.file_name, name, std::strlen(name));
    e.icon_address = SL_CARD_ADDRESS_NONE;
    e.first_block = 5; // as an export of a card holding only this file gives it
    e.block_count = blocks;
    e.reserved1 = 0xFFFF;
    e.comment_address = SL_CARD_ADDRESS_NONE;
    return e;
}

// A file's bytes: a pattern of its seed, with the comment's two lines at its comment address.
std::vector<uint8_t> file_bytes(const sl_card_dir_entry& e, uint8_t seed, const char* line1, const char* line2) {
    std::vector<uint8_t> bytes(size_t{e.block_count} * SL_CARD_BLOCK_SIZE);
    for (size_t i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<uint8_t>(seed + i * 7 + i / SL_CARD_BLOCK_SIZE);
    if (e.comment_address != SL_CARD_ADDRESS_NONE) {
        std::memset(&bytes[e.comment_address], 0, 64);
        std::memcpy(&bytes[e.comment_address], line1, std::strlen(line1));
        std::memcpy(&bytes[e.comment_address + 32], line2, std::strlen(line2));
    }
    return bytes;
}

bool write_file(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return failed(path.c_str());
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    return std::fclose(file) == 0 && written ? true : failed(path.c_str());
}

bool write_gci(const std::string& path, const sl_card_dir_entry& e, const std::vector<uint8_t>& blocks) {
    std::vector<uint8_t> gci(SL_CARD_GCI_HEADER_SIZE);
    sl_card_dir_entry_encode(&e, gci.data());
    gci.insert(gci.end(), blocks.begin(), blocks.end());
    return write_file(path, gci);
}

// Names with '/', ':', "__" and 0x01, none a file Dolphin rebinds; their comments, icons and permissions differ.
bool write_gcis(const std::string& folder) {
    // One block: a comment and no graphics, public, at the start of 2003.
    sl_card_dir_entry one = entry("path/to:one", 1);
    one.time = 94694400; // 2003-01-01 00:00:00
    one.permissions = SL_CARD_PERM_PUBLIC;
    one.comment_address = 0;
    // Three blocks: a C8 banner and one RGB5A3 icon before the comment, not to be copied, copied twice.
    sl_card_dir_entry three = entry("three__blocks", 3);
    three.time = 126230400; // 2004-01-01 00:00:00
    three.banner_format = SL_CARD_GRAPHIC_C8;
    three.icon_address = 0x40;
    three.icon_formats = SL_CARD_GRAPHIC_RGB5A3;
    three.icon_speeds = 3;
    three.permissions = SL_CARD_PERM_PUBLIC | SL_CARD_PERM_NO_COPY;
    three.copy_count = 2;
    three.comment_address = 0x2000;
    // Nine blocks: two C8 icons bouncing and no banner, not to be moved, its comment in the third block.
    sl_card_dir_entry nine = entry("ctl\x01name", 9);
    nine.time = 157852800; // 2005-01-01 00:00:00
    nine.banner_format = SL_CARD_ANIM_BOUNCE;
    nine.icon_address = 0;
    nine.icon_formats = SL_CARD_GRAPHIC_C8 | SL_CARD_GRAPHIC_C8 << 2;
    nine.icon_speeds = 1 | 2 << 2;
    nine.permissions = SL_CARD_PERM_NO_MOVE;
    nine.copy_count = 7;
    nine.comment_address = 0x4000;
    return write_gci(folder + "/one.gci", one, file_bytes(one, 0x10, "Sonar fixtures", "one block")) &&
           write_gci(folder + "/three.gci", three, file_bytes(three, 0x30, "Sonar fixtures", "three blocks")) &&
           write_gci(folder + "/nine.gci", nine, file_bytes(nine, 0x90, "Sonar fixtures", "nine blocks"));
}

bool ready(int32_t result, const char* what) { return result == SL_MEMCARD_READY ? true : failed(what); }

// Card A: a file created, written a block at a time, given its graphics and comment, and renamed. Card B: formatted,
// then three files made and the middle one deleted.
bool game_writes() {
    sl_memcard_file file{};
    if (!ready(sl_memcard_create(0, "made", 3 * SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), "create"))
        return false;
    sl_card_dir_entry graphics = entry("made", 3);
    graphics.banner_format = SL_CARD_GRAPHIC_RGB5A3;
    graphics.icon_address = 0x40;
    graphics.icon_formats = SL_CARD_GRAPHIC_RGB5A3;
    graphics.icon_speeds = 2;
    graphics.comment_address = 0;
    const std::vector<uint8_t> bytes = file_bytes(graphics, 0x55, "Sonar fixtures", "the game's writes");
    for (uint32_t block = 0; block < 3; ++block) {
        if (!ready(sl_memcard_write(&file, &bytes[block * SL_CARD_BLOCK_SIZE], SL_CARD_BLOCK_SIZE,
                                    block * SL_CARD_BLOCK_SIZE, nullptr, nullptr),
                   "write"))
            return false;
    }
    if (!ready(sl_memcard_set_graphics(0, file.file_no, &graphics, nullptr, nullptr), "set_graphics") ||
        !ready(sl_memcard_rename(0, "made", "made/renamed", nullptr, nullptr), "rename"))
        return false;

    if (!ready(sl_memcard_format(1, nullptr, nullptr), "format"))
        return false;
    const char* const names[] = {"first", "middle", "last"};
    const uint32_t sizes[] = {2, 1, 4};
    for (uint32_t i = 0; i < 3; ++i) {
        sl_memcard_file made{};
        const std::vector<uint8_t> block =
            file_bytes(entry(names[i], 1), static_cast<uint8_t>(0xA0 + i), "Sonar fixtures", names[i]);
        if (!ready(sl_memcard_create(1, names[i], sizes[i] * SL_CARD_BLOCK_SIZE, &made, nullptr, nullptr), "create") ||
            !ready(sl_memcard_write(&made, block.data(), SL_CARD_BLOCK_SIZE, 0, nullptr, nullptr), "write"))
            return false;
    }
    return ready(sl_memcard_delete(1, "middle", nullptr, nullptr), "delete");
}

uint64_t fixed_time(void*) { return 0; }

// Core os started deterministically at a fixed time, the store in `folder`, and both slots' cards, card-a and
// card-b, put in and mounted for the game above.
bool run_kit(const std::string& folder) {
    sl_os_desc os{};
    sl_os_calendar start{};
    start.year = 2006;
    start.month = 7;
    start.day = 8;
    start.hour = 9;
    start.minute = 10;
    start.second = 11;
    os.deterministic = 1;
    os.time_fn = fixed_time;
    os.start_calendar = &start;
    if (sl_os_start(&os) != SL_OK)
        return failed("sl_os_start");
    sl_os_thread self{};
    sl_os_thread_desc thread{};
    thread.name = "card-fixtures";
    const bool attached = sl_os_thread_attach(&thread, &self) == SL_OK;
    sl_fs_desc fs{};
    fs.io_threads = 1;
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    const bool fs_ok = attached && sl_fs_init(&fs) == SL_OK;
    const sl_mount_desc mount{.name = "saves",
                              .host_path = folder.c_str(),
                              .flags = SL_MOUNT_WRITABLE | SL_MOUNT_CREATE,
                              .importer = nullptr,
                              .importer_version = 0};
    sl_mount mounted{};
    sl_save_store_desc store_desc{};
    store_desc.path = "saves:";
    sl_save_store store{};
    const bool store_ok =
        fs_ok && sl_fs_mount(&mount, &mounted) == SL_OK && sl_save_store_open(&store_desc, &store) == SL_OK;
    sl_memcard_desc desc{};
    desc.store = store;
    std::memcpy(desc.game_code, game, 4);
    std::memcpy(desc.maker_code, maker, 2);
    const bool kit_ok = store_ok && sl_memcard_init(&desc) == SL_OK;
    const sl_memcard_card_desc card_a{.name = "card-a", .size_mbits = 0};
    const sl_memcard_card_desc card_b{.name = "card-b", .size_mbits = 0};
    const bool done = kit_ok && sl_memcard_insert(0, &card_a) == SL_OK && sl_memcard_insert(1, &card_b) == SL_OK &&
                      ready(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), "mount") &&
                      ready(sl_memcard_mount(1, nullptr, nullptr, nullptr, nullptr), "mount") && game_writes();
    if (kit_ok)
        sl_memcard_shutdown();
    if (store.id)
        sl_save_store_close(store);
    if (fs_ok)
        sl_fs_shutdown();
    if (attached)
        sl_os_thread_exit(nullptr);
    sl_os_stop();
    return done ? true : failed("the kit's run");
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "gci") == 0)
        return write_gcis(argv[2]) ? 0 : 1;
    if (argc == 3 && std::strcmp(argv[1], "kit") == 0)
        return run_kit(argv[2]) ? 0 : 1;
    std::fputs("usage: card_fixtures gci <folder> | kit <folder>\n", stderr);
    return 2;
}
