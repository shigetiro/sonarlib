#include "render/texture_pack.hpp"

#include "render/dds.hpp"
#include "render/texture_levels.hpp"

#include "platform/platform.hpp"

#include <sonar/base/log.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/time.h>
#include <sonar/fs.h>

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace sonar::render {
namespace {

std::atomic<uint32_t> g_generation{0};
std::atomic<uint32_t> g_generations{0}; // the last generation given
std::mutex g_id_mutex;
char g_game_id[16] = {};

constexpr char root[] = "user:textures";
constexpr uint32_t max_depth = 32;
constexpr uint32_t max_loaders = 2;
constexpr uint64_t max_file_bytes = uint64_t{1} << 30;

char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether text ends in suffix, a lowercase one, in any case.
bool ends_with_folded(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size())
        return false;
    for (size_t i = 0; i < suffix.size(); ++i)
        if (lower(text[text.size() - suffix.size() + i]) != suffix[i])
            return false;
    return true;
}

// The GX format a pack name ends in (`_<format>`), 0 to 14; 255 for another ending.
uint8_t name_gx_format(std::string_view name) {
    const size_t underscore = name.rfind('_');
    if (underscore == std::string_view::npos || underscore + 1 == name.size() || name.size() - underscore > 3)
        return 255;
    uint32_t value = 0;
    for (size_t i = underscore + 1; i < name.size(); ++i) {
        if (name[i] < '0' || name[i] > '9')
            return 255;
        value = value * 10 + static_cast<uint32_t>(name[i] - '0');
    }
    return value <= 14 ? static_cast<uint8_t>(value) : 255;
}

uint32_t next_generation() {
    uint32_t generation = 0;
    while (generation == 0)
        generation = g_generations.fetch_add(1, std::memory_order_relaxed) + 1;
    return generation;
}

// A directory's names, as sl_fs_list gives them, in byte order, kept until the walk has called fs again.
struct Listing {
    Vector<char> chars;
    Vector<uint32_t> names; // offsets of NUL-terminated names in chars
    Vector<uint8_t> directories;
    bool failed = false;

    static int visit(void* user, const char* name, int is_directory) {
        auto& self = *static_cast<Listing*>(user);
        const size_t length = std::strlen(name);
        const size_t at = self.chars.size();
        if (!self.chars.resize(at + length + 1) || !self.names.push_back(static_cast<uint32_t>(at)) ||
            !self.directories.push_back(is_directory ? 1 : 0)) {
            self.failed = true;
            return 1; // stop
        }
        std::memcpy(self.chars.data() + at, name, length + 1);
        return 0;
    }
};

// What a walk of user:textures finds: every file whose name ends in .dds, .png or .txt, in any case, its path from
// the root NUL-terminated in chars.
struct Walk {
    Vector<char> chars;
    Vector<uint32_t> files;
    const std::atomic<uint64_t>* serial;
    uint64_t wanted;

    bool stopped() const { return serial->load(std::memory_order_relaxed) != wanted; }

    // path holds the directory, size bytes of it; root_size of them are the root's. False when stopped or memory
    // ran out.
    bool directory(char* path, size_t size, size_t root_size, uint32_t depth) {
        Listing listing;
        if (sl_fs_list(path, &Listing::visit, &listing) != SL_OK)
            return true; // nothing there to read
        if (listing.failed)
            return false;
        for (size_t i = 0; i < listing.names.size(); ++i) {
            if (stopped())
                return false;
            const char* name = listing.chars.data() + listing.names[i];
            const size_t length = std::strlen(name);
            if (size + 1 + length >= SL_FS_MAX_PATH)
                continue;
            path[size] = '/';
            std::memcpy(path + size + 1, name, length + 1);
            bool ok = true;
            if (listing.directories[i]) {
                if (depth < max_depth)
                    ok = directory(path, size + 1 + length, root_size, depth + 1);
            } else if (const std::string_view n(name, length);
                       ends_with_folded(n, ".dds") || ends_with_folded(n, ".png") || ends_with_folded(n, ".txt")) {
                const size_t rel = root_size + 1, rel_size = size + 1 + length - rel;
                const size_t at = chars.size();
                ok = chars.resize(at + rel_size + 1) && files.push_back(static_cast<uint32_t>(at));
                if (ok)
                    std::memcpy(chars.data() + at, path + rel, rel_size + 1);
            }
            path[size] = '\0';
            if (!ok)
                return false;
        }
        return true;
    }

    std::string_view file(uint32_t i) const { return chars.data() + files[i]; }
};

bool read_file(const char* path, Vector<uint8_t>& out, const char** why) {
    sl_file file{};
    if (sl_fs_open(path, 0, &file) != SL_OK) {
        *why = "it cannot be opened";
        return false;
    }
    uint64_t size = 0;
    size_t read = 0;
    bool ok = sl_fs_size(file, &size) == SL_OK;
    if (ok && size > max_file_bytes) {
        *why = "it is larger than 1 GiB";
        ok = false;
    } else if (ok && !out.resize(static_cast<size_t>(size))) {
        *why = "memory ran out";
        ok = false;
    } else if (ok && (sl_fs_read(file, 0, out.data(), out.size(), &read) != SL_OK || read != out.size())) {
        *why = "it cannot be read";
        ok = false;
    }
    (void)sl_fs_close(file);
    return ok;
}

const char* format_name(sl_texture_format format) {
    switch (format) {
    case SL_TEXTURE_RGBA8: return "RGBA8";
    case SL_TEXTURE_BC1: return "BC1";
    case SL_TEXTURE_BC2: return "BC2";
    case SL_TEXTURE_BC3: return "BC3";
    case SL_TEXTURE_BC7: return "BC7";
    default: return "this format";
    }
}

} // namespace

bool texture_pack_set_game_id(const char* id) {
    std::lock_guard lock(g_id_mutex);
    std::memset(g_game_id, 0, sizeof g_game_id);
    if (!id)
        return true;
    size_t size = 0;
    for (; size < sizeof g_game_id && id[size]; ++size) {
        const char c = id[size];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')))
            return false;
    }
    if (size == 0 || size == sizeof g_game_id)
        return false;
    std::memcpy(g_game_id, id, size);
    return true;
}

uint32_t texture_pack_generation() { return g_generation.load(std::memory_order_acquire); }

struct TexturePacks::Index {
    struct File {
        uint32_t path; // in chars, NUL-terminated
        uint32_t name; // in chars, name_size of them
        uint32_t name_size;
        uint32_t folder;
        uint8_t gx_format;
        bool arb; // its name held _arb: arbitrary levels, which 17b's LOD bias reads
    };
    uint32_t generation = 0;
    Vector<char> chars;
    Vector<File> files;
    HashMap<std::string_view, uint32_t> names; // a name's first file
};

// ---- The index ------------------------------------------------------------------------------------------------

bool TexturePacks::start_jobs() {
    if (!jobs_started_)
        jobs_started_ = jobs_.start(max_loaders, 16);
    return jobs_started_;
}

void TexturePacks::set(bool on) {
    if (on == on_)
        return;
    on_ = on;
    Index* old = nullptr;
    {
        std::lock_guard lock(mutex_);
        index_serial_.fetch_add(1, std::memory_order_relaxed);
        old = index_;
        index_ = nullptr;
        g_generation.store(0, std::memory_order_release);
        files_.store(0, std::memory_order_relaxed);
        if (on) {
            std::lock_guard id_lock(g_id_mutex);
            std::memcpy(game_id_, g_game_id, sizeof game_id_);
        }
    }
    mem_delete(old);
    if (!on)
        return;
    if (!start_jobs())
        SL_WARN("render", "texture packs: no worker thread started, so they are indexed and loaded on the caller's");
    jobs_.submit(group_, &index_job, this);
}

void TexturePacks::set_levels(bool on) {
    std::lock_guard lock(mutex_);
    if (on == levels_)
        return;
    levels_ = on;
    if (index_) {
        index_->generation = next_generation();
        g_generation.store(index_->generation, std::memory_order_release);
    }
}

void TexturePacks::build_index() {
    char id[16];
    uint64_t serial = 0;
    {
        std::lock_guard lock(mutex_);
        if (stopping_)
            return;
        serial = index_serial_.load(std::memory_order_relaxed);
        std::memcpy(id, game_id_, sizeof id);
    }
    if (id[0] == '\0') {
        SL_INFO("render", "texture packs: the game gave no ID, so no pack is in use");
        return;
    }
    const std::string_view game(id), game3 = game.substr(0, 3);

    // Every pack file and marker under the root.
    Walk walk;
    walk.serial = &index_serial_;
    walk.wanted = serial;
    char path[SL_FS_MAX_PATH];
    std::memcpy(path, root, sizeof root);
    if (!walk.directory(path, sizeof root - 1, sizeof root - 1, 0)) {
        if (!walk.stopped())
            SL_WARN("render", "texture packs: memory ran out while indexing %s", root);
        return;
    }

    // The folders in use, by Dolphin's GetTextureDirectoriesWithGameId: the ID's, or the three characters', and each
    // folder holding <ID>.txt, <first three>.txt or all.txt at any depth. Sorted, each once, as Dolphin's set.
    Vector<std::string_view> folders;
    const auto exists = [&](std::string_view folder) {
        char p[SL_FS_MAX_PATH];
        std::snprintf(p, sizeof p, "%s/%.*s", root, static_cast<int>(folder.size()), folder.data());
        sl_file_info info{};
        return sl_fs_stat(p, &info) == SL_OK;
    };
    bool ok = true;
    if (exists(game))
        ok = folders.push_back(game);
    else if (exists(game3))
        ok = folders.push_back(game3);
    for (uint32_t i = 0; ok && i < walk.files.size(); ++i) {
        const std::string_view file = walk.file(i);
        if (!ends_with_folded(file, ".txt"))
            continue;
        const size_t slash = file.rfind('/');
        const std::string_view stem = file.substr(slash + 1, file.size() - (slash + 1) - 4);
        // A marker directly in the root names itself: Dolphin then searches the file, which holds nothing.
        if ((stem == game || stem == game3 || stem == "all") && slash != std::string_view::npos)
            ok = folders.push_back(file.substr(0, file.find('/')));
    }
    if (!ok) {
        SL_WARN("render", "texture packs: memory ran out while indexing %s", root);
        return;
    }
    std::sort(folders.begin(), folders.end());
    const auto* last_folder = std::unique(folders.begin(), folders.end());
    (void)folders.resize(static_cast<size_t>(last_folder - folders.begin()));
    if (folders.empty()) {
        SL_INFO("render", "texture packs: %s holds no pack of %s", root, id);
        return;
    }

    // Each folder's pack files, in the byte order of their paths: tex1_ names, without the extension and without
    // their last _arb, which marks them.
    std::sort(walk.files.begin(), walk.files.end(), [&](uint32_t a, uint32_t b) {
        return std::string_view(walk.chars.data() + a) < std::string_view(walk.chars.data() + b);
    });
    Index* index = mem_new<Index>();
    if (!index)
        return;
    for (uint32_t f = 0; ok && f < folders.size(); ++f) {
        const std::string_view folder = folders[f];
        for (uint32_t i = 0; ok && i < walk.files.size(); ++i) {
            const std::string_view file = walk.file(i);
            if (file.size() <= folder.size() || file.substr(0, folder.size()) != folder || file[folder.size()] != '/' ||
                !(ends_with_folded(file, ".dds") || ends_with_folded(file, ".png")))
                continue;
            const size_t slash = file.rfind('/');
            const std::string_view base = file.substr(slash + 1);
            const std::string_view stem = base.substr(0, base.rfind('.'));
            if (stem.substr(0, 5) != "tex1_")
                continue;
            if (index->files.size() >= max_files) {
                SL_WARN("render", "texture packs: past %u files, the rest are not indexed", max_files);
                break;
            }
            const size_t arb = stem.rfind("_arb");
            Index::File entry{};
            entry.folder = f;
            entry.arb = arb != std::string_view::npos;
            const size_t at = index->chars.size();
            const size_t name_size = stem.size() - (entry.arb ? 4 : 0);
            const size_t path_size = sizeof root + file.size() + 1; // root and its NUL's place, '/', the file, NUL
            ok = index->chars.resize(at + name_size + path_size);
            if (!ok)
                break;
            char* name = index->chars.data() + at;
            if (entry.arb) {
                std::memcpy(name, stem.data(), arb);
                std::memcpy(name + arb, stem.data() + arb + 4, stem.size() - arb - 4);
            } else {
                std::memcpy(name, stem.data(), stem.size());
            }
            std::snprintf(name + name_size, path_size, "%s/%.*s", root, static_cast<int>(file.size()), file.data());
            entry.name = static_cast<uint32_t>(at);
            entry.name_size = static_cast<uint32_t>(name_size);
            entry.path = static_cast<uint32_t>(at + name_size);
            entry.gx_format = name_gx_format(std::string_view(name, name_size));
            ok = index->files.push_back(entry);
        }
    }
    // The names, once chars holds them all: the first file of a name is kept, and each folder's repeats are logged
    // once.
    Vector<uint8_t> repeated;
    ok = ok && index->names.reserve(index->files.size()) && repeated.resize(folders.size(), 0);
    for (uint32_t i = 0; ok && i < index->files.size(); ++i) {
        const Index::File& entry = index->files[i];
        const auto inserted =
            index->names.try_emplace(std::string_view(index->chars.data() + entry.name, entry.name_size), i);
        ok = inserted.value != nullptr;
        if (ok && !inserted.inserted)
            repeated[entry.folder] = 1;
    }
    if (!ok) {
        SL_WARN("render", "texture packs: memory ran out while indexing %s", root);
        mem_delete(index);
        return;
    }
    for (uint32_t f = 0; f < folders.size(); ++f) {
        SL_INFO("render", "texture packs: %s/%.*s is in use", root, static_cast<int>(folders[f].size()),
                folders[f].data());
        if (repeated[f])
            SL_WARN("render", "texture packs: %s/%.*s repeats names already indexed: the first file of each is used",
                    root, static_cast<int>(folders[f].size()), folders[f].data());
    }

    const auto count = static_cast<uint32_t>(index->names.size());
    {
        std::lock_guard lock(mutex_);
        if (!stopping_ && index_serial_.load(std::memory_order_relaxed) == serial && count > 0) {
            index->generation = next_generation();
            index_ = index;
            index = nullptr;
            files_.store(count, std::memory_order_relaxed);
            g_generation.store(index_->generation, std::memory_order_release);
        }
    }
    if (index && count == 0)
        SL_INFO("render", "texture packs: the packs of %s hold no texture", id);
    else if (!index)
        SL_INFO("render", "texture packs: %u texture%s indexed for %s", count, count == 1 ? "" : "s", id);
    mem_delete(index);
}

uint64_t TexturePacks::find(const char* const* names, uint32_t count) {
    if (!names || texture_pack_generation() == 0)
        return 0;
    std::lock_guard lock(mutex_);
    if (!index_)
        return 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!names[i])
            continue;
        if (const uint32_t* file = index_->names.find(std::string_view(names[i]))) {
            return uint64_t{index_->generation} << 32 | uint64_t{index_->files[*file].gx_format} << 24 |
                   uint64_t{*file + 1};
        }
    }
    return 0;
}

// ---- Loads ----------------------------------------------------------------------------------------------------

void TexturePacks::texture_made(uint32_t id, const Texture& texture, uint64_t serial) {
    const uint32_t generation = texture_pack_entry_generation(texture.pack);
    if (generation != loads_generation_)
        follow(generation);
    const uint32_t file = static_cast<uint32_t>(texture.pack & 0xffffff) - 1;
    const auto gx_format = static_cast<uint8_t>(texture.pack >> 24);
    found_.fetch_add(1, std::memory_order_relaxed);
    ++counts_[std::min<uint32_t>(gx_format, 15)].found;
    Load* load = loads_.find(file);
    if (!load) {
        load = loads_.try_emplace(file).value;
        if (!load) {
            sink_->texture_kept(id); // drawn as it is: memory ran out
            return;
        }
        load->gx_format = gx_format;
        bool start = false;
        {
            std::lock_guard lock(mutex_);
            if (!requests_.push_back(Request{file, generation, texture.width, texture.height})) {
                (void)loads_.erase(file);
                sink_->texture_kept(id);
                return;
            }
            start = loaders_ < max_loaders;
            loaders_ += start ? 1 : 0;
        }
        ++loading_;
        if (start)
            jobs_.submit(group_, &load_job, this);
        load = loads_.find(file); // unchanged: nothing was inserted since
    } else if (load->state == State::refused) {
        sink_->texture_kept(id);
        return;
    }
    if (!waiting_.push_back(Waiting{id, file, serial, gx_format})) {
        sink_->texture_kept(id);
        return;
    }
    ++load->users;
    load->last_used = serial;
}

void TexturePacks::drop(uint32_t id) {
    for (Vector<Waiting>* list : {&waiting_, &leveling_}) {
        for (size_t i = 0; i < list->size(); ++i) {
            if ((*list)[i].id != id)
                continue;
            if (Load* load = loads_.find((*list)[i].file))
                --load->users;
            list->erase(i);
            return;
        }
    }
}

void TexturePacks::run_loads() {
    String path;
    for (;;) {
        Request request{};
        LevelJob job;
        bool have = false, have_job = false, named = false, levels = false;
        {
            std::lock_guard lock(mutex_);
            while (!have && !stopping_ && next_request_ < requests_.size()) {
                request = requests_[next_request_++];
                have = index_ && request.generation == index_->generation && request.file < index_->files.size();
                if (have)
                    named = path.assign(index_->chars.data() + index_->files[request.file].path);
            }
            levels = levels_;
            if (!have) {
                requests_.clear();
                next_request_ = 0;
                // No load waits: a levels job released, those of packs no longer in use dropped.
                while (!have_job && !stopping_ && !level_jobs_.empty()) {
                    job = std::move(level_jobs_[0]);
                    level_jobs_.erase(0);
                    have_job = index_ && job.generation == index_->generation && job.file < index_->files.size();
                    if (have_job)
                        named = path.assign(index_->chars.data() + index_->files[job.file].path);
                }
                if (!have_job) {
                    --loaders_;
                    return;
                }
            }
        }
        Completion completion;
        completion.file = have ? request.file : job.file;
        completion.generation = have ? request.generation : job.generation;
        completion.levels_only = have_job;
        if (named && have)
            load(path.c_str(), request, levels, &completion);
        else if (named)
            make_job_levels(path.c_str(), job, &completion);
        std::lock_guard lock(mutex_);
        if (!completions_.push_back(std::move(completion)))
            SL_WARN("render", "texture packs: memory ran out: %s waits for nothing", path.c_str());
    }
}

void TexturePacks::load(const char* path, const Request& request, bool make, Completion* out) const {
    const std::string_view file(path);
    const size_t dot = file.rfind('.');
    const std::string_view stem = file.substr(0, dot), extension = file.substr(dot);
    const bool dds = ends_with_folded(extension, ".dds");
    const char* why = nullptr;
    Vector<uint8_t> bytes;
    DdsLevels levels;

    // Its own levels: a DDS file's, as its header counts them, or a PNG file's one.
    const auto read_level = [&](const char* at, bool mip, DdsLevels* into) {
        if (!read_file(at, bytes, &why))
            return false;
        if (dds)
            return read_dds(bytes.data(), bytes.size(), mip, into, &why);
        *into = {};
        if (!platform::decode_png(bytes.data(), bytes.size(), &into->width, &into->height, &into->bytes)) {
            why = "it is not a PNG file this build reads";
            return false;
        }
        into->format = SL_TEXTURE_RGBA8;
        into->count = into->read = 1;
        return true;
    };
    if (!read_level(path, false, &levels)) {
        SL_WARN("render", "texture packs: %s is not used: %s", path, why);
        return;
    }

    // More levels from <stem>_mip<N> files, N counting on from the levels read, until one is missing: Dolphin's
    // LoadMips, then PurgeInvalidMipsFromTextureData. A level not half the one before, or a second 1 x 1, is dropped
    // with every level after it, which are still read; a level that cannot be read refuses the replacement.
    uint32_t kept = levels.count;
    bool dropping = levels.read > levels.count;
    DdsLevels mip;
    for (uint32_t n = levels.read;; ++n) {
        char at[SL_FS_MAX_PATH];
        const int size = std::snprintf(at, sizeof at, "%.*s_mip%u%.*s", static_cast<int>(stem.size()), stem.data(), n,
                                       static_cast<int>(extension.size()), extension.data());
        sl_file_info info{};
        if (size < 0 || static_cast<size_t>(size) >= sizeof at || sl_fs_stat(at, &info) != SL_OK)
            break;
        if (!read_level(at, true, &mip)) {
            SL_WARN("render", "texture packs: %s is not used: its level %s: %s", path, at, why);
            return;
        }
        if (dropping)
            continue;
        const uint32_t width = texture_level_side(levels.width, kept - 1);
        const uint32_t height = texture_level_side(levels.height, kept - 1);
        if (width == 1 && height == 1) {
            SL_WARN("render", "texture packs: %s has more than one 1 x 1 level: %s and those after it are dropped",
                    path, at);
            dropping = true;
            continue;
        }
        if (mip.width != std::max(width / 2, 1u) || mip.height != std::max(height / 2, 1u)) {
            SL_WARN("render",
                    "texture packs: %s's level %s is %" PRIu32 " x %" PRIu32 ", not %" PRIu32 " x %" PRIu32
                    ": it and those after it are dropped",
                    path, at, mip.width, mip.height, std::max(width / 2, 1u), std::max(height / 2, 1u));
            dropping = true;
            continue;
        }
        if (mip.format != levels.format) {
            SL_WARN("render", "texture packs: %s is not used: its levels' formats differ", path);
            return;
        }
        const size_t at_byte = levels.bytes.size();
        if (!levels.bytes.resize(at_byte + mip.bytes.size())) {
            SL_WARN("render", "texture packs: %s is not used: memory ran out", path);
            return;
        }
        std::memcpy(levels.bytes.data() + at_byte, mip.bytes.data(), mip.bytes.size());
        ++kept;
    }

    // What the device takes, and Dolphin's notices of sizes.
    if (levels.width > max_side || levels.height > max_side) {
        SL_WARN("render", "texture packs: %s is not used: it is %" PRIu32 " x %" PRIu32 ", larger than %" PRIu32, path,
                levels.width, levels.height, max_side);
        return;
    }
    // Levels made for a replacement of one level (texture_levels.hpp): BC1, BC2 and BC3 become BC7, so they are made
    // only where the device samples BC7. Where it samples the file's format, the replacement is handed over at that
    // level first and its levels are made by a job after it (17c); where it does not, they are made now.
    bool made = false, follows = false;
    if (make && kept == 1 && (levels.width > 1 || levels.height > 1) &&
        (levels.format == SL_TEXTURE_RGBA8 || levels.format == SL_TEXTURE_BC7 || sink_->can_sample(SL_TEXTURE_BC7))) {
        follows = sink_->can_sample(levels.format);
        if (!follows) {
            const uint64_t start = sl_time_now_ns();
            made = make_levels(&levels.format, levels.width, levels.height, &levels.bytes, &kept);
            if (made)
                levels_ns_.fetch_add(sl_time_now_ns() - start, std::memory_order_relaxed);
            else
                SL_WARN("render", "texture packs: %s is used without levels: memory ran out making them", path);
        }
    }
    if (!sink_->can_sample(levels.format)) {
        SL_WARN("render", "texture packs: %s is not used: the device cannot sample %s", path,
                format_name(levels.format));
        return;
    }
    if (levels.bytes.size() > cache_bytes) {
        SL_WARN("render", "texture packs: %s is not used: it is larger than the 256 MiB cache", path);
        return;
    }
    if (uint64_t{levels.width} * request.height != uint64_t{levels.height} * request.width)
        SL_WARN("render",
                "texture packs: %s is %" PRIu32 " x %" PRIu32 ", a ratio of sides other than the game's "
                "texture's, %" PRIu32 " x %" PRIu32,
                path, levels.width, levels.height, request.width, request.height);
    else if (levels.width % request.width != 0 || levels.height % request.height != 0)
        SL_WARN("render",
                "texture packs: %s is %" PRIu32 " x %" PRIu32 ", not a whole multiple of the game's "
                "texture's %" PRIu32 " x %" PRIu32,
                path, levels.width, levels.height, request.width, request.height);
    if (follows && !out->first.assign(levels.bytes.data(), levels.bytes.size()))
        SL_WARN("render", "texture packs: %s is used without levels: memory ran out making them", path);
    out->ok = true;
    out->made = made;
    out->format = levels.format;
    out->width = levels.width;
    out->height = levels.height;
    out->levels = kept;
    out->bytes = std::move(levels.bytes);
}

void TexturePacks::make_job_levels(const char* path, LevelJob& job, Completion* out) const {
    const uint64_t start = sl_time_now_ns();
    sl_texture_format format = job.format;
    uint32_t levels = 1;
    if (!make_levels(&format, job.width, job.height, &job.bytes, &levels)) {
        SL_WARN("render", "texture packs: %s is used without levels: memory ran out making them", path);
        return;
    }
    levels_ns_.fetch_add(sl_time_now_ns() - start, std::memory_order_relaxed);
    if (job.bytes.size() > cache_bytes) {
        SL_WARN("render", "texture packs: %s is used without levels: they are larger than the 256 MiB cache", path);
        return;
    }
    out->ok = true;
    out->made = true;
    out->format = format;
    out->width = job.width;
    out->height = job.height;
    out->levels = levels;
    out->bytes = std::move(job.bytes);
}

// ---- Delivery -------------------------------------------------------------------------------------------------

void TexturePacks::follow(uint32_t generation) {
    if (loads_generation_ != 0)
        log_summary();
    if (delivered_) {
        sink_->textures_unreplaced();
        delivered_ = false;
    }
    loads_.clear();
    waiting_.clear();
    leveling_.clear();
    releasing_.clear();
    taken_.clear();
    loading_ = 0;
    levels_pending_ = 0;
    cached_bytes_ = 0;
    cached_.store(0, std::memory_order_relaxed);
    {
        std::lock_guard lock(mutex_);
        requests_.clear();
        next_request_ = 0;
        level_jobs_.clear();
        completions_.clear();
        if (generation == 0) {
            requests_.reset();
            level_jobs_.reset();
            completions_.reset();
        }
    }
    if (generation == 0) {
        loads_ = {};
        waiting_.reset();
        leveling_.reset();
        releasing_.reset();
        taken_.reset();
    }
    loads_generation_ = generation;
}

void TexturePacks::deliver_loads(RenderSink& sink, uint64_t serial) {
    const uint32_t generation = texture_pack_generation();
    if (generation != loads_generation_)
        follow(generation);

    // The finished loads, and the levels made for loads taken before.
    if (loading_ > 0 || levels_pending_ > 0) {
        {
            std::lock_guard lock(mutex_);
            taken_.swap(completions_);
        }
        for (Completion& completion : taken_) {
            Load* load = completion.generation == loads_generation_ ? loads_.find(completion.file) : nullptr;
            if (completion.levels_only) {
                if (!load || !load->levels_pending)
                    continue;
                load->levels_pending = false;
                --levels_pending_;
                if (completion.ok) {
                    mipmapped_.fetch_add(1, std::memory_order_relaxed);
                    cached_bytes_ -= load->bytes.size();
                    load->format = completion.format;
                    load->levels = completion.levels;
                    load->made = true;
                    load->bytes = std::move(completion.bytes);
                    cached_bytes_ += load->bytes.size();
                }
                continue;
            }
            if (!load || load->state != State::loading)
                continue;
            --loading_;
            Counts& counts = counts_[std::min<uint32_t>(load->gx_format, 15)];
            if (!completion.ok) {
                load->state = State::refused;
                refused_.fetch_add(1, std::memory_order_relaxed);
                ++counts.refused;
                continue;
            }
            load->state = State::ready;
            load->format = completion.format;
            load->width = completion.width;
            load->height = completion.height;
            load->levels = completion.levels;
            load->made = completion.made;
            load->bytes = std::move(completion.bytes);
            cached_bytes_ += load->bytes.size();
            loads_done_.fetch_add(1, std::memory_order_relaxed);
            ++counts.loaded;
            if (completion.made)
                mipmapped_.fetch_add(1, std::memory_order_relaxed);
            if (!completion.first.empty()) {
                LevelJob job;
                job.file = completion.file;
                job.generation = completion.generation;
                job.format = completion.format;
                job.width = completion.width;
                job.height = completion.height;
                job.bytes = std::move(completion.first);
                if (releasing_.push_back(std::move(job))) {
                    load->levels_pending = true;
                    ++levels_pending_;
                }
            }
        }
        taken_.clear();
    }

    // The textures waiting, in the order they were made: the first always, the rest within the frame's bytes.
    uint64_t sent = 0;
    size_t kept = 0;
    for (size_t i = 0; i < waiting_.size(); ++i) {
        const Waiting wait = waiting_[i];
        Load* load = loads_.find(wait.file);
        if (load && load->state == State::loading) {
            waiting_[kept++] = wait;
            continue;
        }
        if (!load || load->state == State::refused) {
            if (load)
                --load->users;
            sink.texture_kept(wait.id);
            continue;
        }
        const uint64_t bytes = load->bytes.size();
        if (sent > 0 && sent + bytes > frame_bytes) {
            waiting_[kept++] = wait;
            continue;
        }
        Texture replacement;
        replacement.width = load->width;
        replacement.height = load->height;
        replacement.format = load->format;
        replacement.mip_count = load->levels;
        sink.texture_replaced(wait.id, replacement, load->bytes.data(), load->made);
        delivered_ = true;
        sent += bytes;
        // Its levels to come: it waits for them, kept a user of the load.
        if (!load->levels_pending || !leveling_.push_back(Waiting{wait.id, wait.file, serial, wait.gx_format}))
            --load->users;
        load->last_used = serial;
        ++counts_[std::min<uint32_t>(wait.gx_format, 15)].replaced;
        replaced_.fetch_add(1, std::memory_order_relaxed);
        const uint64_t waited = serial > wait.serial ? serial - wait.serial : 0;
        wait_frames_.fetch_add(waited, std::memory_order_relaxed);
        const auto most = static_cast<uint32_t>(std::min<uint64_t>(waited, UINT32_MAX));
        if (most > wait_most_.load(std::memory_order_relaxed))
            wait_most_.store(most, std::memory_order_relaxed);
    }
    (void)waiting_.resize(kept);

    // The textures handed a load's one level whose levels are made, in the order they were handed it, within what
    // the frame's bytes leave; those whose levels were not made keep their first.
    kept = 0;
    for (size_t i = 0; i < leveling_.size(); ++i) {
        const Waiting wait = leveling_[i];
        Load* load = loads_.find(wait.file);
        if (load && load->levels_pending) {
            leveling_[kept++] = wait;
            continue;
        }
        if (!load || !load->made) {
            if (load)
                --load->users;
            continue;
        }
        const uint64_t bytes = load->bytes.size();
        if (sent > 0 && sent + bytes > frame_bytes) {
            leveling_[kept++] = wait;
            continue;
        }
        Texture replacement;
        replacement.width = load->width;
        replacement.height = load->height;
        replacement.format = load->format;
        replacement.mip_count = load->levels;
        sink.texture_replaced(wait.id, replacement, load->bytes.data(), true);
        sent += bytes;
        --load->users;
        load->last_used = serial;
        levels_replaced_.fetch_add(1, std::memory_order_relaxed);
        levels_wait_frames_.fetch_add(serial > wait.serial ? serial - wait.serial : 0, std::memory_order_relaxed);
    }
    (void)leveling_.resize(kept);

    // The levels jobs of the loads taken at this submit, released to the workers, one started if fewer than
    // max_loaders run.
    if (!releasing_.empty()) {
        bool start = false;
        size_t released = 0;
        {
            std::lock_guard lock(mutex_);
            while (released < releasing_.size() && level_jobs_.push_back(std::move(releasing_[released])))
                ++released;
            start = released > 0 && loaders_ < max_loaders;
            loaders_ += start ? 1 : 0;
        }
        for (size_t i = released; i < releasing_.size(); ++i) {
            SL_WARN("render", "texture packs: memory ran out: a replacement is used without levels");
            if (Load* load = loads_.find(releasing_[i].file); load && load->levels_pending) {
                load->levels_pending = false;
                --levels_pending_;
            }
        }
        releasing_.clear();
        if (start)
            jobs_.submit(group_, &load_job, this);
    }

    if (cached_bytes_ > cache_bytes)
        evict();
    cached_.store(cached_bytes_, std::memory_order_relaxed);
}

void TexturePacks::evict() {
    struct Candidate {
        uint64_t last_used;
        uint32_t file;
    };
    Vector<Candidate> candidates;
    for (auto [file, load] : loads_)
        if (load.state == State::ready && load.users == 0 && !load.levels_pending &&
            !candidates.push_back(Candidate{load.last_used, file}))
            return;
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.last_used != b.last_used ? a.last_used < b.last_used : a.file < b.file;
    });
    for (const Candidate& candidate : candidates) {
        if (cached_bytes_ <= cache_bytes / 8 * 7)
            break;
        cached_bytes_ -= loads_.find(candidate.file)->bytes.size();
        (void)loads_.erase(candidate.file);
    }
}

void TexturePacks::log_summary() {
    for (uint32_t f = 0; f < 16; ++f) {
        const Counts& c = counts_[f];
        if (c.found == 0 && c.loaded == 0 && c.refused == 0 && c.replaced == 0)
            continue;
        if (f < 15)
            SL_INFO("render",
                    "texture packs, GX format %" PRIu32 ": %" PRIu32 " found, %" PRIu32 " loaded, %" PRIu32
                    " refused, %" PRIu32 " replaced",
                    f, c.found, c.loaded, c.refused, c.replaced);
        else
            SL_INFO("render",
                    "texture packs, names of no GX format: %" PRIu32 " found, %" PRIu32 " loaded, %" PRIu32
                    " refused, %" PRIu32 " replaced",
                    c.found, c.loaded, c.refused, c.replaced);
        counts_[f] = {};
    }
    const uint64_t mipmapped = mipmapped_.load(std::memory_order_relaxed);
    const uint64_t levels_ns = levels_ns_.load(std::memory_order_relaxed);
    if (mipmapped != logged_mipmapped_)
        SL_INFO("render", "texture packs: levels made for %" PRIu64 " loads in %.1f ms on their workers",
                mipmapped - logged_mipmapped_, static_cast<double>(levels_ns - logged_levels_ns_) / 1e6);
    logged_mipmapped_ = mipmapped;
    logged_levels_ns_ = levels_ns;
}

// ---- Lifetime -------------------------------------------------------------------------------------------------

void TexturePacks::shutdown() {
    if (!sink_)
        return;
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        index_serial_.fetch_add(1, std::memory_order_relaxed);
        requests_.clear();
        next_request_ = 0;
        level_jobs_.clear();
    }
    if (jobs_started_) {
        jobs_.stop(); // the jobs queued return at once
        jobs_started_ = false;
    }
    follow(0);
    Index* old = nullptr;
    {
        std::lock_guard lock(mutex_);
        old = index_;
        index_ = nullptr;
        loaders_ = 0;
        stopping_ = false;
        levels_ = false;
    }
    mem_delete(old);
    g_generation.store(0, std::memory_order_release);
    on_ = false;
    sink_ = nullptr;
    files_.store(0, std::memory_order_relaxed);
    for (auto* counter : {&made_, &found_, &loads_done_, &refused_, &replaced_, &wait_frames_, &levels_replaced_,
                          &levels_wait_frames_, &cached_, &mipmapped_, &levels_ns_})
        counter->store(0, std::memory_order_relaxed);
    logged_mipmapped_ = logged_levels_ns_ = 0;
    wait_most_.store(0, std::memory_order_relaxed);
}

void TexturePacks::stats(sl_render_stats& out) const {
    out.pack_files = files_.load(std::memory_order_relaxed);
    out.pack_textures_made = made_.load(std::memory_order_relaxed);
    out.pack_textures_found = found_.load(std::memory_order_relaxed);
    out.pack_loads = loads_done_.load(std::memory_order_relaxed);
    out.pack_loads_refused = refused_.load(std::memory_order_relaxed);
    out.pack_textures_replaced = replaced_.load(std::memory_order_relaxed);
    out.pack_wait_frames = wait_frames_.load(std::memory_order_relaxed);
    out.pack_wait_most = wait_most_.load(std::memory_order_relaxed);
    out.pack_cached_bytes = cached_.load(std::memory_order_relaxed);
    out.pack_mipmapped = mipmapped_.load(std::memory_order_relaxed);
    out.pack_levels_replaced = levels_replaced_.load(std::memory_order_relaxed);
    out.pack_levels_wait_frames = levels_wait_frames_.load(std::memory_order_relaxed);
}

} // namespace sonar::render
