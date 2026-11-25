// SPDX-License-Identifier: GPL-3.0-or-later
// sl-card: the memory cards in a port's save store (kits/card, sonar/kit/card/store.h), listed, made from Dolphin's
// card images and GCI folders, given GCI, GCS and SAV files, and exported and extracted for Dolphin.
#include "fs/host_io.hpp"
#include "tool_options.hpp"

#include <sonar/kit/card/store.h>
#include <sonar/base/config.h>
#include <sonar/os.h>
#include <sonar/sonar.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = sonar::fs;

constexpr uint32_t blocks_per_mbit = SL_CARD_MBIT_BYTES / SL_CARD_BLOCK_SIZE;

constexpr std::string_view usage_text =
    "usage: sl-card (--app <name> [--org <name>] | --user-dir <dir> | --saves <dir>) <command>\n"
    "  cards                                   the store's cards\n"
    "  files <card>                            a card's files\n"
    "  new <card> [--mbits <n>] [--encoding ansi|sjis]\n"
    "  import <card> <image | folder> [--replace] [--mbits <n>] [--encoding ansi|sjis]\n"
    "  add <card> <file | folder | image>... [--game <code>] [--replace]\n"
    "  export <card> <image> [--replace]\n"
    "  extract <card> <folder> [<slot>...] [--game <code>] [--replace]\n"
    "  remove <card> [<slot>...]\n"
    "\n"
    "The store is a port's: --app and --org as the port names them, the port's --user-dir, or with\n"
    "--saves the store's directory. Quit the game first: a running port holds the cards its slots name.\n"
    "Exits 0 when done, 1 when refused or failed, 2 for a usage error.\n";

void usage() { std::fwrite(usage_text.data(), 1, usage_text.size(), stderr); }

// The command line: the options, then the command and its words.
struct Args {
    const char* app = nullptr;
    const char* org = nullptr;
    const char* user_dir = nullptr;
    const char* saves = nullptr;
    const char* mbits_text = nullptr;
    const char* encoding_text = nullptr;
    const char* game = nullptr;
    bool replace = false;
    std::vector<const char*> words;

    uint16_t mbits = 0;
    uint16_t encoding = 0;
    std::vector<uint32_t> slots; // extract's and remove's, in slot order, each once
};

enum Option : unsigned { opt_mbits = 1, opt_encoding = 2, opt_game = 4, opt_replace = 8 };

struct Command {
    const char* name;
    size_t min_words; // the command's words, its name included
    size_t max_words; // 0: any number from min_words
    size_t slots_at;  // the word its slots start at, or 0 for none
    unsigned options;
};

constexpr Command commands[] = {
    {"cards", 1, 1, 0, 0},
    {"files", 2, 2, 0, 0},
    {"new", 2, 2, 0, opt_mbits | opt_encoding},
    {"import", 3, 3, 0, opt_replace | opt_mbits | opt_encoding},
    {"add", 3, 0, 0, opt_game | opt_replace},
    {"export", 3, 3, 0, opt_replace},
    {"extract", 3, 0, 3, opt_game | opt_replace},
    {"remove", 2, 0, 2, 0},
};

bool usage_error(const char* reason) {
    std::fprintf(stderr, "sl-card: %s\n", reason);
    return false;
}

// Reads the command line into `a`, or false for a usage error, said on stderr.
bool parse(int argc, char** argv, Args& a, const Command*& command) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg.substr(0, 2) != "--") {
            a.words.push_back(argv[i]);
            continue;
        }
        if (arg == "--replace") {
            if (a.replace)
                return usage_error("--replace is given twice");
            a.replace = true;
            continue;
        }
        const char** value = arg == "--app"        ? &a.app
                             : arg == "--org"      ? &a.org
                             : arg == "--user-dir" ? &a.user_dir
                             : arg == "--saves"    ? &a.saves
                             : arg == "--mbits"    ? &a.mbits_text
                             : arg == "--encoding" ? &a.encoding_text
                             : arg == "--game"     ? &a.game
                                                   : nullptr;
        if (!value)
            return usage_error("an unknown option");
        if (*value)
            return usage_error("an option is given twice");
        if (i + 1 == argc)
            return usage_error("an option has no value");
        *value = argv[++i];
    }
    if ((a.app ? 1 : 0) + (a.user_dir ? 1 : 0) + (a.saves ? 1 : 0) != 1)
        return usage_error("give one store: --app, --user-dir or --saves");
    if (a.org && !a.app)
        return usage_error("--org needs --app");
    if (a.words.empty())
        return usage_error("no command");
    command = nullptr;
    for (const Command& c : commands)
        if (std::strcmp(a.words[0], c.name) == 0)
            command = &c;
    if (!command)
        return usage_error("an unknown command");
    if (a.words.size() < command->min_words || (command->max_words != 0 && a.words.size() > command->max_words))
        return usage_error("the command's arguments are wrong");
    const bool given[] = {a.mbits_text != nullptr, a.encoding_text != nullptr, a.game != nullptr, a.replace};
    for (unsigned bit = 0; bit < 4; ++bit)
        if (given[bit] && (command->options & (1u << bit)) == 0)
            return usage_error("an option the command does not take");
    if (a.mbits_text) {
        const std::string_view m = a.mbits_text;
        if (m != "4" && m != "8" && m != "16" && m != "32" && m != "64" && m != "128")
            return usage_error("--mbits is 4, 8, 16, 32, 64 or 128");
        a.mbits = static_cast<uint16_t>(std::atoi(a.mbits_text));
    }
    if (a.encoding_text) {
        const std::string_view e = a.encoding_text;
        if (e != "ansi" && e != "sjis")
            return usage_error("--encoding is ansi or sjis");
        a.encoding = e == "sjis" ? 1 : 0;
    }
    if (a.game && std::strlen(a.game) != 4)
        return usage_error("--game is a game code of four characters");
    for (size_t i = command->slots_at; command->slots_at != 0 && i < a.words.size(); ++i) {
        const std::string_view s = a.words[i];
        uint32_t slot = 0;
        for (const char c : s)
            slot = c >= '0' && c <= '9' && slot < 1000 ? slot * 10 + static_cast<uint32_t>(c - '0') : 1000;
        if (s.empty() || slot >= SL_CARD_MAX_FILES)
            return usage_error("a slot is 0 to 126");
        a.slots.push_back(slot);
    }
    std::sort(a.slots.begin(), a.slots.end());
    a.slots.erase(std::unique(a.slots.begin(), a.slots.end()), a.slots.end());
    return true;
}

// Refuses or fails: "sl-card: <card>: <what>: <reason>" on stderr, `what` left out when null. Returns 1.
int refuse(const char* card, const char* what, const char* reason) {
    if (what)
        std::fprintf(stderr, "sl-card: %s: %s: %s\n", card, what, reason);
    else
        std::fprintf(stderr, "sl-card: %s: %s\n", card, reason);
    return 1;
}

constexpr const char* bad_name =
    "not a card name: 1 to 59 characters of a-z, 0-9, '_' and '-', not ending in \"-f\" and three digits";

// A store result's reason. The tool's own arguments are good, so a bad argument is the card's name.
const char* reason(sl_memcard_result result) {
    return result == SL_MEMCARD_FATAL_ERROR ? bad_name : sl_memcard_result_string(result);
}

// "sl-card: warning: <what>: <reason>; left out" on stderr.
void leave_out(const std::string& what, const std::string& reason) {
    std::fprintf(stderr, "sl-card: warning: %s: %s; left out\n", what.c_str(), reason.c_str());
}

// Bytes up to the first NUL, each outside printable ASCII as \xNN.
std::string printable(const uint8_t* bytes, size_t size) {
    std::string out;
    for (size_t i = 0; i < size && bytes[i] != 0; ++i) {
        if (bytes[i] >= 0x20 && bytes[i] < 0x7f) {
            out += static_cast<char>(bytes[i]);
        } else {
            char hex[5];
            std::snprintf(hex, sizeof hex, "\\x%02x", static_cast<unsigned>(bytes[i]));
            out += hex;
        }
    }
    return out;
}

// A file's game, maker and name, for messages.
std::string identity(const sl_card_dir_entry& e) {
    return printable(e.game_code, 4) + " " + printable(e.maker_code, 2) + " " + printable(e.file_name, 32);
}

const char* encoding_name(uint16_t encoding) { return encoding == 0 ? "ansi" : "sjis"; }

void print_card(const char* card, const sl_card_image_info& info) {
    std::printf("%s: %u blocks, %s, %u file%s, %u free block%s\n", card, static_cast<unsigned>(info.blocks),
                encoding_name(info.encoding), static_cast<unsigned>(info.file_count), info.file_count == 1 ? "" : "s",
                static_cast<unsigned>(info.free_blocks), info.free_blocks == 1 ? "" : "s");
}

// The host's local time in console ticks, counted at the GameCube's rate with no os running: a new card's format
// time. 0 before 2000.
uint64_t now_ticks() {
    const std::time_t seconds = std::time(nullptr);
    std::tm tm{};
#if defined(SL_PLATFORM_WINDOWS)
    localtime_s(&tm, &seconds);
#else
    localtime_r(&seconds, &tm);
#endif
    sl_os_calendar calendar{};
    calendar.year = tm.tm_year + 1900;
    calendar.month = tm.tm_mon + 1;
    calendar.day = tm.tm_mday;
    calendar.hour = tm.tm_hour;
    calendar.minute = tm.tm_min;
    calendar.second = tm.tm_sec > 59 ? 59 : tm.tm_sec; // a leap second
    uint64_t ticks = 0;
    return sl_os_calendar_to_ticks(&calendar, &ticks) == SL_OK ? ticks : 0;
}

// A new card's format: a serial from its name and the host's clock, the device ID 0.
sl_card_format_desc new_format(const char* card, uint16_t mbits, uint16_t encoding) {
    sl_card_format_desc format{};
    format.size_mbits = mbits;
    format.encoding = encoding;
    sl_memcard_store_new_serial(card, now_ticks(), format.serial);
    return format;
}

// The store the options name, opened at the mount "saves:".
class Store {
  public:
    Store() = default;
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;
    ~Store() {
        if (store_.id != 0)
            sl_save_store_close(store_);
        if (started_)
            sl_fs_shutdown();
    }

    // Finds the store the options name and prints its host path. False, said on stderr, when it cannot be found.
    bool locate(const Args& a) {
        sl_fs_desc desc{};
        desc.org_name = a.org;
        desc.app_name = a.app;
        desc.user_root = a.user_dir;
        desc.io_threads = 1;
        desc.flags = SL_FS_INIT_NO_USER_MOUNT;
        sl_result result = sl_fs_init(&desc);
        if (result != SL_OK) {
            std::fprintf(stderr, "sl-card: cannot find the store: %s\n", sl_result_string(result));
            return false;
        }
        started_ = true;
        std::string host = a.saves ? a.saves : "";
        if (!a.saves) {
            char path[4096];
            if ((result = sl_fs_user_dir(SL_USER_DIR_SAVES, path, sizeof path, nullptr)) != SL_OK) {
                std::fprintf(stderr, "sl-card: cannot find the store: %s\n", sl_result_string(result));
                return false;
            }
            host = path;
        }
        host_ = std::move(host);
        std::printf("store: %s\n", host_.c_str());
        std::fflush(stdout); // before any message on stderr, also when stdout is a pipe
        return true;
    }

    // Opens the store locate found. `create` makes its directory when missing; otherwise a missing directory is
    // refused. False, said on stderr, when it cannot be opened.
    bool open(bool create) {
        if (!create && fs::host_stat(host_.c_str()).kind != fs::HostKind::directory) {
            std::fprintf(stderr, "sl-card: no save store at %s\n", host_.c_str());
            return false;
        }
        const sl_mount_desc mount{.name = "saves",
                                  .host_path = host_.c_str(),
                                  .flags = SL_MOUNT_WRITABLE | (create ? SL_MOUNT_CREATE : 0u),
                                  .importer = nullptr,
                                  .importer_version = 0};
        sl_mount mounted{};
        sl_save_store_desc store{};
        store.path = "saves:";
        sl_result result;
        if ((result = sl_fs_mount(&mount, &mounted)) != SL_OK ||
            (result = sl_save_store_open(&store, &store_)) != SL_OK) {
            std::fprintf(stderr, "sl-card: cannot open the store at %s: %s\n", host_.c_str(), sl_result_string(result));
            return false;
        }
        return true;
    }

    sl_save_store get() const { return store_; }

  private:
    std::string host_;
    sl_save_store store_{};
    bool started_ = false;
};

// A card's file: its slot, its entry, and its GCI bytes.
struct CardFile {
    uint32_t slot;
    sl_card_dir_entry entry;
    std::vector<uint8_t> gci;
};

sl_memcard_result read_card_files(sl_save_store store, const char* card, std::vector<CardFile>& out) {
    const auto collect = [](void* user, uint32_t file_no, const sl_card_dir_entry* entry, const void* gci,
                            size_t size) {
        const auto* bytes = static_cast<const uint8_t*>(gci);
        static_cast<std::vector<CardFile>*>(user)->push_back({file_no, *entry, {bytes, bytes + size}});
        return 0;
    };
    return sl_memcard_store_files(store, card, collect, &out);
}

// A card's next calls load it again, and log again what its first load logged: shown once.
void quiet_card_log() { sl_log_set_level("card", SL_LOG_ERROR); }

// A card file read from the host: where it was read from, its entry and its GCI bytes.
struct InputFile {
    std::string from;
    sl_card_dir_entry entry;
    std::vector<uint8_t> gci;
};

bool is_gci_name(std::string_view name) {
    if (name.size() < 4)
        return false;
    std::string end(name.substr(name.size() - 4));
    for (char& c : end)
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    return end == ".gci";
}

// A folder's ".gci" files, in any case and not its subfolders, in byte order of their names, as Dolphin loads them.
bool list_gci_files(const std::string& folder, std::vector<std::string>& names) {
    const auto collect = [](void* user, const char* name, bool is_directory) {
        if (!is_directory && is_gci_name(name))
            static_cast<std::vector<std::string>*>(user)->push_back(name);
        return true;
    };
    if (fs::host_list(folder.c_str(), collect, &names) != SL_OK)
        return false;
    std::sort(names.begin(), names.end());
    return true;
}

// The entry and blocks as one GCI.
std::vector<uint8_t> make_gci(const sl_card_dir_entry& entry, const uint8_t* blocks) {
    std::vector<uint8_t> gci(SL_CARD_GCI_HEADER_SIZE + size_t{entry.block_count} * SL_CARD_BLOCK_SIZE);
    sl_card_dir_entry_encode(&entry, gci.data());
    std::memcpy(gci.data() + SL_CARD_GCI_HEADER_SIZE, blocks, gci.size() - SL_CARD_GCI_HEADER_SIZE);
    return gci;
}

// Reads a folder's GCI files into `out` as Dolphin loads the folder (GCMemcardDirectory): a file that cannot be read
// or is not a GCI, and a later file of the same game, maker and name, is named in a warning on stderr and left out.
// Refused, said on stderr, when the folder cannot be listed.
bool read_folder(const char* card, const std::string& folder, std::vector<InputFile>& out) {
    std::vector<std::string> names;
    if (!list_gci_files(folder, names)) {
        refuse(card, folder.c_str(), "cannot read the folder");
        return false;
    }
    std::vector<InputFile> kept;
    for (const std::string& name : names) {
        InputFile f;
        f.from = folder + "/" + name;
        sonar::ByteBuffer bytes;
        if (fs::host_read_file(f.from.c_str(), bytes) != SL_OK) {
            leave_out(f.from, "cannot read the file");
            continue;
        }
        if (const sl_card_result r = sl_card_gci_read(bytes.data(), bytes.size(), &f.entry); r != SL_CARD_OK) {
            leave_out(f.from, std::string("not a GCI: ") + sl_card_result_string(r));
            continue;
        }
        const auto first = std::find_if(kept.begin(), kept.end(), [&](const InputFile& k) {
            return sl_card_dir_entry_same_file(&k.entry, &f.entry);
        });
        if (first != kept.end()) {
            leave_out(f.from, "the same game, maker and name as " + first->from);
            continue;
        }
        f.gci.assign(bytes.data(), bytes.data() + bytes.size());
        kept.push_back(std::move(f));
    }
    for (InputFile& f : kept)
        out.push_back(std::move(f));
    return true;
}

// Reads a card image's files, its bytes read from `path`, into `out`. Refused, said on stderr, when the image does
// not open or a file does not read.
bool read_image(const char* card, const char* path, const sonar::ByteBuffer& bytes, std::vector<InputFile>& out) {
    sl_card_image* raw = nullptr;
    sl_card_result r = sl_card_image_open(bytes.data(), bytes.size(), &raw);
    const std::unique_ptr<sl_card_image, decltype(&sl_card_image_close)> image(raw, &sl_card_image_close);
    for (uint32_t slot = 0; r == SL_CARD_OK && slot < SL_CARD_MAX_FILES; ++slot) {
        InputFile f;
        if (sl_card_image_entry(image.get(), slot, &f.entry) != SL_CARD_OK)
            continue;
        std::vector<uint8_t> blocks(size_t{f.entry.block_count} * SL_CARD_BLOCK_SIZE);
        r = sl_card_image_read_file(image.get(), slot, blocks.data(), blocks.size());
        f.from = std::string(path) + " slot " + std::to_string(slot);
        f.gci = make_gci(f.entry, blocks.data());
        out.push_back(std::move(f));
    }
    if (r != SL_CARD_OK) {
        refuse(card, path, (std::string("not a good card image: ") + sl_card_result_string(r)).c_str());
        return false;
    }
    return true;
}

// Reads add's input into `out`: a folder's GCI files, a card image's files, or one GCI, GCS or SAV file, told apart
// by its size (a card image's is a multiple of the block) and its magic. Refused, said on stderr, when it cannot be
// read or is none of them.
bool read_input(const char* card, const char* path, std::vector<InputFile>& out) {
    const fs::HostKind kind = fs::host_stat(path).kind;
    if (kind == fs::HostKind::directory)
        return read_folder(card, path, out);
    sonar::ByteBuffer bytes;
    if (kind != fs::HostKind::file || fs::host_read_file(path, bytes) != SL_OK) {
        refuse(card, path, "cannot read the file");
        return false;
    }
    if (bytes.size() % SL_CARD_BLOCK_SIZE == 0)
        return read_image(card, path, bytes, out);
    InputFile f;
    f.from = path;
    size_t blocks_offset = 0;
    const sl_card_result r = sl_card_savefile_read(bytes.data(), bytes.size(), &f.entry, &blocks_offset);
    if (r != SL_CARD_OK) {
        refuse(card, path, (std::string("not a GCI, GCS or SAV file: ") + sl_card_result_string(r)).c_str());
        return false;
    }
    f.gci = make_gci(f.entry, bytes.data() + blocks_offset);
    out.push_back(std::move(f));
    return true;
}

// Whether two paths are the same with their ASCII letters compared in either case, as the file systems of Windows and
// macOS compare names.
bool same_in_any_case(std::string_view x, std::string_view y) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    return std::equal(x.begin(), x.end(), y.begin(), y.end(), [&](char p, char q) { return lower(p) == lower(q); });
}

bool of_game(const sl_card_dir_entry& entry, const char* game) {
    return !game || std::memcmp(entry.game_code, game, 4) == 0;
}

int cards(Store& s) {
    std::vector<std::string> names;
    const auto collect = [](void* user, const char* card) {
        static_cast<std::vector<std::string>*>(user)->push_back(card);
        return 0;
    };
    const sl_memcard_result r = sl_memcard_store_cards(s.get(), collect, &names);
    if (r != SL_MEMCARD_READY) {
        std::fprintf(stderr, "sl-card: cannot list the cards: %s\n", reason(r));
        return 1;
    }
    for (const std::string& name : names) {
        sl_card_image_info info;
        const sl_memcard_result got = sl_memcard_store_info(s.get(), name.c_str(), &info);
        if (got == SL_MEMCARD_READY)
            print_card(name.c_str(), info);
        else
            std::printf("%s: %s\n", name.c_str(), reason(got));
    }
    return 0;
}

int files(Store& s, const char* card) {
    std::vector<CardFile> list;
    const sl_memcard_result r = read_card_files(s.get(), card, list);
    if (r != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    for (const CardFile& f : list) {
        const sl_card_dir_entry& e = f.entry;
        sl_os_calendar t;
        sl_os_ticks_to_calendar(uint64_t{e.time} * sl_os_time_base_hz(), &t);
        std::printf("%3u %s %s %4u %04d-%02d-%02d %02d:%02d:%02d %s\n", static_cast<unsigned>(f.slot),
                    printable(e.game_code, 4).c_str(), printable(e.maker_code, 2).c_str(),
                    static_cast<unsigned>(e.block_count), t.year, t.month, t.day, t.hour, t.minute, t.second,
                    printable(e.file_name, SL_CARD_NAME_MAX_LEN).c_str());
        const size_t data_size = f.gci.size() - SL_CARD_GCI_HEADER_SIZE;
        if (e.comment_address != SL_CARD_ADDRESS_NONE && e.comment_address <= data_size &&
            data_size - e.comment_address >= 64) {
            const uint8_t* comment = f.gci.data() + SL_CARD_GCI_HEADER_SIZE + e.comment_address;
            std::printf("    \"%s\" \"%s\"\n", printable(comment, 32).c_str(), printable(comment + 32, 32).c_str());
        }
    }
    return 0;
}

int make_new(Store& s, const char* card, const Args& a) {
    const sl_card_format_desc format = new_format(card, a.mbits ? a.mbits : 16, a.encoding);
    sl_memcard_result r = sl_memcard_store_create(s.get(), card, &format, 0);
    if (r != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    sl_card_image_info info;
    if ((r = sl_memcard_store_info(s.get(), card, &info)) != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    print_card(card, info);
    return 0;
}

// import's input, read and checked before the store is opened, so a refused import makes no store directory: a
// folder's files and the card's format, or an image.
struct ImportInput {
    bool folder = false;
    std::vector<InputFile> files; // the folder's, in the order they go to slots 0 up
    sl_card_format_desc format{};
    sonar::ByteBuffer image;
};

// Reads and checks import's input as the store will: a folder's files and their space on the card, or an image that
// opens, whose files read and each have a name of their own. 1, said on stderr, when it is refused.
int read_import(const char* card, const char* path, const Args& a, ImportInput& in) {
    const fs::HostKind kind = fs::host_stat(path).kind;
    if (kind == fs::HostKind::directory) {
        in.folder = true;
        if (!read_folder(card, path, in.files))
            return 1;
        bool japanese = !in.files.empty();
        uint32_t blocks = 0;
        for (const InputFile& f : in.files) {
            japanese = japanese && f.entry.game_code[3] == 'J';
            blocks += f.entry.block_count;
        }
        const uint16_t mbits = a.mbits ? a.mbits : SL_CARD_MAX_MBITS;
        if (in.files.size() > SL_CARD_MAX_FILES)
            return refuse(card, path, sl_memcard_result_string(SL_MEMCARD_NO_ENTRY));
        if (blocks > uint32_t{mbits} * blocks_per_mbit - SL_CARD_SYSTEM_BLOCKS)
            return refuse(card, path, sl_memcard_result_string(SL_MEMCARD_INSUFFICIENT_SPACE));
        in.format = new_format(card, mbits, a.encoding_text ? a.encoding : static_cast<uint16_t>(japanese ? 1 : 0));
        return 0;
    }
    if (kind != fs::HostKind::file || fs::host_read_file(path, in.image) != SL_OK)
        return refuse(card, path, "cannot read the file");
    if (a.mbits_text || a.encoding_text)
        return refuse(card, path, "a card image keeps its own size and encoding");
    std::vector<InputFile> files;
    if (!read_image(card, path, in.image, files))
        return 1;
    for (size_t i = 0; i < files.size(); ++i)
        for (size_t j = 0; j < i; ++j)
            if (sl_card_dir_entry_same_file(&files[j].entry, &files[i].entry))
                return refuse(card, path,
                              (std::string("not a good card image: ") + sl_card_result_string(SL_CARD_EXISTS)).c_str());
    return 0;
}

// import of the input read_import read: the folder's files at slots 0 up, or the image.
int import(Store& s, const char* card, const char* path, const ImportInput& in, const Args& a) {
    const uint32_t flags = a.replace ? SL_MEMCARD_STORE_REPLACE : 0;
    sl_memcard_result r;
    if (in.folder) {
        std::vector<const void*> gcis;
        std::vector<size_t> sizes;
        for (const InputFile& f : in.files) {
            gcis.push_back(f.gci.data());
            sizes.push_back(f.gci.size());
        }
        r = sl_memcard_store_import_gcis(s.get(), card, &in.format, gcis.data(), sizes.data(),
                                         static_cast<uint32_t>(gcis.size()), flags);
    } else {
        r = sl_memcard_store_import_image(s.get(), card, in.image.data(), in.image.size(), flags);
    }
    if (r != SL_MEMCARD_READY)
        return refuse(card, path, reason(r));
    for (size_t i = 0; i < in.files.size(); ++i)
        std::printf("slot %zu: %s\n", i, in.files[i].from.c_str());
    sl_card_image_info info;
    if ((r = sl_memcard_store_info(s.get(), card, &info)) != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    print_card(card, info);
    return 0;
}

int add(Store& s, const char* card, const Args& a) {
    sl_card_image_info info;
    sl_memcard_result r = sl_memcard_store_info(s.get(), card, &info);
    if (r != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    quiet_card_log();
    std::vector<CardFile> on_card;
    if ((r = read_card_files(s.get(), card, on_card)) != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));

    std::vector<InputFile> inputs;
    for (size_t i = 2; i < a.words.size(); ++i) {
        std::vector<InputFile> read;
        if (!read_input(card, a.words[i], read))
            return 1;
        for (InputFile& f : read)
            if (of_game(f.entry, a.game))
                inputs.push_back(std::move(f));
    }

    // Where each goes, as the store places it: over the file of its game, maker and name, else at the first free
    // slot; then the space.
    const sl_card_dir_entry* slots[SL_CARD_MAX_FILES] = {};
    for (const CardFile& f : on_card)
        slots[f.slot] = &f.entry;
    uint32_t used = uint32_t{info.blocks} - info.free_blocks;
    for (size_t i = 0; i < inputs.size(); ++i) {
        const sl_card_dir_entry& e = inputs[i].entry;
        for (size_t j = 0; j < i; ++j)
            if (sl_card_dir_entry_same_file(&inputs[j].entry, &e))
                return refuse(card, inputs[i].from.c_str(),
                              ("the same game, maker and name as " + inputs[j].from).c_str());
        uint32_t at = 0;
        while (at < SL_CARD_MAX_FILES && !(slots[at] && sl_card_dir_entry_same_file(slots[at], &e)))
            ++at;
        if (at < SL_CARD_MAX_FILES) {
            if (!a.replace)
                return refuse(card, inputs[i].from.c_str(),
                              ("slot " + std::to_string(at) + " has a file of its game, maker and name").c_str());
            used -= slots[at]->block_count;
        } else {
            at = 0;
            while (at < SL_CARD_MAX_FILES && slots[at])
                ++at;
            if (at == SL_CARD_MAX_FILES)
                return refuse(card, inputs[i].from.c_str(), sl_memcard_result_string(SL_MEMCARD_NO_ENTRY));
        }
        if (e.block_count > info.blocks - used)
            return refuse(card, inputs[i].from.c_str(), sl_memcard_result_string(SL_MEMCARD_INSUFFICIENT_SPACE));
        used += e.block_count;
        slots[at] = &e;
    }

    for (size_t i = 0; i < inputs.size(); ++i) {
        uint32_t slot = 0;
        r = sl_memcard_store_add_gci(s.get(), card, inputs[i].gci.data(), inputs[i].gci.size(),
                                     a.replace ? SL_MEMCARD_STORE_REPLACE : 0, &slot);
        if (r != SL_MEMCARD_READY) {
            std::fprintf(stderr, "sl-card: %s: %s: %s; added %zu of %zu files\n", card, inputs[i].from.c_str(),
                         reason(r), i, inputs.size());
            return 1;
        }
        std::printf("slot %u: %s\n", static_cast<unsigned>(slot), inputs[i].from.c_str());
    }
    return 0;
}

int export_card(Store& s, const char* card, const char* path, const Args& a) {
    // The largest card's size, so the card is read once.
    std::vector<uint8_t> image(size_t{SL_CARD_MAX_MBITS} * SL_CARD_MBIT_BYTES);
    size_t size = 0;
    const sl_memcard_result r = sl_memcard_store_export_image(s.get(), card, image.data(), image.size(), &size);
    if (r != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    if (!a.replace && fs::host_stat(path).kind != fs::HostKind::missing)
        return refuse(card, path, "a file is there; --replace goes over it");
    const sl_result written = fs::host_write_atomic(path, image.data(), size);
    if (written != SL_OK)
        return refuse(card, path, sl_result_string(written));
    std::printf("wrote %s\n", path);
    return 0;
}

int extract(Store& s, const char* card, const std::string& folder, const Args& a) {
    sl_card_image_info info;
    sl_memcard_result r = sl_memcard_store_info(s.get(), card, &info);
    if (r != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    quiet_card_log();
    std::vector<CardFile> all;
    if ((r = read_card_files(s.get(), card, all)) != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    std::vector<const CardFile*> chosen;
    for (const uint32_t slot : a.slots) {
        const auto f = std::find_if(all.begin(), all.end(), [&](const CardFile& c) { return c.slot == slot; });
        if (f == all.end())
            return refuse(card, ("slot " + std::to_string(slot)).c_str(), sl_memcard_result_string(SL_MEMCARD_NO_FILE));
        chosen.push_back(&*f);
    }
    if (a.slots.empty())
        for (const CardFile& f : all)
            chosen.push_back(&f);
    chosen.erase(
        std::remove_if(chosen.begin(), chosen.end(), [&](const CardFile* f) { return !of_game(f->entry, a.game); }),
        chosen.end());

    // The folder's GCIs, in the order Dolphin loads them.
    struct Existing {
        std::string path;
        bool gci;
        sl_card_dir_entry entry;
    };
    std::vector<Existing> existing;
    const fs::HostKind kind = fs::host_stat(folder.c_str()).kind;
    if (kind == fs::HostKind::file)
        return refuse(card, folder.c_str(), "not a folder");
    std::vector<std::string> names;
    if (kind == fs::HostKind::directory && !list_gci_files(folder, names))
        return refuse(card, folder.c_str(), "cannot read the folder");
    for (const std::string& name : names) {
        Existing e{folder + "/" + name, false, {}};
        sonar::ByteBuffer bytes;
        e.gci = fs::host_read_file(e.path.c_str(), bytes) == SL_OK &&
                sl_card_gci_read(bytes.data(), bytes.size(), &e.entry) == SL_CARD_OK;
        existing.push_back(std::move(e));
    }

    // Where each goes: over the first GCI of its game, maker and name, else at its own name, which must be free and
    // not one an earlier file took. Going over a file needs --replace. Every target is checked before the first write.
    std::vector<std::string> targets;
    for (const CardFile* f : chosen) {
        std::string target;
        for (const Existing& e : existing) {
            if (!e.gci || !sl_card_dir_entry_same_file(&e.entry, &f->entry))
                continue;
            if (target.empty())
                target = e.path;
            else
                std::fprintf(stderr, "sl-card: warning: %s: the same game, maker and name as %s, which Dolphin loads\n",
                             e.path.c_str(), target.c_str());
        }
        if (target.empty()) {
            char name[SL_CARD_GCI_NAME_SIZE];
            sl_card_gci_file_name(&f->entry, info.encoding, name, sizeof name, nullptr);
            target = folder + "/" + name;
            for (size_t j = 0; j < targets.size(); ++j)
                if (same_in_any_case(targets[j], target))
                    return refuse(card, target.c_str(),
                                  ("slot " + std::to_string(f->slot) + "'s file, " + identity(f->entry) +
                                   ", takes the name slot " + std::to_string(chosen[j]->slot) + "'s took")
                                      .c_str());
            if (fs::host_stat(target.c_str()).kind != fs::HostKind::missing)
                return refuse(
                    card, target.c_str(),
                    ("holds another file than slot " + std::to_string(f->slot) + "'s, " + identity(f->entry)).c_str());
        }
        if (!a.replace && fs::host_stat(target.c_str()).kind != fs::HostKind::missing)
            return refuse(card, target.c_str(), "a file is there; --replace goes over it");
        targets.push_back(std::move(target));
    }

    if (const sl_result made = fs::host_create_directories(folder.c_str()); made != SL_OK)
        return refuse(card, folder.c_str(), sl_result_string(made));
    for (size_t i = 0; i < chosen.size(); ++i) {
        const sl_result written =
            fs::host_write_atomic(targets[i].c_str(), chosen[i]->gci.data(), chosen[i]->gci.size());
        if (written != SL_OK) {
            std::fprintf(stderr, "sl-card: %s: %s: %s; wrote %zu of %zu files\n", card, targets[i].c_str(),
                         sl_result_string(written), i, chosen.size());
            return 1;
        }
        std::printf("slot %u: %s\n", static_cast<unsigned>(chosen[i]->slot), targets[i].c_str());
    }
    return 0;
}

int remove_files(Store& s, const char* card, const Args& a) {
    sl_memcard_result r;
    if (a.slots.empty()) {
        if ((r = sl_memcard_store_remove(s.get(), card)) != SL_MEMCARD_READY)
            return refuse(card, nullptr, reason(r));
        std::printf("removed %s\n", card);
        return 0;
    }
    std::vector<CardFile> all;
    if ((r = read_card_files(s.get(), card, all)) != SL_MEMCARD_READY)
        return refuse(card, nullptr, reason(r));
    quiet_card_log();
    for (const uint32_t slot : a.slots)
        if (std::none_of(all.begin(), all.end(), [&](const CardFile& f) { return f.slot == slot; }))
            return refuse(card, ("slot " + std::to_string(slot)).c_str(), sl_memcard_result_string(SL_MEMCARD_NO_FILE));
    for (size_t i = 0; i < a.slots.size(); ++i) {
        if ((r = sl_memcard_store_remove_file(s.get(), card, a.slots[i])) != SL_MEMCARD_READY) {
            std::fprintf(stderr, "sl-card: %s: slot %u: %s; removed %zu of %zu files\n", card,
                         static_cast<unsigned>(a.slots[i]), reason(r), i, a.slots.size());
            return 1;
        }
        std::printf("removed slot %u\n", static_cast<unsigned>(a.slots[i]));
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (const int status = sonar::tools::answer_standard_options(argc, argv, "sl-card", usage_text); status >= 0)
        return status;
    Args a;
    const Command* command = nullptr;
    if (!parse(argc, argv, a, command)) {
        usage();
        return 2;
    }
    const std::string_view name = command->name;
    Store s;
    if (!s.locate(a))
        return 1;
    const char* card = a.words.size() > 1 ? a.words[1] : nullptr;
    // new and import make a missing store, so they check the card's name and their input first.
    const bool creates = name == "new" || name == "import";
    if (creates && !sl_memcard_store_valid_name(card))
        return refuse(card, nullptr, bad_name);
    ImportInput in;
    if (name == "import" && read_import(card, a.words[2], a, in) != 0)
        return 1;
    if (!s.open(creates))
        return 1;
    if (name == "cards")
        return cards(s);
    if (name == "files")
        return files(s, card);
    if (name == "new")
        return make_new(s, card, a);
    if (name == "import")
        return import(s, card, a.words[2], in, a);
    if (name == "add")
        return add(s, card, a);
    if (name == "export")
        return export_card(s, card, a.words[2], a);
    if (name == "extract")
        return extract(s, card, a.words[2], a);
    return remove_files(s, card, a);
}
