// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's card library on the virtual memory card, its cards in memory: mounting, files created, written, read
// back, renamed and deleted, status and attributes, free blocks, probing, the disk ID, the serial and unique code, and
// the SDK's results for a bad channel, no card, a busy slot and the kit started by the port.
#include <sonar/kit/card/card.h>
#include <sonar/kit/card/store.h>
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>
#include <sonar/fs.h>
#include <sonar/save.h>
#include <sonar/os.h>

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

extern "C" {
typedef void (*CARDCallback)(int32_t chan, int32_t result);
void CARDInit(void);
int32_t CARDGetResultCode(int32_t chan);
int CARDProbe(int32_t chan);
int32_t CARDProbeEx(int32_t chan, int32_t* mem_size, int32_t* sector_size);
int32_t CARDMountAsync(int32_t chan, void* work_area, CARDCallback detach_callback, CARDCallback attach_callback);
int32_t CARDUnmount(int32_t chan);
int32_t CARDCheck(int32_t chan);
int32_t CARDCheckAsync(int32_t chan, CARDCallback callback);
int32_t CARDFormatAsync(int32_t chan, CARDCallback callback);
int32_t CARDFreeBlocks(int32_t chan, int32_t* byte_not_used, int32_t* files_not_used);
int32_t CARDGetSectorSize(int32_t chan, uint32_t* size);
int32_t CARDGetSerialNo(int32_t chan, uint64_t* serial_no);
int32_t CARDGetUniqueCode(int32_t chan, uint64_t* unique_code);
int32_t CARDSetDiskID(int32_t chan, const sl_dolphin_sdk_dvd_disk_id* disk_id);
const sl_dolphin_sdk_dvd_disk_id* CARDGetDiskID(int32_t chan);
int32_t CARDOpen(int32_t chan, const char* file_name, sl_dolphin_sdk_card_file_info* file_info);
int32_t CARDClose(sl_dolphin_sdk_card_file_info* file_info);
int32_t CARDCreate(int32_t chan, const char* file_name, uint32_t size, sl_dolphin_sdk_card_file_info* file_info);
int32_t CARDCreateAsync(int32_t chan, const char* file_name, uint32_t size, sl_dolphin_sdk_card_file_info* file_info,
                        CARDCallback callback);
int32_t CARDDelete(int32_t chan, const char* file_name);
int32_t CARDDeleteAsync(int32_t chan, const char* file_name, CARDCallback callback);
int32_t CARDReadAsync(sl_dolphin_sdk_card_file_info* file_info, void* buf, int32_t length, int32_t offset,
                      CARDCallback callback);
int32_t CARDWriteAsync(sl_dolphin_sdk_card_file_info* file_info, const void* buf, int32_t length, int32_t offset,
                       CARDCallback callback);
int32_t CARDRenameAsync(int32_t chan, const char* old_name, const char* new_name, CARDCallback callback);
int32_t CARDGetStatus(int32_t chan, int32_t file_no, sl_dolphin_sdk_card_stat* stat);
int32_t CARDSetStatus(int32_t chan, int32_t file_no, sl_dolphin_sdk_card_stat* stat);
int32_t CARDSetStatusAsync(int32_t chan, int32_t file_no, sl_dolphin_sdk_card_stat* stat, CARDCallback callback);
int32_t CARDSetAttributes(int32_t chan, int32_t file_no, uint8_t attr);
int32_t CARDSetAttributesAsync(int32_t chan, int32_t file_no, uint8_t attr, CARDCallback callback);
sl_dolphin_sdk_dvd_disk_id* DVDGetCurrentDiskID(void);
}

namespace {

namespace fs = std::filesystem;

constexpr int32_t READY = 0;
constexpr int32_t BUSY = -1;
constexpr int32_t NOCARD = -3;
constexpr int32_t NOFILE = -4;
constexpr int32_t EXIST = -7;
constexpr int32_t NOPERM = -10;
constexpr int32_t LIMIT = -11;
constexpr int32_t NAMETOOLONG = -12;
constexpr int32_t FATAL = -128;
constexpr uint32_t BLOCK = 8192;
constexpr uint32_t NONE = 0xFFFFFFFFu;

fs::path scratch(const char* name) {
#ifdef SONAR_TEST_TMP_DIR
    return fs::path(SONAR_TEST_TMP_DIR) / name;
#else
    return fs::current_path() / "tmp" / "kit_dolphin_sdk_card" / name;
#endif
}

void write_file(const fs::path& path, const std::vector<uint8_t>& bytes) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    REQUIRE(out.good());
}

// What the callbacks saw, in order.
struct Call {
    int32_t chan;
    int32_t result;
    bool in_interrupt;
};
std::vector<Call> calls;
std::vector<Call> attaches;
std::vector<Call> detaches;

void on_done(int32_t chan, int32_t result) { calls.push_back({chan, result, sl_os_is_irq_active() != 0}); }
void on_attach(int32_t chan, int32_t result) { attaches.push_back({chan, result, sl_os_is_irq_active() != 0}); }
void on_detach(int32_t chan, int32_t result) { detaches.push_back({chan, result, sl_os_is_irq_active() != 0}); }

// Core os run deterministically with the test's thread a game thread, fs without a user mount (so user:saves cannot
// hold cards and the glue keeps them in memory), and a disc of game GCSE, maker 8P, mounted as the glue's. With
// `port_kit`, the test starts the card kit itself on its own memory store before CARDInit, as a port would; with
// `port_store_only`, it gives the glue its own memory store through the desc and leaves the kit to CARDInit.
struct Console {
    explicit Console(const char* name, bool port_kit = false, bool port_store_only = false) : dir(scratch(name)) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        std::vector<uint8_t> boot(0x440, 0);
        std::memcpy(boot.data(), "GCSE8P", 6);
        write_file(dir / "sys" / "boot.bin", boot);
        write_file(dir / "files" / "a.bin", std::vector<uint8_t>(32, 1));
        calls.clear();
        attaches.clear();
        detaches.clear();

        sl_os_desc desc{};
        sl_os_calendar start{};
        desc.deterministic = 1;
        desc.time_fn = [](void* user) { return static_cast<std::atomic<uint64_t>*>(user)->load(); };
        desc.time_user = &ns;
        start.year = 2000;
        start.month = 1;
        start.day = 1;
        desc.start_calendar = &start;
        REQUIRE_EQ(sl_os_start(&desc), SL_OK);
        sl_os_thread_desc thread{};
        thread.name = "test-main";
        REQUIRE_EQ(sl_os_thread_attach(&thread, &self), SL_OK);
        attached = true;
        sl_fs_desc fs_desc{};
        fs_desc.io_threads = 1;
        fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
        REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
        const std::string root = dir.string();
        const sl_mount_desc mount{
            .name = "cardtest", .host_path = root.c_str(), .flags = 0, .importer = nullptr, .importer_version = 0};
        sl_mount mounted{};
        REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);
        if (port_kit || port_store_only) {
            sl_save_store_desc store_desc{};
            store_desc.flags = SL_SAVE_STORE_MEMORY | SL_SAVE_STORE_NO_BACKUPS;
            REQUIRE_EQ(sl_save_store_open(&store_desc, &port_store), SL_OK);
        }
        sl_dolphin_sdk_desc sdk{};
        sdk.disc = "cardtest:";
        if (port_store_only)
            sdk.card_store = port_store;
        REQUIRE_EQ(sl_dolphin_sdk_init(&sdk), SL_OK);
        if (port_kit) {
            sl_memcard_desc card{};
            card.store = port_store;
            std::memcpy(card.game_code, "GCSE", 4);
            std::memcpy(card.maker_code, "8P", 2);
            REQUIRE_EQ(sl_memcard_init(&card), SL_OK);
        }
    }
    ~Console() {
        sl_dolphin_sdk_shutdown();
        sl_memcard_shutdown();
        if (port_store.id != 0)
            sl_save_store_close(port_store);
        sl_fs_shutdown();
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    // Puts a card in the slot and mounts it, the attach callback delivered.
    void mount(int32_t chan, const char* card = "card-a") {
        const sl_memcard_card_desc desc{.name = card, .size_mbits = 0};
        REQUIRE_EQ(sl_memcard_insert(static_cast<uint32_t>(chan), &desc), SL_OK);
        static uint8_t work[40960];
        REQUIRE_EQ(CARDMountAsync(chan, work, on_detach, on_attach), READY);
        sl_os_irq_dispatch();
        REQUIRE_EQ(attaches.size(), static_cast<size_t>(1));
        REQUIRE_EQ(attaches.back().result, READY);
    }

    void set_seconds(uint64_t seconds) { ns.store(seconds * 1000000000u); }

    fs::path dir;
    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    sl_save_store port_store{};
    bool attached = false;
};

uint64_t fnv(const char* name) {
    uint64_t hash = 0xcbf29ce484222325u;
    for (; *name != '\0'; name++)
        hash = (hash ^ static_cast<uint8_t>(*name)) * 0x100000001b3u;
    return hash;
}

uint64_t be64(const uint8_t* bytes) {
    uint64_t value = 0;
    for (int i = 0; i < 8; i++)
        value = value << 8 | bytes[i];
    return value;
}

// The SDK's serial number of a card the kit formatted at `ticks`.
uint64_t serial_of(const char* card, uint64_t ticks) {
    uint8_t serial[32];
    sl_memcard_store_new_serial(card, ticks, serial);
    return be64(serial) ^ be64(serial + 8) ^ be64(serial + 16) ^ be64(serial + 24);
}

} // namespace

TEST_CASE("mount, probe, free blocks and the sector size") {
    Console console("mount");
    CARDInit();
    CHECK_EQ(CARDProbe(0), 0);
    const sl_memcard_card_desc desc{.name = "card-a", .size_mbits = 0};
    REQUIRE_EQ(sl_memcard_insert(0, &desc), SL_OK);
    CHECK_EQ(CARDProbe(0), 1);
    int32_t mbits = 0;
    int32_t sector = 0;
    CHECK_EQ(CARDProbeEx(0, &mbits, &sector), READY);
    CHECK_EQ(mbits, 16);
    CHECK_EQ(sector, static_cast<int32_t>(BLOCK));
    uint32_t size = 0;
    CHECK_EQ(CARDGetSectorSize(0, &size), NOCARD); // not mounted yet

    static uint8_t work[40960];
    CHECK_EQ(CARDMountAsync(0, work, on_detach, on_attach), READY);
    CHECK(attaches.empty());
    const int disabled = sl_os_irq_disable();
    CHECK_EQ(CARDGetResultCode(0), BUSY); // with interrupts disabled, the mount stays under way
    CHECK_EQ(CARDGetSectorSize(0, &size), BUSY);
    CHECK_EQ(CARDSetDiskID(0, nullptr), BUSY);
    CHECK_EQ(CARDMountAsync(0, work, on_detach, on_attach), BUSY);
    sl_os_irq_restore(disabled);
    sl_os_irq_dispatch();
    REQUIRE_EQ(attaches.size(), static_cast<size_t>(1));
    CHECK_EQ(attaches[0].chan, 0);
    CHECK_EQ(attaches[0].result, READY);
    CHECK(attaches[0].in_interrupt);
    CHECK_EQ(CARDGetResultCode(0), READY);

    CHECK_EQ(CARDGetSectorSize(0, &size), READY);
    CHECK_EQ(size, BLOCK);
    int32_t bytes = 0;
    int32_t files = 0;
    CHECK_EQ(CARDFreeBlocks(0, &bytes, &files), READY);
    CHECK_EQ(bytes, static_cast<int32_t>(251 * BLOCK)); // a 16 Mbit card less its five system blocks
    CHECK_EQ(files, 127);

    CHECK_EQ(CARDCheck(0), READY);
    CHECK_EQ(CARDCheckAsync(0, on_done), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(1));
    CHECK_EQ(calls[0].result, READY);
    CHECK(calls[0].in_interrupt);

    // Unmounted, then mounted again and pulled out: the detach callback, and no card after it.
    CHECK_EQ(CARDUnmount(0), READY);
    CHECK_EQ(CARDGetSectorSize(0, &size), NOCARD);
    CHECK_EQ(CARDMountAsync(0, work, on_detach, on_attach), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(attaches.size(), static_cast<size_t>(2));
    CHECK_EQ(CARDGetSectorSize(0, &size), READY);
    sl_memcard_eject(0);
    sl_os_irq_dispatch();
    REQUIRE_EQ(detaches.size(), static_cast<size_t>(1));
    CHECK_EQ(detaches[0].chan, 0);
    CHECK_EQ(detaches[0].result, NOCARD);
    CHECK(detaches[0].in_interrupt);
    CHECK_EQ(CARDGetSectorSize(0, &size), NOCARD);
    CHECK_EQ(CARDProbe(0), 0);
}

TEST_CASE("files created, written, read back, renamed and deleted") {
    Console console("files");
    CARDInit();
    console.mount(0);

    sl_dolphin_sdk_card_file_info file{};
    CHECK_EQ(CARDCreate(0, "save", 2 * BLOCK, &file), READY);
    CHECK_EQ(file.chan, 0);
    CHECK_EQ(file.file_no, 0);
    CHECK_EQ(file.offset, 0);
    CHECK_EQ(CARDCreate(0, "save", 2 * BLOCK, nullptr), EXIST);
    CHECK_EQ(CARDCreate(0, "a-name-longer-than-thirty-two-bytes", BLOCK, nullptr), NAMETOOLONG);
    int32_t bytes = 0;
    CHECK_EQ(CARDFreeBlocks(0, &bytes, nullptr), READY);
    CHECK_EQ(bytes, static_cast<int32_t>(249 * BLOCK));

    std::vector<uint8_t> data(BLOCK);
    for (size_t i = 0; i < data.size(); i++)
        data[i] = static_cast<uint8_t>(i * 13 + 5);
    CHECK_EQ(CARDWriteAsync(&file, data.data(), static_cast<int32_t>(BLOCK), static_cast<int32_t>(BLOCK), on_done),
             READY);
    CHECK(calls.empty());
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(1));
    CHECK_EQ(calls[0].chan, 0);
    CHECK_EQ(calls[0].result, READY);
    CHECK(calls[0].in_interrupt);

    std::vector<uint8_t> back(BLOCK, 0);
    CHECK_EQ(CARDReadAsync(&file, back.data(), static_cast<int32_t>(BLOCK), static_cast<int32_t>(BLOCK), on_done),
             READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(2));
    CHECK_EQ(calls[1].result, READY);
    CHECK(back == data);
    // The first block, never written, as a formatted card's.
    CHECK_EQ(CARDReadAsync(&file, back.data(), 512, 0, nullptr), READY);
    sl_os_irq_dispatch();
    CHECK_EQ(back[0], 0xFF);
    CHECK_EQ(back[511], 0xFF);
    CHECK_EQ(CARDReadAsync(&file, back.data(), 512, static_cast<int32_t>(2 * BLOCK), nullptr), LIMIT);
    CHECK_EQ(CARDReadAsync(&file, back.data(), 100, 0, nullptr), FATAL);

    sl_dolphin_sdk_card_file_info again{};
    CHECK_EQ(CARDOpen(0, "save", &again), READY);
    CHECK_EQ(again.file_no, file.file_no);
    CHECK_EQ(CARDClose(&again), READY);
    CHECK_EQ(again.chan, -1);
    CHECK_EQ(CARDOpen(0, "other", &again), NOFILE);
    CHECK_EQ(again.chan, -1);

    // Created with a callback: the file info at once, the result in interrupt context.
    sl_dolphin_sdk_card_file_info second{};
    calls.clear();
    CHECK_EQ(CARDCreateAsync(0, "second", BLOCK, &second, on_done), READY);
    CHECK_EQ(second.file_no, 1);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(1));
    CHECK_EQ(calls[0].result, READY);
    CHECK(calls[0].in_interrupt);

    CHECK_EQ(CARDRenameAsync(0, "save", "second", on_done), EXIST);
    CHECK_EQ(CARDRenameAsync(0, "save", "renamed", on_done), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(2));
    CHECK_EQ(calls[1].result, READY);
    CHECK_EQ(CARDOpen(0, "save", &again), NOFILE);
    CHECK_EQ(CARDOpen(0, "renamed", &again), READY);
    CHECK_EQ(again.file_no, file.file_no);

    CHECK_EQ(CARDDeleteAsync(0, "renamed", on_done), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(3));
    CHECK_EQ(calls[2].result, READY);
    CHECK_EQ(CARDDelete(0, "renamed"), NOFILE);
    CHECK_EQ(CARDDelete(0, "second"), READY);
    int32_t files = 0;
    CHECK_EQ(CARDFreeBlocks(0, &bytes, &files), READY);
    CHECK_EQ(bytes, static_cast<int32_t>(251 * BLOCK));
    CHECK_EQ(files, 127);

    // Formatting removes every file.
    CHECK_EQ(CARDCreate(0, "save", BLOCK, &file), READY);
    CHECK_EQ(CARDFormatAsync(0, on_done), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(4));
    CHECK_EQ(calls[3].result, READY);
    CHECK_EQ(CARDOpen(0, "save", &again), NOFILE);
}

TEST_CASE("status and attributes") {
    Console console("status");
    CARDInit();
    console.mount(0);
    console.set_seconds(100);
    sl_dolphin_sdk_card_file_info file{};
    REQUIRE_EQ(CARDCreate(0, "status", 2 * BLOCK, &file), READY);

    sl_dolphin_sdk_card_stat stat{};
    CHECK_EQ(CARDGetStatus(0, file.file_no, &stat), READY);
    CHECK_EQ(std::string(stat.file_name), std::string("status"));
    CHECK_EQ(stat.length, 2 * BLOCK);
    CHECK_EQ(std::memcmp(stat.game_name, "GCSE", 4), 0);
    CHECK_EQ(std::memcmp(stat.company, "8P", 2), 0);
    CHECK_EQ(stat.icon_addr, NONE);
    CHECK_EQ(stat.banner_format, 0);
    CHECK_EQ(stat.offset_data, 0u);
    const uint32_t created = stat.time;
    CHECK_EQ(CARDGetStatus(0, 5, &stat), NOFILE);

    // A C8 banner and one C8 icon at the file's start, the comment at 0x1400.
    console.set_seconds(200);
    stat.banner_format = 1;
    stat.icon_addr = 0;
    stat.icon_format = 1;
    stat.icon_speed = 3;
    stat.comment_addr = 0x1400;
    CHECK_EQ(CARDSetStatus(0, file.file_no, &stat), READY);
    CHECK_EQ(stat.offset_banner, 0u);
    CHECK_EQ(stat.offset_banner_tlut, 96u * 32u);
    CHECK_EQ(stat.offset_icon[0], 96u * 32u + 512u);
    CHECK_EQ(stat.offset_icon[1], NONE);
    CHECK_EQ(stat.offset_icon_tlut, 96u * 32u + 512u + 1024u);
    CHECK_EQ(stat.offset_data, 96u * 32u + 512u + 1024u + 512u);

    sl_dolphin_sdk_card_stat read{};
    CHECK_EQ(CARDGetStatus(0, file.file_no, &read), READY);
    CHECK_EQ(read.banner_format, 1);
    CHECK_EQ(read.icon_addr, 0u);
    CHECK_EQ(read.icon_format, 1);
    CHECK_EQ(read.icon_speed, 3);
    CHECK_EQ(read.comment_addr, 0x1400u);
    CHECK_EQ(read.offset_icon[0], stat.offset_icon[0]);
    CHECK_EQ(read.offset_data, stat.offset_data);
    CHECK(read.time > created);

    // The icon address off the first 512 bytes is refused.
    stat.icon_addr = 0x400;
    CHECK_EQ(CARDSetStatus(0, file.file_no, &stat), FATAL);

    // Without an icon address: the fast speed set, and the formats read back as none.
    stat.icon_addr = NONE;
    stat.icon_speed = 0;
    CHECK_EQ(CARDSetStatusAsync(0, file.file_no, &stat, on_done), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(1));
    CHECK_EQ(calls[0].result, READY);
    CHECK(calls[0].in_interrupt);
    CHECK_EQ(stat.offset_data, 0u);
    sl_card_dir_entry entry{};
    REQUIRE_EQ(sl_memcard_get_entry(0, static_cast<uint32_t>(file.file_no), &entry), READY);
    CHECK_EQ(entry.icon_speeds & 3, 3);
    CHECK_EQ(CARDGetStatus(0, file.file_no, &read), READY);
    CHECK_EQ(read.icon_addr, NONE);
    CHECK_EQ(read.banner_format, 0);
    CHECK_EQ(read.icon_format, 0);
    CHECK_EQ(read.icon_speed, 0);

    CHECK_EQ(CARDSetAttributes(0, file.file_no, 0x04), READY); // public
    REQUIRE_EQ(sl_memcard_get_entry(0, static_cast<uint32_t>(file.file_no), &entry), READY);
    CHECK_EQ(entry.permissions, 0x04);
    CHECK_EQ(CARDSetAttributesAsync(0, file.file_no, 0x04 | 0x08, on_done), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(calls.size(), static_cast<size_t>(2));
    CHECK_EQ(calls[1].result, READY);
    REQUIRE_EQ(sl_memcard_get_entry(0, static_cast<uint32_t>(file.file_no), &entry), READY);
    CHECK_EQ(entry.permissions, 0x0C);
    CHECK_EQ(CARDSetAttributes(0, file.file_no, 0x01), NOPERM);
}

TEST_CASE("the disk ID, the serial number and the unique code") {
    Console console("ids");
    CARDInit();
    const sl_dolphin_sdk_dvd_disk_id* const current = DVDGetCurrentDiskID();
    CHECK_EQ(std::memcmp(current->game_name, "GCSE", 4), 0);
    CHECK(CARDGetDiskID(0) == current);
    CHECK(CARDGetDiskID(1) == current);
    sl_dolphin_sdk_dvd_disk_id other{};
    std::memcpy(other.game_name, "GOTH", 4);
    std::memcpy(other.company, "01", 2);
    CHECK_EQ(CARDSetDiskID(1, &other), READY);
    CHECK(CARDGetDiskID(1) == &other);
    CHECK(CARDGetDiskID(0) == current);
    CHECK_EQ(CARDSetDiskID(1, nullptr), READY);
    CHECK(CARDGetDiskID(1) == current);

    uint64_t serial = 0;
    uint64_t unique = 0;
    CHECK_EQ(CARDGetSerialNo(0, &serial), NOCARD);
    CHECK_EQ(CARDGetUniqueCode(0, &unique), NOCARD);
    console.set_seconds(7);
    const uint64_t formatted = sl_os_get_ticks();
    console.mount(0, "card-a");
    CHECK_EQ(CARDGetSerialNo(0, &serial), READY);
    CHECK_EQ(serial, serial_of("card-a", formatted));
    CHECK_EQ(CARDGetUniqueCode(0, &unique), READY);
    CHECK_EQ(unique, fnv("card-a"));

    // A new format, a new serial; the unique code stays the card's.
    console.set_seconds(9);
    const uint64_t reformatted = sl_os_get_ticks();
    CHECK_EQ(CARDFormatAsync(0, nullptr), READY);
    sl_os_irq_dispatch();
    CHECK_EQ(CARDGetSerialNo(0, &serial), READY);
    CHECK_EQ(serial, serial_of("card-a", reformatted));
    CHECK(serial != serial_of("card-a", formatted));
    CHECK_EQ(CARDGetUniqueCode(0, &unique), READY);
    CHECK_EQ(unique, fnv("card-a"));

    // The disk ID's codes own the files the slot's calls create and find by name, as PSO's loader reads another
    // game's saves.
    sl_dolphin_sdk_card_file_info file{};
    CHECK_EQ(CARDSetDiskID(0, &other), READY);
    CHECK_EQ(CARDCreate(0, "theirs", BLOCK, &file), READY);
    CHECK_EQ(CARDSetDiskID(0, nullptr), READY);
    CHECK_EQ(CARDOpen(0, "theirs", &file), NOFILE);
    CHECK_EQ(CARDCreate(0, "theirs", BLOCK, &file), READY); // the disc game's own file of that name
    CHECK_EQ(CARDSetDiskID(0, &other), READY);
    CHECK_EQ(CARDOpen(0, "theirs", &file), READY);
    CHECK_EQ(file.file_no, 0);
}

TEST_CASE("results before init, for a bad channel and with no card") {
    Console console("results");
    sl_dolphin_sdk_card_file_info file{};
    sl_dolphin_sdk_card_stat stat{};
    uint64_t value = 0;
    CHECK_EQ(CARDGetResultCode(0), FATAL);
    CHECK_EQ(CARDProbe(0), 0);
    CHECK(CARDGetDiskID(0) == nullptr);
    CHECK_EQ(CARDSetDiskID(0, nullptr), FATAL);
    CHECK_EQ(CARDGetSerialNo(0, &value), FATAL);
    CHECK_EQ(CARDCreate(0, "x", BLOCK, &file), FATAL);

    CARDInit();
    CARDInit(); // once is enough
    for (const int32_t chan : {-1, 2}) {
        CHECK_EQ(CARDGetResultCode(chan), FATAL);
        CHECK_EQ(CARDProbe(chan), 0);
        CHECK_EQ(CARDProbeEx(chan, nullptr, nullptr), FATAL);
        CHECK_EQ(CARDMountAsync(chan, nullptr, nullptr, nullptr), FATAL);
        CHECK_EQ(CARDUnmount(chan), FATAL);
        CHECK_EQ(CARDCheck(chan), FATAL);
        CHECK_EQ(CARDFormatAsync(chan, nullptr), FATAL);
        CHECK_EQ(CARDFreeBlocks(chan, nullptr, nullptr), FATAL);
        CHECK_EQ(CARDGetSerialNo(chan, &value), FATAL);
        CHECK_EQ(CARDGetUniqueCode(chan, &value), FATAL);
        CHECK_EQ(CARDSetDiskID(chan, nullptr), FATAL);
        CHECK(CARDGetDiskID(chan) == nullptr);
        CHECK_EQ(CARDOpen(chan, "x", &file), FATAL);
        CHECK_EQ(CARDDelete(chan, "x"), FATAL);
        CHECK_EQ(CARDGetStatus(chan, 0, &stat), FATAL);
        CHECK_EQ(CARDSetAttributes(chan, 0, 0), FATAL);
        file.chan = chan;
        file.file_no = 0;
        CHECK_EQ(CARDClose(&file), FATAL);
        CHECK_EQ(CARDReadAsync(&file, nullptr, 512, 0, nullptr), FATAL);
    }

    // Slot B empty.
    int32_t mbits = 0;
    CHECK_EQ(CARDProbeEx(1, &mbits, nullptr), NOCARD);
    CHECK_EQ(CARDMountAsync(1, nullptr, on_detach, on_attach), NOCARD);
    CHECK_EQ(CARDFreeBlocks(1, nullptr, nullptr), NOCARD);
    CHECK_EQ(CARDGetSerialNo(1, &value), NOCARD);
    CHECK_EQ(CARDCreate(1, "x", BLOCK, &file), NOCARD);
    file.chan = 1;
    CHECK_EQ(CARDClose(&file), NOCARD);
    CHECK(attaches.empty());
}

TEST_CASE("the card kit started by the port") {
    Console console("port", true);
    const uint64_t inserted = sl_os_get_ticks();
    const sl_memcard_card_desc desc{.name = "port-card", .size_mbits = 0};
    REQUIRE_EQ(sl_memcard_insert(0, &desc), SL_OK);
    CARDInit();
    CHECK(CARDGetDiskID(0) == DVDGetCurrentDiskID());
    static uint8_t work[40960];
    CHECK_EQ(CARDMountAsync(0, work, on_detach, on_attach), READY);
    sl_os_irq_dispatch();
    REQUIRE_EQ(attaches.size(), static_cast<size_t>(1));
    CHECK_EQ(attaches[0].result, READY);
    sl_dolphin_sdk_card_file_info file{};
    CHECK_EQ(CARDCreate(0, "kept", BLOCK, &file), READY);
    sl_save save{};
    REQUIRE_EQ(sl_save_load(console.port_store, "port-card-f000", &save, nullptr), SL_OK); // in the port's store
    sl_save_release(save);
    // The serial is the card's, from the port's kit.
    uint64_t serial = 0;
    CHECK_EQ(CARDGetSerialNo(0, &serial), READY);
    CHECK_EQ(serial, serial_of("port-card", inserted));

    // The glue's shutdown leaves the port's kit running, its card in.
    sl_dolphin_sdk_shutdown();
    char name[SL_MEMCARD_CARD_NAME_MAX_LEN + 1];
    CHECK_EQ(sl_memcard_get_card(0, name, sizeof name), READY);
    CHECK_EQ(std::string(name), std::string("port-card"));
    CHECK_EQ(CARDGetResultCode(0), FATAL);
}

TEST_CASE("the cards in the store the port gives the desc") {
    Console console("store", false, true);
    CARDInit(); // starts the card kit, with the disc's codes, on the port's store
    console.mount(0);
    sl_dolphin_sdk_card_file_info file{};
    CHECK_EQ(CARDCreate(0, "kept", BLOCK, &file), READY);
    sl_save save{};
    REQUIRE_EQ(sl_save_load(console.port_store, "card-a-f000", &save, nullptr), SL_OK); // in the port's store
    sl_save_release(save);

    // The glue's shutdown stops its card kit and leaves the store open: the file is still read from it.
    sl_dolphin_sdk_shutdown();
    char name[SL_MEMCARD_CARD_NAME_MAX_LEN + 1];
    CHECK_EQ(sl_memcard_get_card(0, name, sizeof name), SL_MEMCARD_NO_CARD);
    REQUIRE_EQ(sl_save_load(console.port_store, "card-a-f000", &save, nullptr), SL_OK);
    sl_save_release(save);
}
