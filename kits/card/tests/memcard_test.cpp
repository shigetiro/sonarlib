// The virtual memory card: the card library's results and their order, callbacks in interrupt context at the next
// dispatch, files reached by owner and permission, and every change in the save store, where a card read back is the
// card written.
#include <sonar/card/memcard.h>
#include <sonar/os.h>

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" int sl_test_card_memcard_c(void);

namespace {

constexpr uint8_t game[4] = {'G', 'A', 'F', 'E'};
constexpr uint8_t maker[2] = {'0', '1'};

struct Completion {
    uint32_t slot;
    int32_t result;
    bool in_interrupt;
};

void record(void* user, uint32_t slot, int32_t result) {
    static_cast<std::vector<Completion>*>(user)->push_back({slot, result, sl_os_irq_active() != 0});
}

// Core os started deterministically with the test's thread a game thread, a memory store, and the kit started for
// the game above, for one case.
struct Boot {
    explicit Boot(bool with_store = true, uint16_t encoding = 0) {
        sl_os_desc desc{};
        sl_os_calendar start{};
        desc.deterministic = 1;
        desc.time_fn = [](void* user) { return static_cast<std::atomic<uint64_t>*>(user)->load(); };
        desc.time_user = &ns;
        start.year = 2000;
        start.month = 1;
        start.day = 1;
        desc.start_calendar = &start;
        started = sl_os_start(&desc) == SL_OK;
        sl_os_thread_desc thread{};
        thread.name = "test-main";
        attached = started && sl_os_thread_attach(&thread, &self) == SL_OK;
        if (with_store) {
            sl_save_store_desc store_desc{};
            store_desc.flags = SL_SAVE_STORE_MEMORY | SL_SAVE_STORE_NO_BACKUPS;
            store_ok = sl_save_store_open(&store_desc, &store) == SL_OK;
        }
        kit_ok = attached && start_kit(encoding) == SL_OK;
    }
    ~Boot() {
        sl_memcard_shutdown();
        if (store.id)
            sl_save_store_close(store);
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
    }
    Boot(const Boot&) = delete;
    Boot& operator=(const Boot&) = delete;

    sl_result start_kit(uint16_t encoding) {
        sl_memcard_desc desc{};
        desc.store = store;
        std::memcpy(desc.game_code, game, 4);
        std::memcpy(desc.maker_code, maker, 2);
        desc.encoding = encoding;
        return sl_memcard_init(&desc);
    }
    // Restarts the kit on the same store, as the next run of the game.
    sl_result restart(uint16_t encoding = 0) {
        sl_memcard_shutdown();
        return start_kit(encoding);
    }

    // Inserts and mounts a card, without callbacks.
    bool mount(uint32_t slot = 0, const char* name = "card-a", uint16_t mbits = 0) {
        sl_memcard_card_desc card{name, mbits};
        return sl_memcard_insert(slot, &card) == SL_OK &&
               sl_memcard_mount(slot, record, &detached, nullptr, nullptr) == SL_MEMCARD_READY;
    }

    void dispatch() { sl_os_irq_dispatch(); }
    void set_seconds(uint64_t seconds) { ns.store(seconds * 1000000000u); }

    bool has_save(const char* name) {
        sl_save save;
        if (sl_save_load(store, name, &save, nullptr) != SL_OK)
            return false;
        sl_save_release(save);
        return true;
    }

    void put_section(const char* name, const char* section, const void* data, size_t size) {
        const sl_save_section s{section, 1, data, size};
        sl_save_write_desc write{};
        write.name = name;
        write.sections = &s;
        write.section_count = 1;
        REQUIRE_EQ(sl_save_write(store, &write), SL_OK);
    }

    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    sl_save_store store{0};
    bool started = false;
    bool attached = false;
    bool store_ok = false;
    bool kit_ok = false;
    std::vector<Completion> done;
    std::vector<Completion> detached;
};

// A GCI of another game's file of `blocks` blocks, each block's bytes its index.
std::vector<uint8_t> foreign_gci(const char* name, uint8_t permissions, uint16_t blocks) {
    sl_card_dir_entry entry{};
    std::memcpy(entry.game_code, "GMPE", 4);
    std::memcpy(entry.maker_code, "8P", 2);
    entry.reserved0 = 0xff;
    std::memcpy(entry.file_name, name, std::strlen(name));
    entry.icon_address = SL_CARD_ADDRESS_NONE;
    entry.comment_address = SL_CARD_ADDRESS_NONE;
    entry.permissions = permissions;
    entry.first_block = 5;
    entry.block_count = blocks;
    entry.reserved1 = 0xffff;
    std::vector<uint8_t> gci(SL_CARD_GCI_HEADER_SIZE + size_t{blocks} * SL_CARD_BLOCK_SIZE);
    sl_card_dir_entry_encode(&entry, gci.data());
    for (uint16_t b = 0; b < blocks; ++b)
        std::memset(gci.data() + SL_CARD_GCI_HEADER_SIZE + size_t{b} * SL_CARD_BLOCK_SIZE, b, SL_CARD_BLOCK_SIZE);
    return gci;
}

} // namespace

TEST_CASE("a new card is formatted into the store, probed, mounted and measured") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    CHECK_EQ(sl_memcard_get_result(0), SL_MEMCARD_NO_CARD);
    CHECK_EQ(sl_memcard_probe(0, nullptr, nullptr), SL_MEMCARD_NO_CARD);
    CHECK_EQ(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_NO_CARD);
    CHECK_EQ(sl_memcard_probe(2, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);

    sl_memcard_card_desc card{"card-a", 0};
    REQUIRE_EQ(sl_memcard_insert(0, &card), SL_OK);
    CHECK(boot.has_save("card-a"));
    CHECK_EQ(sl_memcard_insert(0, &card), SL_ERROR_BUSY);
    CHECK_EQ(sl_memcard_insert(1, &card), SL_ERROR_BUSY); // one card, one slot
    sl_memcard_card_desc bad{"Card A", 0};
    CHECK_EQ(sl_memcard_insert(1, &bad), SL_ERROR_INVALID_ARGUMENT);
    sl_memcard_card_desc odd_size{"card-b", 12};
    CHECK_EQ(sl_memcard_insert(1, &odd_size), SL_ERROR_INVALID_ARGUMENT);

    uint32_t mbits = 0, sector = 0;
    CHECK_EQ(sl_memcard_probe(0, &mbits, &sector), SL_MEMCARD_READY);
    CHECK_EQ(mbits, 16u);
    CHECK_EQ(sector, SL_CARD_BLOCK_SIZE);
    // Probing needs no mount; everything else does.
    CHECK_EQ(sl_memcard_free_space(0, nullptr, nullptr), SL_MEMCARD_NO_CARD);
    CHECK_EQ(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_check(0, nullptr, nullptr), SL_MEMCARD_READY);
    uint32_t bytes = 0, files = 0;
    CHECK_EQ(sl_memcard_free_space(0, &bytes, &files), SL_MEMCARD_READY);
    CHECK_EQ(bytes, 251u * SL_CARD_BLOCK_SIZE);
    CHECK_EQ(files, 127u);
    CHECK_EQ(sl_memcard_unmount(0), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_free_space(0, nullptr, nullptr), SL_MEMCARD_NO_CARD);

    sl_memcard_card_desc big{"card-b", 128};
    REQUIRE_EQ(sl_memcard_insert(1, &big), SL_OK);
    REQUIRE_EQ(sl_memcard_mount(1, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_free_space(1, &bytes, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(bytes, 2043u * SL_CARD_BLOCK_SIZE);
}

TEST_CASE("a file is created, written, read and found again on the card the store gives back") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    REQUIRE(boot.mount());
    boot.set_seconds(100);
    sl_memcard_file file{};
    REQUIRE_EQ(sl_memcard_create(0, "Animal Crossing", 2 * SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr),
               SL_MEMCARD_READY);
    CHECK_EQ(file.slot, 0u);
    CHECK_EQ(file.file_no, 0u);
    CHECK_EQ(file.length, 2 * SL_CARD_BLOCK_SIZE);
    CHECK(boot.has_save("card-a-f000"));

    std::vector<uint8_t> block(SL_CARD_BLOCK_SIZE);
    CHECK_EQ(sl_memcard_read(&file, block.data(), SL_MEMCARD_READ_SIZE, 0, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(block[0], 0xff);
    CHECK_EQ(block[SL_MEMCARD_READ_SIZE - 1], 0xff);

    sl_card_dir_entry entry{};
    REQUIRE_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_READY);
    CHECK(std::memcmp(entry.game_code, game, 4) == 0);
    CHECK(std::memcmp(entry.maker_code, maker, 2) == 0);
    CHECK(std::strncmp(reinterpret_cast<const char*>(entry.file_name), "Animal Crossing", SL_CARD_NAME_MAX) == 0);
    CHECK_EQ(entry.permissions, SL_CARD_PERM_PUBLIC);
    CHECK_EQ(entry.block_count, 2);
    CHECK_EQ(entry.first_block, 0);
    CHECK_EQ(entry.time, 100u);
    CHECK_EQ(entry.icon_address, SL_CARD_ADDRESS_NONE);
    CHECK_EQ(entry.comment_address, SL_CARD_ADDRESS_NONE);
    CHECK_EQ(entry.reserved0, 0xff);
    CHECK_EQ(entry.reserved1, 0xffff);

    boot.set_seconds(250);
    for (size_t i = 0; i < block.size(); ++i)
        block[i] = static_cast<uint8_t>(i * 7);
    CHECK_EQ(sl_memcard_write(&file, block.data(), SL_CARD_BLOCK_SIZE, SL_CARD_BLOCK_SIZE, nullptr, nullptr),
             SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_READY);
    CHECK_EQ(entry.time, 250u);
    uint32_t bytes = 0, files = 0;
    CHECK_EQ(sl_memcard_free_space(0, &bytes, &files), SL_MEMCARD_READY);
    CHECK_EQ(bytes, 249u * SL_CARD_BLOCK_SIZE);
    CHECK_EQ(files, 126u);

    // The file's save is its GCI.
    sl_save save;
    REQUIRE_EQ(sl_save_load(boot.store, "card-a-f000", &save, nullptr), SL_OK);
    sl_save_section section;
    REQUIRE_EQ(sl_save_find_section(save, "card.gci", &section), SL_OK);
    sl_card_dir_entry stored{};
    CHECK_EQ(sl_card_gci_read(section.data, section.size, &stored), SL_CARD_OK);
    CHECK_EQ(stored.time, 250u);
    CHECK(std::memcmp(static_cast<const uint8_t*>(section.data) + SL_CARD_GCI_HEADER_SIZE + SL_CARD_BLOCK_SIZE,
                      block.data(), SL_CARD_BLOCK_SIZE) == 0);
    sl_save_release(save);

    // Ejected and inserted again, after the game restarts, the card holds the same file.
    sl_memcard_eject(0);
    CHECK_EQ(sl_memcard_get_result(0), SL_MEMCARD_NO_CARD);
    CHECK_EQ(sl_memcard_open(0, "Animal Crossing", &file), SL_MEMCARD_NO_CARD);
    REQUIRE_EQ(boot.restart(), SL_OK);
    REQUIRE(boot.mount());
    sl_memcard_file again{};
    REQUIRE_EQ(sl_memcard_open(0, "Animal Crossing", &again), SL_MEMCARD_READY);
    CHECK_EQ(again.file_no, 0u);
    CHECK_EQ(again.length, 2 * SL_CARD_BLOCK_SIZE);
    std::vector<uint8_t> read(SL_CARD_BLOCK_SIZE);
    CHECK_EQ(sl_memcard_read(&again, read.data(), SL_CARD_BLOCK_SIZE, SL_CARD_BLOCK_SIZE, nullptr, nullptr),
             SL_MEMCARD_READY);
    CHECK(read == block);
    CHECK_EQ(sl_memcard_free_space(0, &bytes, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(bytes, 249u * SL_CARD_BLOCK_SIZE);
}

TEST_CASE("a call given a callback returns at once and completes at the next dispatch in interrupt context") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    sl_memcard_card_desc card{"card-a", 0};
    REQUIRE_EQ(sl_memcard_insert(1, &card), SL_OK);
    CHECK_EQ(sl_memcard_mount(1, nullptr, nullptr, record, &boot.done), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_get_result(1), SL_MEMCARD_BUSY);
    CHECK_EQ(sl_memcard_create(1, "save", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_BUSY);
    CHECK_EQ(sl_memcard_unmount(1), SL_MEMCARD_BUSY);
    CHECK(boot.done.empty());
    boot.dispatch();
    REQUIRE_EQ(boot.done.size(), 1u);
    CHECK_EQ(boot.done[0].slot, 1u);
    CHECK_EQ(boot.done[0].result, SL_MEMCARD_READY);
    CHECK(boot.done[0].in_interrupt);
    CHECK_EQ(sl_memcard_get_result(1), SL_MEMCARD_READY);

    sl_memcard_file file{};
    CHECK_EQ(sl_memcard_create(1, "save", SL_CARD_BLOCK_SIZE, &file, record, &boot.done), SL_MEMCARD_READY);
    // The work is done when the call returns; only the callback waits.
    CHECK_EQ(file.length, SL_CARD_BLOCK_SIZE);
    CHECK(boot.has_save("card-a-f000"));
    boot.dispatch();
    REQUIRE_EQ(boot.done.size(), 2u);
    CHECK_EQ(boot.done[1].result, SL_MEMCARD_READY);

    // An error that keeps a call from starting is returned and never called back.
    CHECK_EQ(sl_memcard_create(1, "save", SL_CARD_BLOCK_SIZE, nullptr, record, &boot.done), SL_MEMCARD_EXIST);
    CHECK_EQ(sl_memcard_get_result(1), SL_MEMCARD_EXIST);
    boot.dispatch();
    CHECK_EQ(boot.done.size(), 2u);

    // A mount that finds a wrong encoding starts, and calls back with it.
    sl_memcard_eject(1);
    REQUIRE_EQ(boot.restart(1), SL_OK);
    REQUIRE_EQ(sl_memcard_insert(1, &card), SL_OK);
    CHECK_EQ(sl_memcard_mount(1, nullptr, nullptr, record, &boot.done), SL_MEMCARD_READY);
    boot.dispatch();
    REQUIRE_EQ(boot.done.size(), 3u);
    CHECK_EQ(boot.done[2].result, SL_MEMCARD_ENCODING);
    CHECK_EQ(sl_memcard_get_result(1), SL_MEMCARD_ENCODING);
    // Mounted all the same; formatting takes the console's encoding.
    CHECK_EQ(sl_memcard_format(1, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_open(1, "save", nullptr), SL_MEMCARD_NO_FILE);
    CHECK(!boot.has_save("card-a-f000"));
    sl_memcard_eject(1);
    REQUIRE_EQ(sl_memcard_insert(1, &card), SL_OK);
    CHECK_EQ(sl_memcard_mount(1, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
}

TEST_CASE("arguments and space are checked in the card library's order") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    REQUIRE(boot.mount(0, "small", 4)); // 59 data blocks
    const char long_name[] = "a name of thirty-three characters";
    static_assert(sizeof long_name == 34);
    CHECK_EQ(sl_memcard_create(0, long_name, 0, nullptr, nullptr, nullptr), SL_MEMCARD_NAME_TOO_LONG);
    CHECK_EQ(sl_memcard_create(0, "a", 0, nullptr, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    CHECK_EQ(sl_memcard_create(0, "a", 100, nullptr, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    CHECK_EQ(sl_memcard_create(0, "a", 60 * SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr),
             SL_MEMCARD_INSUFFICIENT_SPACE);
    sl_memcard_file file{};
    CHECK_EQ(sl_memcard_create(0, "a", 59 * SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), SL_MEMCARD_READY);
    // A full card still says EXIST first.
    CHECK_EQ(sl_memcard_create(0, "a", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_EXIST);
    CHECK_EQ(sl_memcard_create(0, "b", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_INSUFFICIENT_SPACE);
    // A name of exactly 32 bytes fits.
    CHECK_EQ(sl_memcard_open(0, "abcdefghijklmnopqrstuvwxyz012345", nullptr), SL_MEMCARD_NO_FILE);
    CHECK_EQ(sl_memcard_open(0, long_name, nullptr), SL_MEMCARD_NO_FILE);

    uint8_t buffer[SL_CARD_BLOCK_SIZE] = {};
    CHECK_EQ(sl_memcard_read(&file, buffer, 100, 0, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    CHECK_EQ(sl_memcard_read(&file, buffer, SL_MEMCARD_READ_SIZE, 1, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    CHECK_EQ(sl_memcard_read(&file, buffer, SL_MEMCARD_READ_SIZE, 59 * SL_CARD_BLOCK_SIZE, nullptr, nullptr),
             SL_MEMCARD_LIMIT);
    CHECK_EQ(sl_memcard_read(&file, buffer, SL_MEMCARD_READ_SIZE, 59 * SL_CARD_BLOCK_SIZE - SL_MEMCARD_READ_SIZE,
                             nullptr, nullptr),
             SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_write(&file, buffer, SL_MEMCARD_READ_SIZE, 0, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    CHECK_EQ(sl_memcard_write(&file, buffer, SL_CARD_BLOCK_SIZE, 59 * SL_CARD_BLOCK_SIZE, nullptr, nullptr),
             SL_MEMCARD_LIMIT);
    CHECK_EQ(sl_memcard_read(&file, nullptr, 0, 0, nullptr, nullptr), SL_MEMCARD_READY);
    sl_memcard_file gone{0, 5, SL_CARD_BLOCK_SIZE};
    CHECK_EQ(sl_memcard_read(&gone, buffer, SL_MEMCARD_READ_SIZE, 0, nullptr, nullptr), SL_MEMCARD_NO_FILE);
    sl_memcard_file out_of_range{0, 127, SL_CARD_BLOCK_SIZE};
    CHECK_EQ(sl_memcard_read(&out_of_range, buffer, SL_MEMCARD_READ_SIZE, 0, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    CHECK_EQ(sl_memcard_get_result(0), SL_MEMCARD_FATAL_ERROR);

    // Every directory slot used.
    REQUIRE(boot.mount(1, "big", 128));
    char name[8];
    for (int i = 0; i < 127; ++i) {
        std::snprintf(name, sizeof name, "f%d", i);
        REQUIRE_EQ(sl_memcard_create(1, name, SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    }
    CHECK_EQ(sl_memcard_create(1, "more", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_NO_ENTRY);
    uint32_t files = 1;
    CHECK_EQ(sl_memcard_free_space(1, nullptr, &files), SL_MEMCARD_READY);
    CHECK_EQ(files, 0u);
    CHECK_EQ(sl_memcard_delete(1, "f40", nullptr, nullptr), SL_MEMCARD_READY);
    CHECK(!boot.has_save("big-f040"));
    CHECK_EQ(sl_memcard_create(1, "more", SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(file.file_no, 40u);
}

TEST_CASE("another game's file is reached by slot, and only read, and only when public") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    const std::vector<uint8_t> shared = foreign_gci("party", SL_CARD_PERM_PUBLIC, 2);
    const std::vector<uint8_t> secret = foreign_gci("secret", 0, 1);
    boot.put_section("card-a-f003", "card.gci", shared.data(), shared.size());
    boot.put_section("card-a-f007", "card.gci", secret.data(), secret.size());
    REQUIRE(boot.mount());

    CHECK_EQ(sl_memcard_open(0, "party", nullptr), SL_MEMCARD_NO_FILE);
    sl_memcard_file file{};
    REQUIRE_EQ(sl_memcard_open_slot(0, 3, &file), SL_MEMCARD_READY);
    CHECK_EQ(file.length, 2 * SL_CARD_BLOCK_SIZE);
    uint8_t buffer[SL_CARD_BLOCK_SIZE];
    CHECK_EQ(sl_memcard_read(&file, buffer, SL_MEMCARD_READ_SIZE, SL_CARD_BLOCK_SIZE, nullptr, nullptr),
             SL_MEMCARD_READY);
    CHECK_EQ(buffer[0], 1);
    sl_card_dir_entry entry{};
    REQUIRE_EQ(sl_memcard_get_entry(0, 3, &entry), SL_MEMCARD_READY);
    CHECK_EQ(entry.first_block, 5); // as its GCI had it
    CHECK_EQ(sl_memcard_write(&file, buffer, SL_CARD_BLOCK_SIZE, 0, nullptr, nullptr), SL_MEMCARD_NO_PERMISSION);
    CHECK_EQ(sl_memcard_delete_slot(0, 3, nullptr, nullptr), SL_MEMCARD_NO_PERMISSION);
    CHECK_EQ(sl_memcard_set_permissions(0, 3, 0, nullptr, nullptr), SL_MEMCARD_NO_PERMISSION);
    CHECK_EQ(sl_memcard_set_graphics(0, 3, &entry, nullptr, nullptr), SL_MEMCARD_NO_PERMISSION);

    CHECK_EQ(sl_memcard_open_slot(0, 7, &file), SL_MEMCARD_NO_PERMISSION);
    CHECK_EQ(sl_memcard_get_entry(0, 7, &entry), SL_MEMCARD_NO_PERMISSION);
    CHECK_EQ(sl_memcard_open_slot(0, 1, &file), SL_MEMCARD_NO_FILE);
    CHECK_EQ(sl_memcard_open_slot(0, 127, &file), SL_MEMCARD_FATAL_ERROR);

    // Their blocks count, and the first free slot is taken around them; the same name is the game's own file.
    uint32_t bytes = 0, files = 0;
    CHECK_EQ(sl_memcard_free_space(0, &bytes, &files), SL_MEMCARD_READY);
    CHECK_EQ(bytes, 248u * SL_CARD_BLOCK_SIZE);
    CHECK_EQ(files, 125u);
    CHECK_EQ(sl_memcard_create(0, "party", SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(file.file_no, 0u);
}

TEST_CASE("files are renamed, deleted and given graphics, entries and permissions") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    REQUIRE(boot.mount());
    sl_memcard_file file{};
    REQUIRE_EQ(sl_memcard_create(0, "one", SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), SL_MEMCARD_READY);
    REQUIRE_EQ(sl_memcard_create(0, "two", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_READY);

    CHECK_EQ(sl_memcard_rename(0, "one", "two", nullptr, nullptr), SL_MEMCARD_EXIST);
    CHECK_EQ(sl_memcard_rename(0, "one", "one", nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_rename(0, "none", "three", nullptr, nullptr), SL_MEMCARD_NO_FILE);
    CHECK_EQ(sl_memcard_rename(0, "one", "a name of thirty-three characters", nullptr, nullptr),
             SL_MEMCARD_NAME_TOO_LONG);
    boot.set_seconds(30);
    CHECK_EQ(sl_memcard_rename(0, "one", "three", nullptr, nullptr), SL_MEMCARD_READY);
    sl_memcard_file renamed{};
    CHECK_EQ(sl_memcard_open(0, "one", nullptr), SL_MEMCARD_NO_FILE);
    REQUIRE_EQ(sl_memcard_open(0, "three", &renamed), SL_MEMCARD_READY);
    CHECK_EQ(renamed.file_no, file.file_no);

    sl_card_dir_entry graphics{};
    graphics.banner_format = SL_CARD_GRAPHIC_RGB5A3;
    graphics.icon_address = 0;
    graphics.icon_formats = SL_CARD_GRAPHIC_C8;
    graphics.icon_speeds = 3;
    graphics.comment_address = SL_CARD_BLOCK_SIZE - 64;
    graphics.permissions = 0; // ignored
    boot.set_seconds(40);
    CHECK_EQ(sl_memcard_set_graphics(0, 0, &graphics, nullptr, nullptr), SL_MEMCARD_READY);
    sl_card_dir_entry entry{};
    REQUIRE_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_READY);
    CHECK_EQ(entry.banner_format, SL_CARD_GRAPHIC_RGB5A3);
    CHECK_EQ(entry.icon_address, 0u);
    CHECK_EQ(entry.icon_formats, SL_CARD_GRAPHIC_C8);
    CHECK_EQ(entry.icon_speeds, 3);
    CHECK_EQ(entry.comment_address, SL_CARD_BLOCK_SIZE - 64);
    CHECK_EQ(entry.permissions, SL_CARD_PERM_PUBLIC);
    CHECK_EQ(entry.time, 40u);
    graphics.comment_address = SL_CARD_BLOCK_SIZE - 63;
    CHECK_EQ(sl_memcard_set_graphics(0, 0, &graphics, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);
    graphics.comment_address = SL_CARD_ADDRESS_NONE;
    graphics.icon_address = SL_MEMCARD_READ_SIZE;
    CHECK_EQ(sl_memcard_set_graphics(0, 0, &graphics, nullptr, nullptr), SL_MEMCARD_FATAL_ERROR);

    CHECK_EQ(sl_memcard_set_permissions(0, 0, SL_CARD_PERM_GLOBAL, nullptr, nullptr), SL_MEMCARD_NO_PERMISSION);
    boot.set_seconds(50);
    CHECK_EQ(sl_memcard_set_permissions(0, 0, SL_CARD_PERM_NO_COPY, nullptr, nullptr), SL_MEMCARD_READY);
    REQUIRE_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_READY);
    CHECK_EQ(entry.permissions, SL_CARD_PERM_NO_COPY);
    CHECK_EQ(entry.time, 40u);

    // The raw entry: anything but where the blocks are, but not another file's name.
    sl_card_dir_entry raw = entry;
    std::memset(raw.file_name, 0, sizeof raw.file_name);
    std::memcpy(raw.file_name, "two", 3);
    CHECK_EQ(sl_memcard_set_entry(0, 0, &raw, nullptr, nullptr), SL_MEMCARD_EXIST);
    std::memcpy(raw.file_name, "six", 3);
    raw.time = 7;
    raw.copy_count = 2;
    raw.block_count = 9;
    raw.first_block = 77;
    CHECK_EQ(sl_memcard_set_entry(0, 0, &raw, nullptr, nullptr), SL_MEMCARD_READY);
    REQUIRE_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_READY);
    CHECK_EQ(entry.time, 7u);
    CHECK_EQ(entry.copy_count, 2);
    CHECK_EQ(entry.block_count, 1);
    CHECK_EQ(entry.first_block, 0);
    CHECK_EQ(sl_memcard_open(0, "six", nullptr), SL_MEMCARD_READY);

    CHECK_EQ(sl_memcard_delete(0, "three", nullptr, nullptr), SL_MEMCARD_NO_FILE);
    CHECK_EQ(sl_memcard_delete(0, "six", record, &boot.done), SL_MEMCARD_READY);
    CHECK(!boot.has_save("card-a-f000"));
    CHECK_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_BUSY);
    boot.dispatch();
    CHECK_EQ(sl_memcard_get_entry(0, 0, &entry), SL_MEMCARD_NO_FILE);
    CHECK_EQ(sl_memcard_delete_slot(0, 1, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_delete_slot(0, 1, nullptr, nullptr), SL_MEMCARD_NO_FILE);
}

TEST_CASE("ejecting a mounted card calls its detach callback after a pending operation's") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    REQUIRE(boot.mount());
    CHECK_EQ(sl_memcard_create(0, "save", SL_CARD_BLOCK_SIZE, nullptr, record, &boot.done), SL_MEMCARD_READY);
    sl_memcard_eject(0);
    CHECK_EQ(sl_memcard_get_result(0), SL_MEMCARD_BUSY);
    boot.dispatch();
    REQUIRE_EQ(boot.done.size(), 1u);
    CHECK_EQ(boot.done[0].result, SL_MEMCARD_READY);
    REQUIRE_EQ(boot.detached.size(), 1u);
    CHECK_EQ(boot.detached[0].slot, 0u);
    CHECK_EQ(boot.detached[0].result, SL_MEMCARD_NO_CARD);
    CHECK(boot.detached[0].in_interrupt);
    CHECK_EQ(sl_memcard_get_result(0), SL_MEMCARD_NO_CARD);
    // The file was written before the eject.
    CHECK(boot.has_save("card-a-f000"));

    // An unmounted card ejects without a call.
    sl_memcard_card_desc card{"card-a", 0};
    REQUIRE_EQ(sl_memcard_insert(0, &card), SL_OK);
    sl_memcard_eject(0);
    boot.dispatch();
    CHECK_EQ(boot.detached.size(), 1u);
}

TEST_CASE("a damaged header save breaks the card until it is formatted; damaged file saves are skipped") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    const uint8_t junk[5] = {1, 2, 3, 4, 5};
    boot.put_section("card-a", "card.header", junk, sizeof junk);
    REQUIRE_EQ(sl_memcard_create(0, "x", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_NO_CARD);
    sl_memcard_card_desc card{"card-a", 0};
    REQUIRE_EQ(sl_memcard_insert(0, &card), SL_OK);
    CHECK_EQ(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_BROKEN);
    CHECK_EQ(sl_memcard_check(0, record, &boot.done), SL_MEMCARD_READY);
    boot.dispatch();
    REQUIRE_EQ(boot.done.size(), 1u);
    CHECK_EQ(boot.done[0].result, SL_MEMCARD_BROKEN);
    CHECK_EQ(sl_memcard_format(0, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_check(0, nullptr, nullptr), SL_MEMCARD_READY);
    sl_memcard_eject(0);

    // Files: one good, one not a GCI, one past the directory, one with the good one's name, one too big to fit.
    REQUIRE_EQ(sl_memcard_insert(0, &card), SL_OK);
    REQUIRE_EQ(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    REQUIRE_EQ(sl_memcard_create(0, "good", SL_CARD_BLOCK_SIZE, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    sl_memcard_eject(0);
    sl_save save;
    REQUIRE_EQ(sl_save_load(boot.store, "card-a-f000", &save, nullptr), SL_OK);
    sl_save_section section;
    REQUIRE_EQ(sl_save_find_section(save, "card.gci", &section), SL_OK);
    boot.put_section("card-a-f001", "card.gci", section.data, section.size);
    sl_save_release(save);
    boot.put_section("card-a-f002", "card.gci", junk, sizeof junk);
    const std::vector<uint8_t> big = foreign_gci("big", SL_CARD_PERM_PUBLIC, 251);
    boot.put_section("card-a-f003", "card.gci", big.data(), big.size());
    const std::vector<uint8_t> extra = foreign_gci("extra", SL_CARD_PERM_PUBLIC, 1);
    boot.put_section("card-a-f127", "card.gci", extra.data(), extra.size());
    boot.put_section("card-a-fx", "card.gci", extra.data(), extra.size());

    REQUIRE_EQ(sl_memcard_insert(0, &card), SL_OK);
    REQUIRE_EQ(sl_memcard_mount(0, nullptr, nullptr, nullptr, nullptr), SL_MEMCARD_READY);
    uint32_t files = 0;
    CHECK_EQ(sl_memcard_free_space(0, nullptr, &files), SL_MEMCARD_READY);
    CHECK_EQ(files, 126u);
    CHECK_EQ(sl_memcard_open(0, "good", nullptr), SL_MEMCARD_READY);
    // Left in the store.
    CHECK(boot.has_save("card-a-f002"));
    // Formatting removes every file save of the card, shown or not, and no other save.
    CHECK_EQ(sl_memcard_format(0, nullptr, nullptr), SL_MEMCARD_READY);
    for (const char* name : {"card-a-f000", "card-a-f001", "card-a-f002", "card-a-f003", "card-a-f127"})
        CHECK(!boot.has_save(name));
    CHECK(boot.has_save("card-a-fx"));
    CHECK(boot.has_save("card-a"));
}

TEST_CASE("a change the store refuses leaves the card as it was") {
    Boot boot;
    REQUIRE(boot.kit_ok);
    REQUIRE(boot.mount());
    sl_memcard_file file{};
    REQUIRE_EQ(sl_memcard_create(0, "save", SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), SL_MEMCARD_READY);
    sl_save_store_close(boot.store);
    boot.store = sl_save_store{0};

    std::vector<uint8_t> block(SL_CARD_BLOCK_SIZE, 0x5a);
    CHECK_EQ(sl_memcard_write(&file, block.data(), SL_CARD_BLOCK_SIZE, 0, nullptr, nullptr), SL_MEMCARD_IO_ERROR);
    CHECK_EQ(sl_memcard_read(&file, block.data(), SL_MEMCARD_READ_SIZE, 0, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(block[0], 0xff);
    CHECK_EQ(sl_memcard_rename(0, "save", "other", nullptr, nullptr), SL_MEMCARD_IO_ERROR);
    CHECK_EQ(sl_memcard_open(0, "save", nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_create(0, "new", SL_CARD_BLOCK_SIZE, nullptr, record, &boot.done), SL_MEMCARD_READY);
    boot.dispatch();
    REQUIRE_EQ(boot.done.size(), 1u);
    CHECK_EQ(boot.done[0].result, SL_MEMCARD_IO_ERROR);
    CHECK_EQ(sl_memcard_open(0, "new", nullptr), SL_MEMCARD_NO_FILE);
    uint32_t files = 0;
    CHECK_EQ(sl_memcard_free_space(0, nullptr, &files), SL_MEMCARD_READY);
    CHECK_EQ(files, 126u);
    CHECK_EQ(sl_memcard_delete(0, "save", nullptr, nullptr), SL_MEMCARD_IO_ERROR);
    CHECK_EQ(sl_memcard_open(0, "save", nullptr), SL_MEMCARD_READY);

    sl_memcard_eject(0);
    sl_memcard_card_desc card{"card-b", 0};
    CHECK_EQ(sl_memcard_insert(0, &card), SL_ERROR_IO);
    CHECK_EQ(sl_memcard_probe(0, nullptr, nullptr), SL_MEMCARD_NO_CARD);
}

TEST_CASE("without a store the cards live in memory") {
    Boot boot(false);
    REQUIRE(boot.kit_ok);
    REQUIRE(boot.mount());
    sl_memcard_file file{};
    REQUIRE_EQ(sl_memcard_create(0, "save", SL_CARD_BLOCK_SIZE, &file, nullptr, nullptr), SL_MEMCARD_READY);
    std::vector<uint8_t> block(SL_CARD_BLOCK_SIZE, 3);
    CHECK_EQ(sl_memcard_write(&file, block.data(), SL_CARD_BLOCK_SIZE, 0, nullptr, nullptr), SL_MEMCARD_READY);
    block.assign(block.size(), 0);
    CHECK_EQ(sl_memcard_read(&file, block.data(), SL_CARD_BLOCK_SIZE, 0, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(block[100], 3);
    CHECK_EQ(sl_memcard_format(0, nullptr, nullptr), SL_MEMCARD_READY);
    CHECK_EQ(sl_memcard_open(0, "save", nullptr), SL_MEMCARD_NO_FILE);
    sl_memcard_eject(0);
    REQUIRE(boot.mount());
    CHECK_EQ(sl_memcard_open(0, "save", nullptr), SL_MEMCARD_NO_FILE);
}

TEST_CASE("the kit starts once, after core os") {
    sl_memcard_desc desc{};
    CHECK_EQ(sl_memcard_init(&desc), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_memcard_init(nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_memcard_get_result(0), SL_MEMCARD_FATAL_ERROR);
    sl_memcard_card_desc card{"card-a", 0};
    CHECK_EQ(sl_memcard_insert(0, &card), SL_ERROR_NOT_INITIALIZED);
    sl_memcard_shutdown();
    Boot boot;
    REQUIRE(boot.kit_ok);
    CHECK_EQ(sl_memcard_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_test_card_memcard_c(), 0);
}
