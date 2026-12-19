// SPDX-License-Identifier: GPL-3.0-or-later
// sl-card run on a card made through sonar/kit/card/store.h: each command's output, the three ways to name a store, the
// refusals that leave the card as it was, and the usage errors. Everything is written below the build directory.
#include <sonar/kit/card/store.h>
#include <sonar/base/config.h>
#include <sonar/sonar.h>

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <string>

#if !defined(SL_PLATFORM_WINDOWS)
#include <sys/wait.h>
#endif

namespace {

using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;

std::string quoted(const std::string& s) { return "\"" + s + "\""; }

struct Run {
    int status = -1;
    std::string out;
    std::string err;
};

// Runs sl-card with `args`, after the shell's `env` assignments, its output kept in the case's directory.
Run run(const TempDir& tmp, const std::string& args, const std::string& env = "") {
    const std::string out = tmp / "run.out";
    const std::string err = tmp / "run.err";
    const std::string command =
        env + quoted(SL_TEST_CARD_TOOL) + " " + args + " > " + quoted(out) + " 2> " + quoted(err);
    Run r;
    const int status = sonar::test::run_shell_command(command);
#if defined(SL_PLATFORM_WINDOWS)
    r.status = status;
#else
    r.status = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
    r.out = sonar::test::strip_cr(read_host_file(out));
    r.err = sonar::test::strip_cr(read_host_file(err));
    return r;
}

// A directory's files and their bytes.
std::map<std::string, std::string> snapshot(const std::string& dir) {
    std::map<std::string, std::string> out;
    for (const auto& e : std::filesystem::directory_iterator(dir))
        out[e.path().filename().string()] = read_host_file(e.path().string());
    return out;
}

constexpr uint32_t town_time = 34488306; // 2001-02-03 04:05:06: 366 + 31 + 2 days, then 4 h 5 min 6 s

// A file of GAFE and 01, public: "town" of 2 blocks of 0x11, with its comment at 0, written at town_time.
sl_card_dir_entry town_entry() {
    sl_card_dir_entry e{};
    std::memcpy(e.game_code, "GAFE", 4);
    std::memcpy(e.maker_code, "01", 2);
    e.reserved0 = 0xff;
    std::memcpy(e.file_name, "town", 4);
    e.time = town_time;
    e.icon_address = SL_CARD_ADDRESS_NONE;
    e.permissions = SL_CARD_PERM_PUBLIC;
    e.block_count = 2;
    e.reserved1 = 0xffff;
    e.comment_address = 0;
    return e;
}

// "a", 0x01, "b" of 1 block of 0x22, with no comment, written at 0.
sl_card_dir_entry other_entry() {
    sl_card_dir_entry e = town_entry();
    std::memset(e.file_name, 0, sizeof e.file_name);
    std::memcpy(e.file_name,
                "a\x01"
                "b",
                3);
    e.time = 0;
    e.block_count = 1;
    e.comment_address = SL_CARD_ADDRESS_NONE;
    return e;
}

std::string gci(const sl_card_dir_entry& e, char fill) {
    std::string bytes(SL_CARD_GCI_HEADER_SIZE + size_t{e.block_count} * SL_CARD_BLOCK_SIZE, fill);
    sl_card_dir_entry_encode(&e, bytes.data());
    if (e.comment_address == 0) {
        std::string comment(64, '\0');
        std::memcpy(comment.data(), "Animal Crossing", 15);
        std::memcpy(comment.data() + 32, "Town data", 9);
        bytes.replace(SL_CARD_GCI_HEADER_SIZE, 64, comment);
    }
    return bytes;
}

// Opens the file store in <dir>/saves, making it when missing, with the file system started for it.
bool open_store(const std::string& dir, sl_save_store& store) {
    sl_fs_desc fs{};
    fs.io_threads = 1;
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    const sl_mount_desc mount{.name = "test",
                              .host_path = dir.c_str(),
                              .flags = SL_MOUNT_WRITABLE | SL_MOUNT_CREATE,
                              .importer = nullptr,
                              .importer_version = 0};
    sl_mount mounted{};
    sl_save_store_desc desc{};
    desc.path = "test:saves";
    return sl_fs_mount(&mount, &mounted) == SL_OK && sl_save_store_open(&desc, &store) == SL_OK;
}

void close_store(sl_save_store store) {
    if (store.id)
        sl_save_store_close(store);
    sl_fs_shutdown();
}

// card-a, 4 Mbit and ANSI, made through store.h in <dir>/saves: the town in slot 0 and the other file in slot 1.
void make_card(const std::string& dir) {
    sl_save_store store{};
    const bool opened = open_store(dir, store);
    sl_card_format_desc format{};
    format.size_mbits = 4;
    const std::string town = gci(town_entry(), 0x11);
    const std::string other = gci(other_entry(), 0x22);
    uint32_t town_slot = 9;
    uint32_t other_slot = 9;
    const bool made =
        opened && sl_memcard_store_create(store, "card-a", &format, 0) == SL_MEMCARD_READY &&
        sl_memcard_store_add_gci(store, "card-a", town.data(), town.size(), 0, &town_slot) == SL_MEMCARD_READY &&
        sl_memcard_store_add_gci(store, "card-a", other.data(), other.size(), 0, &other_slot) == SL_MEMCARD_READY;
    close_store(store);
    REQUIRE(made);
    REQUIRE_EQ(town_slot, 0u);
    REQUIRE_EQ(other_slot, 1u);
}

const char* usage_start = "usage: sl-card (--app <name> [--org <name>] | --user-dir <dir> | --saves <dir>) <command>\n";

} // namespace

TEST_CASE("each command's output, on a card made through the store API") {
    TempDir tmp("commands");
    make_card(tmp.str());
    const std::string saves = tmp / "saves";
    const std::string store = "--saves " + quoted(saves) + " ";
    const std::string head = "store: " + saves + "\n";

    Run r = run(tmp, store + "cards");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "card-a: 59 blocks, ansi, 2 files, 56 free blocks\n");
    CHECK_EQ(r.err, std::string());

    // The time as the console's clock reads it, the comment's strings, and the name's 0x01 as \x01.
    r = run(tmp, store + "files card-a");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "  0 GAFE 01    2 2001-02-03 04:05:06 town\n"
                           "    \"Animal Crossing\" \"Town data\"\n"
                           "  1 GAFE 01    1 2000-01-01 00:00:00 a\\x01b\n");
    CHECK_EQ(r.err, std::string());

    r = run(tmp, store + "new card-b --mbits 8 --encoding sjis");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "card-b: 123 blocks, sjis, 0 files, 123 free blocks\n");

    // The image holds both files at their slots, the first from block 5, after the system area.
    const std::string image_path = tmp / "a.raw";
    r = run(tmp, store + "export card-a " + quoted(image_path));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "wrote " + image_path + "\n");
    const std::string image = read_host_file(image_path);
    REQUIRE_EQ(image.size(), size_t{4} * SL_CARD_MBIT_BYTES);
    sl_card_image* raw = nullptr;
    REQUIRE_EQ(sl_card_image_open(image.data(), image.size(), &raw), SL_CARD_OK);
    const std::unique_ptr<sl_card_image, decltype(&sl_card_image_close)> opened(raw, &sl_card_image_close);
    const sl_card_image_info* opened_info = sl_card_image_get_info(opened.get());
    CHECK_EQ(opened_info->file_count, 2u);
    CHECK_EQ(opened_info->free_blocks, 56u);
    const sl_card_dir_entry expected[] = {town_entry(), other_entry()};
    const std::string bytes[] = {gci(expected[0], 0x11), gci(expected[1], 0x22)};
    const uint16_t first_blocks[] = {5, 7};
    for (uint32_t slot = 0; slot < 2; ++slot) {
        sl_card_dir_entry e;
        REQUIRE_EQ(sl_card_image_entry(opened.get(), slot, &e), SL_CARD_OK);
        CHECK_EQ(e.first_block, first_blocks[slot]);
        e.first_block = 0;
        uint8_t encoded[SL_CARD_DIR_ENTRY_SIZE];
        sl_card_dir_entry_encode(&e, encoded);
        CHECK(std::memcmp(encoded, bytes[slot].data(), sizeof encoded) == 0);
        std::string blocks(bytes[slot].size() - SL_CARD_GCI_HEADER_SIZE, '\0');
        REQUIRE_EQ(sl_card_image_read_file(opened.get(), slot, blocks.data(), blocks.size()), SL_CARD_OK);
        CHECK(blocks == bytes[slot].substr(SL_CARD_GCI_HEADER_SIZE));
    }

    // Each file as its GCI, at Dolphin's name for it, the 0x01 escaped.
    const std::string out = tmp / "out";
    r = run(tmp, store + "extract card-a " + quoted(out));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + out + "/01-GAFE-town.gci\n" + "slot 1: " + out + "/01-GAFE-a__01__b.gci\n");
    CHECK(read_host_file(out + "/01-GAFE-town.gci") == bytes[0]);
    CHECK(read_host_file(out + "/01-GAFE-a__01__b.gci") == bytes[1]);

    r = run(tmp, store + "import card-c " + quoted(image_path));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "card-c: 59 blocks, ansi, 2 files, 56 free blocks\n");

    // A folder's files in byte order of their names, on a card of Dolphin's 128 Mbit.
    r = run(tmp, store + "import card-d " + quoted(out));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + out + "/01-GAFE-a__01__b.gci\n" + "slot 1: " + out + "/01-GAFE-town.gci\n" +
                        "card-d: 2043 blocks, ansi, 2 files, 2040 free blocks\n");

    r = run(tmp, store + "add card-b " + quoted(out + "/01-GAFE-town.gci"));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + out + "/01-GAFE-town.gci\n");

    r = run(tmp, store + "remove card-a 1");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "removed slot 1\n");
    r = run(tmp, store + "remove card-c");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "removed card-c\n");

    r = run(tmp, store + "cards");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "card-a: 59 blocks, ansi, 1 file, 57 free blocks\n" +
                        "card-b: 123 blocks, sjis, 1 file, 121 free blocks\n" +
                        "card-d: 2043 blocks, ansi, 2 files, 2040 free blocks\n");
    CHECK_EQ(r.err, std::string());
}

TEST_CASE("--saves and --user-dir reach the same store") {
    TempDir tmp("user_dir");
    const std::string user = tmp / "user";
    make_card(user);
    const std::string head = "store: " + user + "/saves\n";
    Run r = run(tmp, "--user-dir " + quoted(user) + " new card-b");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "card-b: 251 blocks, ansi, 0 files, 251 free blocks\n");
    const std::string cards = "card-a: 59 blocks, ansi, 2 files, 56 free blocks\n"
                              "card-b: 251 blocks, ansi, 0 files, 251 free blocks\n";
    r = run(tmp, "--saves " + quoted(user + "/saves") + " cards");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + cards);
    r = run(tmp, "--user-dir " + quoted(user) + " cards");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + cards);
}

#if defined(SL_PLATFORM_LINUX)
TEST_CASE("--app is the port's own store below XDG_DATA_HOME, with its org when given") {
    TempDir tmp("app");
    const std::string env = "XDG_DATA_HOME=" + quoted(tmp / "xdg") + " ";
    const std::string with_org = tmp / "xdg/sonarlib/port-x/saves";
    Run r = run(tmp, "--app port-x --org sonarlib new card-a", env);
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, "store: " + with_org + "\ncard-a: 251 blocks, ansi, 0 files, 251 free blocks\n");
    CHECK(sonar::test::host_exists(with_org + "/card-a.slsave"));

    const std::string without = tmp / "xdg/port-x/saves";
    r = run(tmp, "--app port-x new card-b --mbits 4", env);
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, "store: " + without + "\ncard-b: 59 blocks, ansi, 0 files, 59 free blocks\n");
    r = run(tmp, "--saves " + quoted(without) + " cards");
    CHECK_EQ(r.out, "store: " + without + "\ncard-b: 59 blocks, ansi, 0 files, 59 free blocks\n");
}
#endif

TEST_CASE("a refusal exits 1, says why, and leaves the card and the host's files as they were") {
    TempDir tmp("refusals");
    make_card(tmp.str());
    const std::string saves = tmp / "saves";
    const std::string store = "--saves " + quoted(saves) + " ";
    const std::string head = "store: " + saves + "\n";
    const std::string image = tmp / "a.raw";
    const std::string out = tmp / "out";
    const std::string town = out + "/01-GAFE-town.gci";
    REQUIRE_EQ(run(tmp, store + "export card-a " + quoted(image)).status, 0);
    REQUIRE_EQ(run(tmp, store + "extract card-a " + quoted(out)).status, 0);
    // Slot 1's name in Dolphin's folder, holding the town's GCI.
    const std::string taken = tmp / "taken";
    write_host_file(taken + "/01-GAFE-a__01__b.gci", gci(town_entry(), 0x11));
    // Two inputs of one game, maker and name the card does not have.
    sl_card_dir_entry dup = town_entry();
    std::memcpy(dup.file_name, "dup\0", 4);
    const std::string dup_1 = tmp / "dup-1.gci";
    const std::string dup_2 = tmp / "dup-2.gci";
    write_host_file(dup_1, gci(dup, 0x33));
    write_host_file(dup_2, gci(dup, 0x44));

    const auto saves_before = snapshot(saves);
    const auto out_before = snapshot(out);
    const auto taken_before = snapshot(taken);
    const std::string image_before = read_host_file(image);
    const struct {
        std::string args;
        std::string err;
    } refusals[] = {
        {"import card-a " + quoted(image), "sl-card: card-a: " + image + ": it already exists\n"},
        {"import card-x " + quoted(image) + " --mbits 4",
         "sl-card: card-x: " + image + ": a card image keeps its own size and encoding\n"},
        {"add card-z " + quoted(town), "sl-card: card-z: no such card\n"},
        {"add card-a " + quoted(town),
         "sl-card: card-a: " + town + ": slot 0 has a file of its game, maker and name\n"},
        {"add card-a " + quoted(dup_1) + " " + quoted(dup_2),
         "sl-card: card-a: " + dup_2 + ": the same game, maker and name as " + dup_1 + "\n"},
        {"export card-a " + quoted(image), "sl-card: card-a: " + image + ": a file is there; --replace goes over it\n"},
        {"extract card-a " + quoted(out), "sl-card: card-a: " + town + ": a file is there; --replace goes over it\n"},
        {"extract card-a " + quoted(taken) + " 1 --replace",
         "sl-card: card-a: " + taken + "/01-GAFE-a__01__b.gci: holds another file than slot 1's, GAFE 01 a\\x01b\n"},
    };
    for (const auto& refusal : refusals) {
        const Run r = run(tmp, store + refusal.args);
        CHECK_EQ(r.status, 1);
        CHECK_EQ(r.out, head);
        CHECK_EQ(r.err, refusal.err);
        CHECK(snapshot(saves) == saves_before);
        CHECK(snapshot(out) == out_before);
        CHECK(snapshot(taken) == taken_before);
        CHECK(read_host_file(image) == image_before);
    }

    // With --replace the same extract goes over the files, with the same bytes.
    const Run r = run(tmp, store + "extract card-a " + quoted(out) + " --replace");
    CHECK_EQ(r.status, 0);
    CHECK(snapshot(out) == out_before);
}

TEST_CASE("a missing store is made only by new and import, after their name and input are checked") {
    TempDir tmp("missing");
    const std::string saves = tmp / "saves";
    const std::string store = "--saves " + quoted(saves) + " ";
    const std::string head = "store: " + saves + "\n";
    // 4 Mbit of zeros: its header's checksums do not hold.
    const std::string damaged = tmp / "damaged.raw";
    write_host_file(damaged, std::string(size_t{4} * SL_CARD_MBIT_BYTES, '\0'));
    const std::string not_name = "not a card name: 1 to 59 characters of a-z, 0-9, '_' and '-', not ending in "
                                 "\"-f\" and three digits";
    const struct {
        std::string args;
        std::string err;
    } refusals[] = {
        {"new \"Card A\"", "sl-card: Card A: " + not_name + "\n"},
        {"import card-f001 " + quoted(damaged), "sl-card: card-f001: " + not_name + "\n"},
        {"import card-x " + quoted(damaged),
         "sl-card: card-x: " + damaged + ": not a good card image: the card header is damaged or not a card's\n"},
        {"cards", "sl-card: no save store at " + saves + "\n"},
        {"files card-a", "sl-card: no save store at " + saves + "\n"},
        {"add card-a " + quoted(damaged), "sl-card: no save store at " + saves + "\n"},
    };
    for (const auto& refusal : refusals) {
        const Run r = run(tmp, store + refusal.args);
        CHECK_EQ(r.status, 1);
        CHECK_EQ(r.out, head);
        CHECK_EQ(r.err, refusal.err);
        CHECK(!sonar::test::host_exists(saves));
    }
}

TEST_CASE("a folder import replaces a card keeping its saves' backups, and leaves out what Dolphin leaves out") {
    TempDir tmp("folders");
    make_card(tmp.str());
    const std::string saves = tmp / "saves";
    const std::string store = "--saves " + quoted(saves) + " ";
    const std::string head = "store: " + saves + "\n";

    // Over card-a: the folder's town at slot 0, written over the old town's save, which becomes its backup with the
    // header's; the other file's save removed with its backups.
    const std::string fresh = tmp / "fresh";
    write_host_file(fresh + "/x.gci", gci(town_entry(), 0x33));
    const auto before = snapshot(saves);
    Run r = run(tmp, store + "import card-a " + quoted(fresh) + " --replace");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + fresh + "/x.gci\ncard-a: 2043 blocks, ansi, 1 file, 2041 free blocks\n");
    CHECK_EQ(r.err, std::string());
    const auto after = snapshot(saves);
    for (const char* save : {"card-a.slsave", "card-a-f000.slsave"}) {
        REQUIRE(after.count(save + std::string(".1")) == 1);
        CHECK(after.at(save + std::string(".1")) == before.at(save));
    }
    CHECK(after.count("card-a-f001.slsave") == 0);
    const std::string check = tmp / "check";
    r = run(tmp, store + "extract card-a " + quoted(check));
    CHECK_EQ(r.status, 0);
    const std::map<std::string, std::string> fresh_out = {{"01-GAFE-town.gci", gci(town_entry(), 0x33)}};
    CHECK(snapshot(check) == fresh_out);

    // A file not a GCI, and a later file of the town's game, maker and name, each warned of and left out.
    const std::string mixed = tmp / "mixed";
    write_host_file(mixed + "/a.gci", "junk");
    write_host_file(mixed + "/b.gci", gci(town_entry(), 0x11));
    write_host_file(mixed + "/c.gci", gci(town_entry(), 0x55));
    write_host_file(mixed + "/d.gci", gci(other_entry(), 0x22));
    r = run(tmp, store + "import card-m " + quoted(mixed));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + mixed + "/b.gci\nslot 1: " + mixed +
                        "/d.gci\ncard-m: 2043 blocks, ansi, 2 files, 2040 free blocks\n");
    CHECK_EQ(r.err, "sl-card: warning: " + mixed +
                        "/a.gci: not a GCI: the data ends before its header says; left out\n" + "sl-card: warning: " +
                        mixed + "/c.gci: the same game, maker and name as " + mixed + "/b.gci; left out\n");
    const std::string mixed_out = tmp / "mixed-out";
    r = run(tmp, store + "extract card-m " + quoted(mixed_out));
    CHECK_EQ(r.status, 0);
    const std::map<std::string, std::string> kept = {{"01-GAFE-a__01__b.gci", gci(other_entry(), 0x22)},
                                                     {"01-GAFE-town.gci", gci(town_entry(), 0x11)}};
    CHECK(snapshot(mixed_out) == kept);

    // Shift JIS only when every file is of a Japanese game; an empty folder makes an ANSI card.
    sl_card_dir_entry japanese = town_entry();
    japanese.game_code[3] = 'J';
    const std::string japan = tmp / "japan";
    write_host_file(japan + "/town.gci", gci(japanese, 0x11));
    r = run(tmp, store + "import card-j " + quoted(japan));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + japan + "/town.gci\ncard-j: 2043 blocks, sjis, 1 file, 2041 free blocks\n");
    write_host_file(japan + "/other.gci", gci(other_entry(), 0x22));
    r = run(tmp, store + "import card-k " + quoted(japan));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 0: " + japan + "/other.gci\nslot 1: " + japan +
                        "/town.gci\ncard-k: 2043 blocks, ansi, 2 files, 2040 free blocks\n");
    const std::string empty = tmp / "empty";
    REQUIRE(std::filesystem::create_directory(empty));
    r = run(tmp, store + "import card-e " + quoted(empty));
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "card-e: 2043 blocks, ansi, 0 files, 2043 free blocks\n");
}

TEST_CASE("extract refuses two files of one name before any write, and makes its folder when nothing is extracted") {
    TempDir tmp("extract");
    const std::string saves = tmp / "saves";
    const std::string store = "--saves " + quoted(saves) + " ";
    const std::string head = "store: " + saves + "\n";
    // Game "CD-E" with name "x", and game "CD" cut at a NUL with name "E-x": both are "01-CD-E-x.gci".
    sl_card_dir_entry dashed = other_entry();
    std::memcpy(dashed.game_code, "CD-E", 4);
    std::memset(dashed.file_name, 0, sizeof dashed.file_name);
    std::memcpy(dashed.file_name, "x", 1);
    sl_card_dir_entry cut = dashed;
    std::memcpy(cut.game_code, "CD\0\0", 4);
    std::memcpy(cut.file_name, "E-x", 3);
    const std::string in = tmp / "in";
    write_host_file(in + "/a.gci", gci(dashed, 0x11));
    write_host_file(in + "/b.gci", gci(cut, 0x22));
    REQUIRE_EQ(run(tmp, store + "import card-x " + quoted(in)).status, 0);

    const std::string out = tmp / "out";
    Run r = run(tmp, store + "extract card-x " + quoted(out));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out, head);
    CHECK_EQ(r.err,
             "sl-card: card-x: " + out + "/01-CD-E-x.gci: slot 1's file, CD 01 E-x, takes the name slot 0's took\n");
    CHECK(!sonar::test::host_exists(out));

    // The name compared in either case: a game "cd-e" takes it too.
    sl_card_dir_entry lower = dashed;
    std::memcpy(lower.game_code, "cd-e", 4);
    write_host_file(in + "/b.gci", gci(lower, 0x22));
    REQUIRE_EQ(run(tmp, store + "import card-y " + quoted(in)).status, 0);
    r = run(tmp, store + "extract card-y " + quoted(out));
    CHECK_EQ(r.status, 1);
    CHECK_EQ(r.out, head);
    CHECK_EQ(r.err,
             "sl-card: card-y: " + out + "/01-cd-e-x.gci: slot 1's file, cd-e 01 x, takes the name slot 0's took\n");
    CHECK(!sonar::test::host_exists(out));

    // One of the two, by its slot, goes out.
    r = run(tmp, store + "extract card-x " + quoted(out) + " 1");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head + "slot 1: " + out + "/01-CD-E-x.gci\n");
    const std::map<std::string, std::string> one = {{"01-CD-E-x.gci", gci(cut, 0x22)}};
    CHECK(snapshot(out) == one);

    // No file of the game: the folder is made, empty.
    const std::string none = tmp / "none";
    r = run(tmp, store + "extract card-x " + quoted(none) + " --game GAFE");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, head);
    CHECK_EQ(r.err, std::string());
    CHECK(sonar::test::host_exists(none));
    CHECK(snapshot(none).empty());
}

TEST_CASE("cards names a card whose header save is damaged, with why") {
    TempDir tmp("damaged");
    make_card(tmp.str());
    // card-b's header save, of 3 bytes where a header has 38.
    sl_save_store store{};
    const bool opened = open_store(tmp.str(), store);
    const uint8_t short_header[3] = {};
    const sl_save_section section{"card.header", 1, short_header, sizeof short_header};
    sl_save_write_desc write{};
    write.name = "card-b";
    write.sections = &section;
    write.section_count = 1;
    const bool written = opened && sl_save_write(store, &write) == SL_OK;
    close_store(store);
    REQUIRE(written);
    const std::string saves = tmp / "saves";
    const Run r = run(tmp, "--saves " + quoted(saves) + " cards");
    CHECK_EQ(r.status, 0);
    CHECK_EQ(r.out, "store: " + saves + "\ncard-a: 59 blocks, ansi, 2 files, 56 free blocks\ncard-b: damaged\n");
}

TEST_CASE("a usage error exits 2 with the usage, and opens no store") {
    TempDir tmp("usage");
    const std::string saves = tmp / "saves";
    const std::string store = "--saves " + quoted(saves) + " ";
    const struct {
        std::string args;
        const char* reason;
    } errors[] = {
        {"cards", "sl-card: give one store: --app, --user-dir or --saves\n"},
        {store + "--user-dir " + quoted(tmp / "user") + " cards",
         "sl-card: give one store: --app, --user-dir or --saves\n"},
        {store + "frob card-a", "sl-card: an unknown command\n"},
        {store + "new card-a --mbits 5", "sl-card: --mbits is 4, 8, 16, 32, 64 or 128\n"},
        {store + "add card-a x.gci --game GAF", "sl-card: --game is a game code of four characters\n"},
        {store + "new card-a --mbits 4 --mbits 8", "sl-card: an option is given twice\n"},
        {store + "export card-a a.raw --replace --replace", "sl-card: --replace is given twice\n"},
    };
    for (const auto& error : errors) {
        const Run r = run(tmp, error.args);
        CHECK_EQ(r.status, 2);
        CHECK_EQ(r.out, std::string());
        CHECK_EQ(r.err.substr(0, std::strlen(error.reason)), std::string(error.reason));
        CHECK_EQ(r.err.substr(std::strlen(error.reason), std::strlen(usage_start)), std::string(usage_start));
        CHECK(!sonar::test::host_exists(saves));
    }
}
