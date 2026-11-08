// The virtual memory card (memcard.h): each slot's card in memory, every file as its GCI bytes, written through to
// the save store, and a file a view covers in the host's layout too, once read or written. One lock guards the
// slots; it is never held across a core os call or a callback, since raising the completion interrupt may deliver
// it at once and its callback may call back in. On a game thread reading the time is a dispatch point too, so a call
// that dates an entry or may format a card reads it before it takes the lock and passes it in.
#include <sonar/base/endian.h>
#include <sonar/base/log.h>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/card/memcard.h>
#include <sonar/os.h>
#include <sonar/settings.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>

namespace {

constexpr const char* log_module = "card";
constexpr const char* gci_section = "card.gci";
constexpr const char* header_section = "card.header";
constexpr uint32_t section_version = 1;
constexpr size_t header_bytes = 32 + 2 + 2 + 2; // serial, device ID, size in megabits, encoding
constexpr uint8_t settable_permissions = SL_CARD_PERM_PUBLIC | SL_CARD_PERM_NO_COPY | SL_CARD_PERM_NO_MOVE;
constexpr uint32_t no_view = SL_MEMCARD_MAX_VIEWS;
static_assert(SL_MEMCARD_CARD_NAME_MAX == SL_SAVE_MAX_NAME - 5, "a card's saves add \"-f<slot>\" to its name");

// The slots' settings (sl_memcard_settings_bind), looked up by key on each use, as sl_shutdown forgets them.
constexpr const char* slot_keys[SL_MEMCARD_SLOTS] = {"kit.card.slot_a", "kit.card.slot_b"};
constexpr const char* slot_labels[SL_MEMCARD_SLOTS] = {"Memory card in slot A", "Memory card in slot B"};

struct File {
    bool used = false;
    sl_card_dir_entry entry{};
    sonar::Vector<uint8_t> gci;  // the entry's 64 bytes, kept encoded from `entry` when written, then the blocks
    uint32_t view = no_view;     // the view covering the file, kept with `entry`, or no_view
    sonar::Vector<uint8_t> host; // the blocks in the view's host layout, once read or written; empty before
};

struct Delivery {
    bool pending = false;
    sl_memcard_callback fn = nullptr;
    void* user = nullptr;
    int32_t result = SL_MEMCARD_READY;
};

struct Slot {
    bool inserted = false;
    bool mounted = false;
    bool broken = false; // the header save is damaged
    bool busy = false;
    char name[SL_MEMCARD_CARD_NAME_MAX + 1] = {};
    uint8_t serial[32] = {};
    uint16_t device_id = 0;
    uint16_t size_mbits = 0;
    uint16_t encoding = 0;
    uint32_t used_blocks = 0;
    int32_t result = SL_MEMCARD_NO_CARD;
    sl_memcard_callback detach = nullptr;
    void* detach_user = nullptr;
    File files[SL_CARD_MAX_FILES];
    Delivery op;
    Delivery detached;
    bool marked = false; // the slot's setting changed: the interrupt puts in `taken`
    sonar::String taken; // the slot's setting, whole, as the kit last took it
};

struct Kit {
    std::mutex m;
    bool started = false;
    sl_memcard_desc desc{}; // its views are `views`
    sl_os_irq irq{};
    sl_memcard_view views[SL_MEMCARD_MAX_VIEWS] = {}; // each prefix is its `prefixes` entry
    char prefixes[SL_MEMCARD_MAX_VIEWS][SL_CARD_NAME_MAX + 1] = {};
    Slot slots[SL_MEMCARD_SLOTS];
};

Kit& kit() {
    static Kit k;
    return k;
}

bool has_store() { return kit().desc.store.id != 0; }

// The time that dates an entry, in seconds from 2000, read before the lock.
uint32_t now_seconds() { return static_cast<uint32_t>(sl_os_ticks() / sl_os_time_base_hz()); }

uint32_t data_blocks(const Slot& s) {
    return uint32_t{s.size_mbits} * (SL_CARD_MBIT_BYTES / SL_CARD_BLOCK_SIZE) - SL_CARD_SYSTEM_BLOCKS;
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

// A card's name: 1 to SL_MEMCARD_CARD_NAME_MAX characters of a-z, 0-9, '_' and '-', not ending in "-f" and three
// digits, which reads as a file save of the card its start names (file_save_name).
bool valid_card_name(std::string_view name) {
    const size_t n = name.size();
    if (n == 0 || n > SL_MEMCARD_CARD_NAME_MAX)
        return false;
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || is_digit(c) || c == '_' || c == '-'))
            return false;
    }
    if (n < 5)
        return true;
    const std::string_view end = name.substr(n - 5);
    return !(end.substr(0, 2) == "-f" && is_digit(end[2]) && is_digit(end[3]) && is_digit(end[4]));
}

bool valid_mbits(uint32_t mbits) {
    return mbits == 4 || mbits == 8 || mbits == 16 || mbits == 32 || mbits == 64 || mbits == 128;
}

void file_save_name(const Slot& s, uint32_t file_no, char (&out)[SL_SAVE_MAX_NAME + 1]) {
    std::snprintf(out, sizeof out, "%s-f%03u", s.name, static_cast<unsigned>(file_no));
}

// ---- Who may reach a file ----

bool owns(const sl_card_dir_entry& e) {
    const sl_memcard_desc& d = kit().desc;
    return std::memcmp(e.game_code, d.game_code, 4) == 0 && std::memcmp(e.maker_code, d.maker_code, 2) == 0;
}

bool readable(const sl_card_dir_entry& e) { return owns(e) || (e.permissions & SL_CARD_PERM_PUBLIC) != 0; }

// The view covering a file: the game's, its name starting with the longest of the views' prefixes. no_view when no
// view does. Prefixes differ, so two of one length never both start a name.
uint32_t view_of(const sl_card_dir_entry& e) {
    const Kit& k = kit();
    if (!owns(e))
        return no_view;
    uint32_t view = no_view;
    size_t longest = 0;
    for (uint32_t i = 0; i < k.desc.view_count; ++i) {
        const size_t n = std::strlen(k.prefixes[i]);
        if (n > longest && std::memcmp(e.file_name, k.prefixes[i], n) == 0) {
            view = i;
            longest = n;
        }
    }
    return view;
}

// The entry naming the game's file `name`, for comparing; false when the name is longer than a card's.
bool name_entry(const char* name, sl_card_dir_entry* out) {
    if (!name || std::strlen(name) > SL_CARD_NAME_MAX)
        return false;
    std::memset(out, 0, sizeof *out);
    std::memcpy(out->game_code, kit().desc.game_code, 4);
    std::memcpy(out->maker_code, kit().desc.maker_code, 2);
    std::memcpy(out->file_name, name, std::strlen(name));
    return true;
}

// The slot holding a file the same as `key`, or SL_CARD_MAX_FILES.
uint32_t find_file(const Slot& s, const sl_card_dir_entry& key) {
    for (uint32_t i = 0; i < SL_CARD_MAX_FILES; ++i)
        if (s.files[i].used && sl_card_dir_entry_same_file(&s.files[i].entry, &key))
            return i;
    return SL_CARD_MAX_FILES;
}

// ---- The save store ----

bool write_header(const Slot& s) {
    if (!has_store())
        return true;
    uint8_t bytes[header_bytes];
    std::memcpy(bytes, s.serial, 32);
    sl_store_be16(bytes + 32, s.device_id);
    sl_store_be16(bytes + 34, s.size_mbits);
    sl_store_be16(bytes + 36, s.encoding);
    const sl_save_section section{header_section, section_version, bytes, sizeof bytes};
    sl_save_write_desc desc{};
    desc.name = s.name;
    desc.sections = &section;
    desc.section_count = 1;
    return sl_save_write(kit().desc.store, &desc) == SL_OK;
}

// Writes a file's save from its entry and blocks.
bool write_file(const Slot& s, uint32_t file_no, File& f) {
    sl_card_dir_entry_encode(&f.entry, f.gci.data());
    if (!has_store())
        return true;
    char name[SL_SAVE_MAX_NAME + 1];
    file_save_name(s, file_no, name);
    sl_save_metadata metadata{};
    metadata.saved_at_unix_ms = (int64_t{946684800} + f.entry.time) * 1000; // the card counts from 2000
    const sl_save_section section{gci_section, section_version, f.gci.data(), f.gci.size()};
    sl_save_write_desc desc{};
    desc.name = name;
    desc.metadata = metadata;
    desc.sections = &section;
    desc.section_count = 1;
    return sl_save_write(kit().desc.store, &desc) == SL_OK;
}

bool remove_file_save(const Slot& s, uint32_t file_no) {
    if (!has_store())
        return true;
    char name[SL_SAVE_MAX_NAME + 1];
    file_save_name(s, file_no, name);
    const sl_result r = sl_save_remove(kit().desc.store, name);
    return r == SL_OK || r == SL_ERROR_NOT_FOUND;
}

// Writes an entry change through, keeping the old entry when the store refuses it.
int32_t commit_entry(const Slot& s, uint32_t file_no, File& f, const sl_card_dir_entry& changed) {
    const sl_card_dir_entry old = f.entry;
    f.entry = changed;
    if (!write_file(s, file_no, f)) {
        f.entry = old;
        sl_card_dir_entry_encode(&f.entry, f.gci.data());
        return SL_MEMCARD_IO_ERROR;
    }
    return SL_MEMCARD_READY;
}

// The serial of a card formatted at `now`, in ticks, read before the lock.
void new_serial(Slot& s, uint64_t now) {
    // An FNV-1a hash of the card's name where the card keeps its flash ID, then the format time, as a card's are.
    uint64_t hash = 0xcbf29ce484222325u;
    for (const char* c = s.name; *c; ++c)
        hash = (hash ^ static_cast<uint8_t>(*c)) * 0x100000001b3u;
    std::memset(s.serial, 0, sizeof s.serial);
    for (int i = 0; i < 8; ++i)
        s.serial[i] = static_cast<uint8_t>(hash >> (56 - 8 * i));
    sl_store_be32(s.serial + 12, static_cast<uint32_t>(now >> 32));
    sl_store_be32(s.serial + 16, static_cast<uint32_t>(now));
}

struct NameList {
    const char* prefix;
    size_t prefix_length;
    sonar::Vector<uint32_t> slots;
    bool failed = false;
};

int collect_file_save(void* user, const char* name) {
    auto* list = static_cast<NameList*>(user);
    if (std::strncmp(name, list->prefix, list->prefix_length) != 0)
        return 0;
    const char* digits = name + list->prefix_length;
    if (std::strlen(digits) != 3)
        return 0;
    uint32_t n = 0;
    for (int i = 0; i < 3; ++i) {
        if (digits[i] < '0' || digits[i] > '9')
            return 0;
        n = n * 10 + static_cast<uint32_t>(digits[i] - '0');
    }
    if (!list->slots.push_back(n))
        list->failed = true;
    return list->failed;
}

// The directory slots the store holds file saves for, in order.
bool list_file_saves(const Slot& s, sonar::Vector<uint32_t>& out) {
    char prefix[SL_SAVE_MAX_NAME + 1];
    std::snprintf(prefix, sizeof prefix, "%s-f", s.name);
    NameList list{prefix, std::strlen(prefix), {}};
    if (sl_save_list(kit().desc.store, collect_file_save, &list) != SL_OK || list.failed)
        return false;
    out = std::move(list.slots);
    return true;
}

void load_file(Slot& s, uint32_t file_no) {
    char name[SL_SAVE_MAX_NAME + 1];
    file_save_name(s, file_no, name);
    if (file_no >= SL_CARD_MAX_FILES) {
        SL_WARN(log_module, "%s: directory slot %u is past the card's last", name, static_cast<unsigned>(file_no));
        return;
    }
    sl_save save;
    if (sl_save_load(kit().desc.store, name, &save, nullptr) != SL_OK) {
        SL_WARN(log_module, "%s: the save is damaged", name);
        return;
    }
    sl_save_section section;
    sl_card_dir_entry entry;
    File& f = s.files[file_no];
    if (sl_save_find_section(save, gci_section, &section) != SL_OK ||
        sl_card_gci_read(section.data, section.size, &entry) != SL_CARD_OK) {
        SL_WARN(log_module, "%s: not a card file", name);
    } else if (find_file(s, entry) != SL_CARD_MAX_FILES) {
        SL_WARN(log_module, "%s: the card has another file of its name", name);
    } else if (s.used_blocks + entry.block_count > data_blocks(s)) {
        SL_WARN(log_module, "%s: %u blocks do not fit the card", name, static_cast<unsigned>(entry.block_count));
    } else if (!f.gci.resize(section.size)) {
        SL_WARN(log_module, "%s: out of memory", name);
    } else {
        std::memcpy(f.gci.data(), section.data, section.size);
        f.entry = entry;
        f.view = view_of(entry);
        f.used = true;
        s.used_blocks += entry.block_count;
    }
    sl_save_release(save);
}

// Reads the slot's card's header from the store, or formats a new card there at `now`. False when the store fails.
bool load_header(Slot& s, uint16_t size_mbits, uint64_t now) {
    sl_save save;
    const sl_result r = has_store() ? sl_save_load(kit().desc.store, s.name, &save, nullptr) : SL_ERROR_NOT_FOUND;
    if (r == SL_ERROR_NOT_FOUND) {
        s.size_mbits = size_mbits;
        s.encoding = kit().desc.encoding;
        new_serial(s, now);
        return write_header(s);
    }
    if (r != SL_OK && r != SL_ERROR_IO) // SL_ERROR_IO: every copy is damaged
        return false;
    sl_save_section section;
    if (r != SL_OK || sl_save_find_section(save, header_section, &section) != SL_OK || section.size != header_bytes ||
        !valid_mbits(sl_load_be16(static_cast<const uint8_t*>(section.data) + 34))) {
        if (r == SL_OK)
            sl_save_release(save);
        SL_WARN(log_module, "%s: the card's header save is damaged", s.name);
        s.size_mbits = size_mbits;
        s.encoding = kit().desc.encoding;
        s.broken = true;
        return true;
    }
    const auto* bytes = static_cast<const uint8_t*>(section.data);
    std::memcpy(s.serial, bytes, 32);
    s.device_id = sl_load_be16(bytes + 32);
    s.size_mbits = sl_load_be16(bytes + 34);
    s.encoding = sl_load_be16(bytes + 36);
    sl_save_release(save);
    return true;
}

// Reads the slot's card from the store: its header, and the file saves under its name, which a new card shows too.
bool load_card(Slot& s, uint16_t size_mbits, uint64_t now) {
    if (!load_header(s, size_mbits, now))
        return false;
    if (!has_store() || s.broken)
        return true;
    sonar::Vector<uint32_t> file_slots;
    if (!list_file_saves(s, file_slots))
        return false;
    for (uint32_t file_no : file_slots)
        load_file(s, file_no);
    return true;
}

void clear_files(Slot& s) {
    for (File& f : s.files)
        f = File{};
    s.used_blocks = 0;
}

// ---- Views ----

uint32_t file_bytes(const File& f) { return uint32_t{f.entry.block_count} * SL_CARD_BLOCK_SIZE; }

// Makes a covered file's host copy, unless it has one: zeroed, then converted from its console bytes with its entry.
// False when it cannot be allocated.
bool make_host(File& f) {
    if (!f.host.empty())
        return true;
    if (!f.host.resize(file_bytes(f))) // value-initialized: zeroed
        return false;
    const sl_memcard_view& v = kit().views[f.view];
    v.to_host(v.user, &f.entry, f.gci.data() + SL_CARD_GCI_HEADER_SIZE, f.host.data(), file_bytes(f));
    return true;
}

// Commits an entry change to a covered file with its console bytes converted again, over a copy of them, from its
// host copy and the changed entry: one change, which leaves the entry and the bytes as they were when refused.
int32_t commit_converted(const Slot& s, uint32_t file_no, File& f, const sl_card_dir_entry& changed) {
    sonar::Vector<uint8_t> gci;
    if (!gci.assign(f.gci.data(), f.gci.size()))
        return SL_MEMCARD_IO_ERROR;
    const sl_memcard_view& v = kit().views[f.view];
    v.to_console(v.user, &changed, f.host.data(), gci.data() + SL_CARD_GCI_HEADER_SIZE, file_bytes(f));
    gci.swap(f.gci);
    const int32_t result = commit_entry(s, file_no, f, changed);
    if (result != SL_MEMCARD_READY)
        gci.swap(f.gci); // the old bytes, their entry still encoded
    return result;
}

// Commits a change to the game's file's entry. A covered file the change keeps in its view is converted again with
// the new entry, from a host copy made first from the old one when it has none. A file the change moves to another
// view or to none drops its host copy. A refusal leaves the entry, the bytes and the host copy as they were.
int32_t change_entry(const Slot& s, uint32_t file_no, File& f, const sl_card_dir_entry& changed) {
    const uint32_t view = view_of(changed);
    if (view == no_view || view != f.view) {
        const int32_t result = commit_entry(s, file_no, f, changed);
        if (result == SL_MEMCARD_READY) {
            f.view = view;
            f.host = sonar::Vector<uint8_t>();
        }
        return result;
    }
    const bool made = f.host.empty();
    if (!make_host(f))
        return SL_MEMCARD_IO_ERROR;
    const int32_t result = commit_converted(s, file_no, f, changed);
    if (result != SL_MEMCARD_READY && made)
        f.host = sonar::Vector<uint8_t>();
    return result;
}

// Writes a covered file, dated `time`: the bytes into its host copy, then the whole copy converted over its console
// bytes, as one change. A refusal leaves the host copy and the console bytes as they were.
int32_t write_covered(const Slot& s, uint32_t file_no, File& f, const void* buffer, uint32_t length, uint32_t offset,
                      uint32_t time) {
    const bool made = f.host.empty();
    sonar::Vector<uint8_t> old;
    if (!make_host(f) || !old.assign(f.host.data() + offset, length)) {
        if (made)
            f.host = sonar::Vector<uint8_t>();
        return SL_MEMCARD_IO_ERROR;
    }
    std::memcpy(f.host.data() + offset, buffer, length);
    sl_card_dir_entry changed = f.entry;
    changed.time = time;
    const int32_t result = commit_converted(s, file_no, f, changed);
    if (result != SL_MEMCARD_READY) {
        if (made)
            f.host = sonar::Vector<uint8_t>();
        else
            std::memcpy(f.host.data() + offset, old.data(), length);
    }
    return result;
}

// ---- Operations ----

// A slot to work on: its card mounted and not busy. Sets *result to the error otherwise.
Slot* ready_slot(uint32_t slot, int32_t* result) {
    Kit& k = kit();
    if (!k.started || slot >= SL_MEMCARD_SLOTS) {
        *result = SL_MEMCARD_FATAL_ERROR;
        return nullptr;
    }
    Slot& s = k.slots[slot];
    if (!s.inserted || !s.mounted) {
        *result = SL_MEMCARD_NO_CARD;
        return nullptr;
    }
    if (s.busy) {
        *result = SL_MEMCARD_BUSY;
        return nullptr;
    }
    return &s;
}

// Ends an operation the lock still guards. With a callback the slot turns busy and the interrupt is to be raised
// (*raise) once the lock is released.
int32_t finish(Slot& s, int32_t result, sl_memcard_callback callback, void* user, bool* raise) {
    if (!callback) {
        s.result = result;
        return result;
    }
    s.busy = true;
    s.result = SL_MEMCARD_BUSY;
    s.op = Delivery{true, callback, user, result};
    *raise = true;
    return SL_MEMCARD_READY;
}

// Fails an operation before it starts: the callback is not called. A busy slot keeps its pending result.
int32_t refuse(Slot& s, int32_t result) {
    if (!s.busy)
        s.result = result;
    return result;
}

void raise_completion(bool raise) {
    if (raise)
        sl_os_irq_raise(kit().irq);
}

// Runs an operation under the lock: `work` gets the ready slot and returns its result, or refuses.
template <class Work>
int32_t run(uint32_t slot, sl_memcard_callback callback, void* user, Work work) {
    bool raise = false;
    int32_t result;
    {
        std::lock_guard<std::mutex> lock(kit().m);
        Slot* s = ready_slot(slot, &result);
        if (!s)
            return result;
        bool started = true;
        result = work(*s, &started);
        result = started ? finish(*s, result, callback, user, &raise) : refuse(*s, result);
    }
    raise_completion(raise);
    return result;
}

// ---- Inserting and ejecting ----

// Takes the slot's card out, under the lock: the detach callback a mounted card was given is returned, to be called
// once the lock is released.
Delivery take_out(Slot& s) {
    Delivery detached;
    if (s.mounted && s.detach)
        detached = Delivery{true, s.detach, s.detach_user, SL_MEMCARD_NO_CARD};
    clear_files(s);
    s.inserted = s.mounted = s.broken = false;
    s.detach = nullptr;
    s.detach_user = nullptr;
    if (!s.busy)
        s.result = SL_MEMCARD_NO_CARD;
    return detached;
}

// Puts a card in the empty slot, under the lock, formatting at `now` one the store does not hold. SL_ERROR_BUSY when
// the other slot holds it, SL_ERROR_IO when the store cannot be read or written.
sl_result put_in(Slot& s, const char* name, uint16_t mbits, uint64_t now) {
    for (const Slot& other : kit().slots)
        if (other.inserted && std::strcmp(other.name, name) == 0)
            return SL_ERROR_BUSY; // one card cannot be in both slots
    std::memcpy(s.name, name, std::strlen(name) + 1);
    s.broken = false;
    if (!load_card(s, mbits, now)) {
        clear_files(s);
        return SL_ERROR_IO;
    }
    s.inserted = true;
    s.mounted = false;
    if (!s.busy)
        s.result = SL_MEMCARD_READY;
    return SL_OK;
}

// ---- The slots' settings ----

// Reads the slot's setting whole into `value`: by its length, then its value, again if it grew meanwhile. Without the
// setting the value is empty. False when the value cannot be held.
bool read_setting(uint32_t slot, sonar::String& value) {
    value.clear();
    const sl_setting setting = sl_settings_find(slot_keys[slot]);
    size_t length = 0;
    if (setting.id != 0)
        (void)sl_settings_get_string(setting, nullptr, 0, &length);
    sonar::Vector<char> text;
    while (length != 0) {
        if (!text.resize(length + 1))
            return false;
        if (sl_settings_get_string(setting, text.data(), text.size(), &length) == SL_OK)
            return value.assign(std::string_view(text.data(), length));
    }
    return true;
}

// Puts in the empty slot the card its setting names, under the lock, as put_in. A name that is not a card name, that
// the other slot holds, or whose card cannot be read leaves the slot empty, logged; a name longer than a card's is
// logged by its first SL_MEMCARD_CARD_NAME_MAX characters. An empty name is no card.
void put_wanted(uint32_t slot, const sonar::String& name, uint64_t now) {
    if (name.empty())
        return;
    char why[64];
    if (!valid_card_name(name.view())) {
        std::snprintf(why, sizeof why, "is not a card name");
    } else if (const sl_result r = put_in(kit().slots[slot], name.c_str(), 16, now); r == SL_ERROR_BUSY) {
        std::snprintf(why, sizeof why, "is in the other slot");
    } else if (r != SL_OK) {
        std::snprintf(why, sizeof why, "cannot be read: %s", sl_result_string(r));
    } else {
        return;
    }
    const bool cut = name.size() > SL_MEMCARD_CARD_NAME_MAX;
    SL_WARN(log_module, "slot %c: \"%.*s%s\" %s; the slot is left empty", 'A' + static_cast<int>(slot),
            static_cast<int>(cut ? SL_MEMCARD_CARD_NAME_MAX : name.size()), name.c_str(), cut ? "..." : "", why);
}

// A change of either slot's setting reads both whole, before the lock, and marks each slot whose setting differs
// from the name the kit last took for it, for the interrupt to put in. A tick boundary applies every pending setting
// before it runs any watch, so the first watch of a change naming both slots marks both, under either clock. While
// the kit is stopped, a change only sets the value.
void slot_watch(void*, sl_setting setting) {
    bool own = false;
    for (const char* key : slot_keys)
        own = own || (setting.id != 0 && sl_settings_find(key).id == setting.id);
    if (!own)
        return;
    sonar::String names[SL_MEMCARD_SLOTS];
    bool read[SL_MEMCARD_SLOTS] = {};
    for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot) {
        read[slot] = read_setting(slot, names[slot]);
        if (!read[slot])
            SL_WARN(log_module, "slot %c: out of memory reading its setting", 'A' + static_cast<int>(slot));
    }
    Kit& k = kit();
    bool marked = false;
    sl_os_irq irq{};
    {
        std::lock_guard<std::mutex> lock(k.m);
        if (!k.started)
            return;
        for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot) {
            Slot& s = k.slots[slot];
            if (!read[slot] || s.taken == names[slot])
                continue;
            s.taken.swap(names[slot]);
            s.marked = marked = true;
        }
        irq = k.irq;
    }
    if (marked)
        sl_os_irq_raise(irq);
}

// The completion interrupt: each slot's operation, then its detach callback. Then the slots whose settings changed
// take the cards they name: every marked card out before any goes in, so one change may exchange the two, and the
// detach callbacks the ejects call for, in slot order.
void deliver(void*) {
    Kit& k = kit();
    for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot) {
        Delivery op, detached;
        {
            std::lock_guard<std::mutex> lock(k.m);
            Slot& s = k.slots[slot];
            op = s.op;
            detached = s.detached;
            s.op = Delivery{};
            s.detached = Delivery{};
            if (op.pending) {
                s.busy = false;
                s.result = s.inserted ? op.result : SL_MEMCARD_NO_CARD;
            }
        }
        if (op.pending)
            op.fn(op.user, slot, op.result);
        if (detached.pending)
            detached.fn(detached.user, slot, detached.result);
    }
    bool marked[SL_MEMCARD_SLOTS] = {};
    Delivery detached[SL_MEMCARD_SLOTS];
    const uint64_t now = sl_os_ticks(); // a card put in may be formatted
    {
        std::lock_guard<std::mutex> lock(k.m);
        for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot) {
            Slot& s = k.slots[slot];
            marked[slot] = s.marked;
            s.marked = false;
            if (marked[slot] && s.inserted)
                detached[slot] = take_out(s);
        }
        for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot)
            if (marked[slot])
                put_wanted(slot, k.slots[slot].taken, now);
    }
    for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot)
        if (detached[slot].pending)
            detached[slot].fn(detached[slot].user, slot, detached[slot].result);
}

// Whether init takes a desc's views: at most SL_MEMCARD_MAX_VIEWS, each with both functions and a prefix of 1 to 32
// bytes that no other view has.
bool valid_views(const sl_memcard_desc& desc) {
    if (desc.view_count > SL_MEMCARD_MAX_VIEWS || (desc.view_count != 0 && !desc.views))
        return false;
    for (uint32_t i = 0; i < desc.view_count; ++i) {
        const sl_memcard_view& v = desc.views[i];
        if (!v.prefix || !v.to_host || !v.to_console)
            return false;
        size_t n = 0;
        while (n <= SL_CARD_NAME_MAX && v.prefix[n] != '\0')
            ++n;
        if (n == 0 || n > SL_CARD_NAME_MAX)
            return false;
        for (uint32_t j = 0; j < i; ++j)
            if (std::strcmp(desc.views[j].prefix, v.prefix) == 0)
                return false;
    }
    return true;
}

} // namespace

extern "C" {

sl_result sl_memcard_init(const sl_memcard_desc* desc) {
    Kit& k = kit();
    if (!desc || !valid_views(*desc))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_os_is_started())
        return SL_ERROR_NOT_INITIALIZED;
    // The time and the interrupt, before the lock: a card put in may be formatted.
    const uint64_t now = sl_os_ticks();
    sl_os_irq_desc irq_desc{};
    irq_desc.fn = deliver;
    irq_desc.name = "memory card";
    const sl_os_irq irq = sl_os_irq_create(&irq_desc);
    if (irq.id == 0)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result result = [&]() -> sl_result {
        std::lock_guard<std::mutex> lock(k.m);
        if (k.started)
            return SL_ERROR_ALREADY_INITIALIZED;
        // The slots' settings, read under the lock: a change applied meanwhile is read here, or its watch waits for
        // the lock, finds the kit started and marks it. Nothing holds the settings' lock while it takes the kit's.
        sonar::String names[SL_MEMCARD_SLOTS];
        for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot)
            if (!read_setting(slot, names[slot]))
                return SL_ERROR_OUT_OF_MEMORY;
        k.irq = irq;
        k.desc = *desc;
        for (uint32_t i = 0; i < desc->view_count; ++i) {
            std::memcpy(k.prefixes[i], desc->views[i].prefix, std::strlen(desc->views[i].prefix) + 1);
            k.views[i] = desc->views[i];
            k.views[i].prefix = k.prefixes[i];
        }
        k.desc.views = k.views;
        k.started = true;
        for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot) {
            k.slots[slot].taken.swap(names[slot]);
            put_wanted(slot, k.slots[slot].taken, now);
        }
        return SL_OK;
    }();
    if (result != SL_OK)
        sl_os_irq_destroy(irq);
    return result;
}

void sl_memcard_shutdown(void) {
    Kit& k = kit();
    sl_os_irq irq;
    {
        std::lock_guard<std::mutex> lock(k.m);
        if (!k.started)
            return;
        for (Slot& s : k.slots) {
            clear_files(s);
            s = Slot{};
        }
        irq = k.irq;
        k.irq = sl_os_irq{};
        k.started = false;
    }
    sl_os_irq_destroy(irq);
}

sl_result sl_memcard_insert(uint32_t slot, const sl_memcard_card_desc* desc) {
    Kit& k = kit();
    if (slot >= SL_MEMCARD_SLOTS || !desc || !desc->name || !valid_card_name(desc->name))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint16_t mbits = desc->size_mbits == 0 ? 16 : desc->size_mbits;
    if (!valid_mbits(mbits))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint64_t now = sl_os_ticks(); // the card may be formatted
    std::lock_guard<std::mutex> lock(k.m);
    if (!k.started)
        return SL_ERROR_NOT_INITIALIZED;
    Slot& s = k.slots[slot];
    if (s.inserted)
        return SL_ERROR_BUSY;
    return put_in(s, desc->name, mbits, now);
}

void sl_memcard_eject(uint32_t slot) {
    Kit& k = kit();
    bool raise = false;
    {
        std::lock_guard<std::mutex> lock(k.m);
        if (!k.started || slot >= SL_MEMCARD_SLOTS || !k.slots[slot].inserted)
            return;
        Slot& s = k.slots[slot];
        if (const Delivery detached = take_out(s); detached.pending) {
            s.detached = detached;
            raise = true;
        }
    }
    raise_completion(raise);
}

int32_t sl_memcard_get_card(uint32_t slot, char name[SL_MEMCARD_CARD_NAME_MAX + 1]) {
    Kit& k = kit();
    std::lock_guard<std::mutex> lock(k.m);
    if (!k.started || slot >= SL_MEMCARD_SLOTS || !k.slots[slot].inserted) {
        name[0] = '\0';
        return SL_MEMCARD_NO_CARD;
    }
    std::memcpy(name, k.slots[slot].name, std::strlen(k.slots[slot].name) + 1);
    return SL_MEMCARD_READY;
}

sl_result sl_memcard_settings_bind(const char* default_a, const char* default_b) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    const char* defaults[SL_MEMCARD_SLOTS] = {default_a, default_b};
    for (uint32_t slot = 0; slot < SL_MEMCARD_SLOTS; ++slot) {
        if (sl_settings_find(slot_keys[slot]).id)
            continue;
        sl_setting_desc desc{};
        desc.key = slot_keys[slot];
        desc.type = SL_SETTING_STRING;
        desc.apply = SL_SETTING_APPLY_TICK;
        desc.label = slot_labels[slot];
        desc.default_string = defaults[slot];
        sl_setting setting;
        if (const sl_result result = sl_settings_register(&desc, &setting); result != SL_OK)
            return result;
    }
    // Taken out and put back, the watch is installed once, though an earlier bind failed before installing it.
    (void)sl_settings_remove_watch(slot_watch, nullptr);
    return sl_settings_add_watch(slot_watch, nullptr);
}

int32_t sl_memcard_get_result(uint32_t slot) {
    Kit& k = kit();
    std::lock_guard<std::mutex> lock(k.m);
    if (!k.started || slot >= SL_MEMCARD_SLOTS)
        return SL_MEMCARD_FATAL_ERROR;
    const Slot& s = k.slots[slot];
    if (s.busy)
        return SL_MEMCARD_BUSY;
    return s.inserted ? s.result : SL_MEMCARD_NO_CARD;
}

int32_t sl_memcard_probe(uint32_t slot, uint32_t* size_mbits, uint32_t* sector_size) {
    Kit& k = kit();
    std::lock_guard<std::mutex> lock(k.m);
    if (!k.started || slot >= SL_MEMCARD_SLOTS)
        return SL_MEMCARD_FATAL_ERROR;
    const Slot& s = k.slots[slot];
    if (!s.inserted)
        return SL_MEMCARD_NO_CARD;
    if (size_mbits)
        *size_mbits = s.size_mbits;
    if (sector_size)
        *sector_size = SL_CARD_BLOCK_SIZE;
    return SL_MEMCARD_READY;
}

int32_t sl_memcard_mount(uint32_t slot, sl_memcard_callback detach, void* detach_user, sl_memcard_callback callback,
                         void* user) {
    Kit& k = kit();
    bool raise = false;
    int32_t result;
    {
        std::lock_guard<std::mutex> lock(k.m);
        if (!k.started || slot >= SL_MEMCARD_SLOTS)
            return SL_MEMCARD_FATAL_ERROR;
        Slot& s = k.slots[slot];
        if (!s.inserted)
            return SL_MEMCARD_NO_CARD;
        if (s.busy)
            return SL_MEMCARD_BUSY;
        s.mounted = true;
        s.detach = detach;
        s.detach_user = detach_user;
        result = s.broken ? SL_MEMCARD_BROKEN : s.encoding != k.desc.encoding ? SL_MEMCARD_ENCODING : SL_MEMCARD_READY;
        result = finish(s, result, callback, user, &raise);
    }
    raise_completion(raise);
    return result;
}

int32_t sl_memcard_unmount(uint32_t slot) {
    Kit& k = kit();
    std::lock_guard<std::mutex> lock(k.m);
    if (!k.started || slot >= SL_MEMCARD_SLOTS)
        return SL_MEMCARD_FATAL_ERROR;
    Slot& s = k.slots[slot];
    if (!s.inserted)
        return SL_MEMCARD_NO_CARD;
    if (s.busy)
        return SL_MEMCARD_BUSY;
    s.mounted = false;
    s.detach = nullptr;
    s.detach_user = nullptr;
    s.result = SL_MEMCARD_READY;
    return SL_MEMCARD_READY;
}

int32_t sl_memcard_check(uint32_t slot, sl_memcard_callback callback, void* user) {
    return run(slot, callback, user, [](Slot& s, bool*) { return s.broken ? SL_MEMCARD_BROKEN : SL_MEMCARD_READY; });
}

int32_t sl_memcard_format(uint32_t slot, sl_memcard_callback callback, void* user) {
    const uint64_t now = sl_os_ticks();
    return run(slot, callback, user, [now](Slot& s, bool*) -> int32_t {
        if (has_store()) {
            sonar::Vector<uint32_t> file_slots;
            if (!list_file_saves(s, file_slots))
                return SL_MEMCARD_IO_ERROR;
            for (uint32_t file_no : file_slots) {
                if (!remove_file_save(s, file_no))
                    return SL_MEMCARD_IO_ERROR;
                if (file_no < SL_CARD_MAX_FILES && s.files[file_no].used) {
                    s.used_blocks -= s.files[file_no].entry.block_count;
                    s.files[file_no] = File{};
                }
            }
        }
        clear_files(s);
        s.encoding = kit().desc.encoding;
        new_serial(s, now);
        if (!write_header(s))
            return SL_MEMCARD_IO_ERROR;
        s.broken = false;
        return SL_MEMCARD_READY;
    });
}

int32_t sl_memcard_free_space(uint32_t slot, uint32_t* bytes, uint32_t* files) {
    return run(slot, nullptr, nullptr, [&](Slot& s, bool*) {
        uint32_t used = 0;
        for (const File& f : s.files)
            used += f.used;
        if (bytes)
            *bytes = (data_blocks(s) - s.used_blocks) * SL_CARD_BLOCK_SIZE;
        if (files)
            *files = SL_CARD_MAX_FILES - used;
        return SL_MEMCARD_READY;
    });
}

int32_t sl_memcard_open(uint32_t slot, const char* name, sl_memcard_file* out) {
    return run(slot, nullptr, nullptr, [&](Slot& s, bool*) -> int32_t {
        sl_card_dir_entry key;
        const uint32_t file_no = name_entry(name, &key) ? find_file(s, key) : SL_CARD_MAX_FILES;
        if (file_no == SL_CARD_MAX_FILES)
            return SL_MEMCARD_NO_FILE;
        if (out)
            *out = sl_memcard_file{slot, file_no, s.files[file_no].entry.block_count * SL_CARD_BLOCK_SIZE};
        return SL_MEMCARD_READY;
    });
}

int32_t sl_memcard_open_slot(uint32_t slot, uint32_t file_no, sl_memcard_file* out) {
    return run(slot, nullptr, nullptr, [&](Slot& s, bool*) -> int32_t {
        if (file_no >= SL_CARD_MAX_FILES)
            return SL_MEMCARD_FATAL_ERROR;
        const File& f = s.files[file_no];
        if (!f.used)
            return SL_MEMCARD_NO_FILE;
        if (!readable(f.entry))
            return SL_MEMCARD_NO_PERMISSION;
        if (out)
            *out = sl_memcard_file{slot, file_no, f.entry.block_count * SL_CARD_BLOCK_SIZE};
        return SL_MEMCARD_READY;
    });
}

int32_t sl_memcard_create(uint32_t slot, const char* name, uint32_t size, sl_memcard_file* out,
                          sl_memcard_callback callback, void* user) {
    const uint32_t time = now_seconds();
    return run(slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        *started = false;
        sl_card_dir_entry entry;
        if (!name_entry(name, &entry))
            return SL_MEMCARD_NAME_TOO_LONG;
        if (size == 0 || size % SL_CARD_BLOCK_SIZE != 0)
            return SL_MEMCARD_FATAL_ERROR;
        if (find_file(s, entry) != SL_CARD_MAX_FILES)
            return SL_MEMCARD_EXIST;
        uint32_t file_no = 0;
        while (file_no < SL_CARD_MAX_FILES && s.files[file_no].used)
            ++file_no;
        if (file_no == SL_CARD_MAX_FILES)
            return SL_MEMCARD_NO_ENTRY;
        const uint32_t blocks = size / SL_CARD_BLOCK_SIZE;
        if (blocks > data_blocks(s) - s.used_blocks)
            return SL_MEMCARD_INSUFFICIENT_SPACE;

        File& f = s.files[file_no];
        if (!f.gci.resize(SL_CARD_GCI_HEADER_SIZE + size_t{size}))
            return SL_MEMCARD_FATAL_ERROR;
        *started = true;
        std::memset(f.gci.data() + SL_CARD_GCI_HEADER_SIZE, 0xff, size);
        entry.reserved0 = 0xff;
        entry.time = time;
        entry.icon_address = SL_CARD_ADDRESS_NONE;
        entry.comment_address = SL_CARD_ADDRESS_NONE;
        entry.permissions = SL_CARD_PERM_PUBLIC; // as the card library creates a file
        entry.block_count = static_cast<uint16_t>(blocks);
        entry.reserved1 = 0xffff;
        f.entry = entry;
        f.view = view_of(entry);
        if (!write_file(s, file_no, f)) {
            f.gci = sonar::Vector<uint8_t>();
            return SL_MEMCARD_IO_ERROR;
        }
        f.used = true;
        s.used_blocks += blocks;
        if (out)
            *out = sl_memcard_file{slot, file_no, size};
        return SL_MEMCARD_READY;
    });
}

namespace {

// Deletes the game's file in a directory slot, or refuses.
int32_t delete_file(Slot& s, uint32_t file_no, bool* started) {
    *started = false;
    if (file_no >= SL_CARD_MAX_FILES)
        return SL_MEMCARD_FATAL_ERROR;
    File& f = s.files[file_no];
    if (!f.used)
        return SL_MEMCARD_NO_FILE;
    if (!owns(f.entry))
        return SL_MEMCARD_NO_PERMISSION;
    *started = true;
    if (!remove_file_save(s, file_no))
        return SL_MEMCARD_IO_ERROR;
    s.used_blocks -= f.entry.block_count;
    f = File{};
    return SL_MEMCARD_READY;
}

// The game's file in a directory slot, or the error that refuses an operation on it.
int32_t own_file(Slot& s, uint32_t file_no) {
    if (file_no >= SL_CARD_MAX_FILES)
        return SL_MEMCARD_FATAL_ERROR;
    if (!s.files[file_no].used)
        return SL_MEMCARD_NO_FILE;
    return owns(s.files[file_no].entry) ? SL_MEMCARD_READY : SL_MEMCARD_NO_PERMISSION;
}

} // namespace

int32_t sl_memcard_delete(uint32_t slot, const char* name, sl_memcard_callback callback, void* user) {
    return run(slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        sl_card_dir_entry key;
        const uint32_t file_no = name_entry(name, &key) ? find_file(s, key) : SL_CARD_MAX_FILES;
        if (file_no == SL_CARD_MAX_FILES) {
            *started = false;
            return SL_MEMCARD_NO_FILE;
        }
        return delete_file(s, file_no, started);
    });
}

int32_t sl_memcard_delete_slot(uint32_t slot, uint32_t file_no, sl_memcard_callback callback, void* user) {
    return run(slot, callback, user, [&](Slot& s, bool* started) { return delete_file(s, file_no, started); });
}

int32_t sl_memcard_rename(uint32_t slot, const char* old_name, const char* new_name, sl_memcard_callback callback,
                          void* user) {
    const uint32_t time = now_seconds();
    return run(slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        *started = false;
        sl_card_dir_entry old_key, new_key;
        if (!name_entry(new_name, &new_key))
            return SL_MEMCARD_NAME_TOO_LONG;
        const uint32_t file_no = name_entry(old_name, &old_key) ? find_file(s, old_key) : SL_CARD_MAX_FILES;
        if (file_no == SL_CARD_MAX_FILES)
            return SL_MEMCARD_NO_FILE;
        const uint32_t clash = find_file(s, new_key);
        if (clash != SL_CARD_MAX_FILES && clash != file_no)
            return SL_MEMCARD_EXIST;
        *started = true;
        File& f = s.files[file_no];
        sl_card_dir_entry changed = f.entry;
        std::memcpy(changed.file_name, new_key.file_name, SL_CARD_NAME_MAX);
        changed.time = time;
        return change_entry(s, file_no, f, changed);
    });
}

namespace {

// The file an open file names, or the error that refuses a transfer: the arguments off their unit or past the
// file's end, or the file gone or another game's.
int32_t transfer_file(Slot& s, const sl_memcard_file& file, uint32_t length, uint32_t offset, uint32_t unit, bool write,
                      File** out) {
    if (file.file_no >= SL_CARD_MAX_FILES || length % unit != 0 || offset % unit != 0)
        return SL_MEMCARD_FATAL_ERROR;
    File& f = s.files[file.file_no];
    if (!f.used)
        return SL_MEMCARD_NO_FILE;
    if (write ? !owns(f.entry) : !readable(f.entry))
        return SL_MEMCARD_NO_PERMISSION;
    const uint64_t file_length = uint64_t{f.entry.block_count} * SL_CARD_BLOCK_SIZE;
    if (uint64_t{offset} + length > file_length)
        return SL_MEMCARD_LIMIT;
    *out = &f;
    return SL_MEMCARD_READY;
}

} // namespace

int32_t sl_memcard_read(const sl_memcard_file* file, void* buffer, uint32_t length, uint32_t offset,
                        sl_memcard_callback callback, void* user) {
    if (!file || (!buffer && length != 0))
        return SL_MEMCARD_FATAL_ERROR;
    return run(file->slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        File* f = nullptr;
        const int32_t r = transfer_file(s, *file, length, offset, SL_MEMCARD_READ_SIZE, false, &f);
        if (r != SL_MEMCARD_READY) {
            *started = false;
            return r;
        }
        if (length == 0)
            return SL_MEMCARD_READY;
        if (f->view != no_view) {
            if (!make_host(*f))
                return SL_MEMCARD_IO_ERROR;
            std::memcpy(buffer, f->host.data() + offset, length);
        } else {
            std::memcpy(buffer, f->gci.data() + SL_CARD_GCI_HEADER_SIZE + offset, length);
        }
        return SL_MEMCARD_READY;
    });
}

int32_t sl_memcard_write(const sl_memcard_file* file, const void* buffer, uint32_t length, uint32_t offset,
                         sl_memcard_callback callback, void* user) {
    if (!file || (!buffer && length != 0))
        return SL_MEMCARD_FATAL_ERROR;
    const uint32_t time = now_seconds();
    return run(file->slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        File* f = nullptr;
        const int32_t r = transfer_file(s, *file, length, offset, SL_CARD_BLOCK_SIZE, true, &f);
        if (r != SL_MEMCARD_READY) {
            *started = false;
            return r;
        }
        if (length == 0)
            return SL_MEMCARD_READY;
        if (f->view != no_view)
            return write_covered(s, file->file_no, *f, buffer, length, offset, time);
        // Keep the bytes the write replaces, to put them back if the store refuses it.
        sonar::Vector<uint8_t> old;
        if (!old.resize(length)) {
            *started = false;
            return SL_MEMCARD_FATAL_ERROR;
        }
        uint8_t* at = f->gci.data() + SL_CARD_GCI_HEADER_SIZE + offset;
        std::memcpy(old.data(), at, length);
        std::memcpy(at, buffer, length);
        sl_card_dir_entry changed = f->entry;
        changed.time = time;
        const int32_t result = commit_entry(s, file->file_no, *f, changed);
        if (result != SL_MEMCARD_READY)
            std::memcpy(at, old.data(), length);
        return result;
    });
}

int32_t sl_memcard_get_entry(uint32_t slot, uint32_t file_no, sl_card_dir_entry* out) {
    return run(slot, nullptr, nullptr, [&](Slot& s, bool*) -> int32_t {
        if (file_no >= SL_CARD_MAX_FILES)
            return SL_MEMCARD_FATAL_ERROR;
        const File& f = s.files[file_no];
        if (!f.used)
            return SL_MEMCARD_NO_FILE;
        if (!readable(f.entry))
            return SL_MEMCARD_NO_PERMISSION;
        if (out)
            *out = f.entry;
        return SL_MEMCARD_READY;
    });
}

int32_t sl_memcard_set_graphics(uint32_t slot, uint32_t file_no, const sl_card_dir_entry* graphics,
                                sl_memcard_callback callback, void* user) {
    const uint32_t time = now_seconds();
    return run(slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        *started = false;
        if (!graphics)
            return SL_MEMCARD_FATAL_ERROR;
        const int32_t r = own_file(s, file_no);
        if (r != SL_MEMCARD_READY)
            return r;
        if ((graphics->icon_address != SL_CARD_ADDRESS_NONE && graphics->icon_address >= SL_MEMCARD_READ_SIZE) ||
            (graphics->comment_address != SL_CARD_ADDRESS_NONE &&
             graphics->comment_address % SL_CARD_BLOCK_SIZE > SL_CARD_BLOCK_SIZE - 64))
            return SL_MEMCARD_FATAL_ERROR;
        *started = true;
        File& f = s.files[file_no];
        sl_card_dir_entry changed = f.entry;
        changed.banner_format = graphics->banner_format;
        changed.icon_address = graphics->icon_address;
        changed.icon_formats = graphics->icon_formats;
        changed.icon_speeds = graphics->icon_speeds;
        changed.comment_address = graphics->comment_address;
        changed.time = time;
        return change_entry(s, file_no, f, changed);
    });
}

int32_t sl_memcard_set_entry(uint32_t slot, uint32_t file_no, const sl_card_dir_entry* entry,
                             sl_memcard_callback callback, void* user) {
    return run(slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        *started = false;
        if (!entry || sl_card_dir_entry_is_free(entry))
            return SL_MEMCARD_FATAL_ERROR;
        const int32_t r = own_file(s, file_no);
        if (r != SL_MEMCARD_READY)
            return r;
        const uint32_t clash = find_file(s, *entry);
        if (clash != SL_CARD_MAX_FILES && clash != file_no)
            return SL_MEMCARD_EXIST;
        *started = true;
        File& f = s.files[file_no];
        sl_card_dir_entry changed = *entry;
        changed.first_block = f.entry.first_block;
        changed.block_count = f.entry.block_count;
        return change_entry(s, file_no, f, changed);
    });
}

int32_t sl_memcard_set_permissions(uint32_t slot, uint32_t file_no, uint8_t permissions, sl_memcard_callback callback,
                                   void* user) {
    return run(slot, callback, user, [&](Slot& s, bool* started) -> int32_t {
        *started = false;
        if (permissions & ~settable_permissions)
            return SL_MEMCARD_NO_PERMISSION;
        const int32_t r = own_file(s, file_no);
        if (r != SL_MEMCARD_READY)
            return r;
        *started = true;
        File& f = s.files[file_no];
        sl_card_dir_entry changed = f.entry;
        changed.permissions = static_cast<uint8_t>((f.entry.permissions & ~settable_permissions) | permissions);
        return change_entry(s, file_no, f, changed);
    });
}

} // extern "C"
