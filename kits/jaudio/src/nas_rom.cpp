// SPDX-License-Identifier: GPL-3.0-or-later
// A Nas_* engine's audio ROM laid out for the host (nas_rom.h). The console's banks are read as the engine reads
// them, big-endian with 32-bit offsets, by the counts in the bank table; the host's are written field by field.
#include <sonar/endian.h>
#include <sonar/base/sized.h>
#include <sonar/kit/jaudio/nas_rom.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

#if UINTPTR_MAX == UINT64_MAX
static_assert(sizeof(sl_jaudio_nas_wavetable) == 0x20);
static_assert(offsetof(sl_jaudio_nas_wavetable, sample) == 0x08);
static_assert(sizeof(sl_jaudio_nas_tuned_sample) == 0x10);
static_assert(sizeof(sl_jaudio_nas_instrument) == 0x40);
static_assert(offsetof(sl_jaudio_nas_instrument, low_pitch_tuned_sample) == 0x10);
static_assert(sizeof(sl_jaudio_nas_drum) == 0x20);
static_assert(offsetof(sl_jaudio_nas_drum, tuned_sample) == 0x08);
static_assert(offsetof(sl_jaudio_nas_drum, envelope) == 0x18);
static_assert(sizeof(sl_jaudio_nas_sound_effect) == 0x10);
#endif
static_assert(sizeof(sl_jaudio_nas_loop) == 0x30);
static_assert(sizeof(sl_jaudio_nas_book) == 0x08);
static_assert(sizeof(sl_jaudio_nas_entry) == 0x10);

// The engine's envelope commands that end one (Nas_EnvInit's loop): ADSR_DISABLE, HANG, GOTO and RESTART.
bool ends_envelope(int16_t delay) { return delay == 0 || delay == -1 || delay == -2 || delay == -3; }

uint32_t round_up(uint32_t value, uint32_t to) { return (value + to - 1) & ~(to - 1); }

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

enum class Kind : uint8_t { head, drums, effects, instrument, drum, wave, loop, book, envelope };

const char* kind_name(Kind kind) {
    switch (kind) {
    case Kind::head: return "head";
    case Kind::drums: return "drum list";
    case Kind::effects: return "sound effects";
    case Kind::instrument: return "instrument";
    case Kind::drum: return "drum";
    case Kind::wave: return "wave table";
    case Kind::loop: return "loop";
    case Kind::book: return "book";
    case Kind::envelope: return "envelope";
    }
    return "?";
}

// The kind with its article, for errors.
std::string a_kind(Kind kind) {
    return (kind == Kind::instrument || kind == Kind::envelope ? "an " : "a ") + std::string(kind_name(kind));
}

constexpr uint32_t console_tuned = 0x08, console_wave = 0x10, console_instrument = 0x20, console_drum = 0x10;

struct Item {
    Kind kind;
    uint32_t console_size;
    uint32_t host_size;
    uint32_t host_offset;
};

struct Limits {
    uint32_t relocated_base, persistent_room, temporary_room;
};

// One bank: the walk, then the host layout.
class Bank {
  public:
    Bank(uint32_t index, const sl_jaudio_nas_entry& entry, const uint8_t* console, const Limits& limits,
         std::string& error)
        : index_(index), entry_(entry), b_(console), size_(entry.size), limits_(limits), error_(error) {}

    bool walk() {
        const uint32_t instruments = entry_.instruments, drums = entry_.drums, effects = entry_.sound_effects;
        if (instruments > SL_JAUDIO_NAS_MAX_INSTRUMENTS)
            return fail(0, std::to_string(instruments) + " instruments, past the engine's " +
                               std::to_string(SL_JAUDIO_NAS_MAX_INSTRUMENTS));
        if (add(0, Kind::head, 4 * (2 + instruments), sizeof(uintptr_t) * (2 + instruments)) < 0)
            return false;
        const uint32_t drum_list = be32(0), effect_list = be32(4);
        if (drum_list != 0 && drums != 0) {
            if (add(drum_list, Kind::drums, 4 * drums, sizeof(uintptr_t) * drums) < 0)
                return false;
            for (uint32_t i = 0; i < drums; i++) {
                const uint32_t drum = be32(drum_list + 4 * i);
                if (drum == 0)
                    continue;
                const int added = add(drum, Kind::drum, console_drum, sizeof(sl_jaudio_nas_drum));
                if (added < 0 || (added > 0 && (!tuned(drum + 4) || !envelope(be32(drum + 0xC), drum))))
                    return false;
            }
        }
        if (effect_list != 0 && effects != 0) {
            if (add(effect_list, Kind::effects, console_tuned * effects, sizeof(sl_jaudio_nas_sound_effect) * effects) <
                0)
                return false;
            for (uint32_t i = 0; i < effects; i++) {
                if (be32(effect_list + console_tuned * i) != 0 && !tuned(effect_list + console_tuned * i))
                    return false;
            }
        }
        for (uint32_t i = 0; i < instruments; i++) {
            const uint32_t inst = be32(8 + 4 * i);
            if (inst == 0)
                continue;
            const int added = add(inst, Kind::instrument, console_instrument, sizeof(sl_jaudio_nas_instrument));
            if (added < 0)
                return false;
            if (added == 0)
                continue;
            if (b_[inst + 1] != 0 && !tuned(inst + 0x08))
                return false;
            if (!tuned(inst + 0x10))
                return false;
            if (b_[inst + 2] != 0x7F && !tuned(inst + 0x18))
                return false;
            if (!envelope(be32(inst + 4), inst))
                return false;
        }
        return lay_out();
    }

    uint32_t host_size() const { return host_size_; }

    // Writes the host bank at `out`, host_size() bytes already zero.
    bool write(uint8_t* out) {
        const uint32_t instruments = entry_.instruments, drums = entry_.drums, effects = entry_.sound_effects;
        for (const auto& [offset, item] : items_) {
            uint8_t* d = out + item.host_offset;
            const uint8_t* s = b_ + offset;
            switch (item.kind) {
            case Kind::head:
                put(d, 0, drums != 0 && be32(0) != 0 ? map(be32(0)) : 0);
                put(d, 1, effects != 0 && be32(4) != 0 ? map(be32(4)) : 0);
                for (uint32_t i = 0; i < instruments; i++)
                    put(d, 2 + i, be32(8 + 4 * i) != 0 ? map(be32(8 + 4 * i)) : 0);
                break;
            case Kind::drums:
                for (uint32_t i = 0; i < drums; i++)
                    put(d, i, be32(offset + 4 * i) != 0 ? map(be32(offset + 4 * i)) : 0);
                break;
            case Kind::effects:
                for (uint32_t i = 0; i < effects; i++) {
                    sl_jaudio_nas_sound_effect effect;
                    std::memset(&effect, 0, sizeof effect); // every byte, the host's padding among them
                    tuned_sample(effect.tuned_sample, offset + console_tuned * i,
                                 be32(offset + console_tuned * i) != 0);
                    std::memcpy(d + sizeof effect * i, &effect, sizeof effect);
                }
                break;
            case Kind::instrument: {
                sl_jaudio_nas_instrument inst;
                std::memset(&inst, 0, sizeof inst);
                inst.is_relocated = s[0];
                inst.normal_range_low = s[1];
                inst.normal_range_high = s[2];
                inst.adsr_decay_idx = s[3];
                inst.envelope = map(be32(offset + 4));
                tuned_sample(inst.low_pitch_tuned_sample, offset + 0x08, inst.normal_range_low != 0);
                tuned_sample(inst.normal_pitch_tuned_sample, offset + 0x10, true);
                tuned_sample(inst.high_pitch_tuned_sample, offset + 0x18, inst.normal_range_high != 0x7F);
                std::memcpy(d, &inst, sizeof inst);
                break;
            }
            case Kind::drum: {
                sl_jaudio_nas_drum drum;
                std::memset(&drum, 0, sizeof drum);
                drum.adsr_decay_idx = s[0];
                drum.pan = s[1];
                drum.is_relocated = s[2];
                tuned_sample(drum.tuned_sample, offset + 4, true);
                drum.envelope = map(be32(offset + 0xC));
                std::memcpy(d, &drum, sizeof drum);
                break;
            }
            case Kind::wave: {
                const uint32_t bits = be32(offset);
                sl_jaudio_nas_wavetable wave;
                std::memset(&wave, 0, sizeof wave);
                wave.bit31 = (bits & 0x80000000u) != 0;
                wave.codec = (bits >> 28) & 7;
                wave.medium = (bits >> 26) & 3;
                wave.bit26 = (bits >> 25) & 1;
                wave.is_relocated = (bits >> 24) & 1;
                wave.size = bits & 0xFFFFFF;
                wave.sample = be32(offset + 4);
                wave.loop = wave.size != 0 ? map(be32(offset + 8)) : 0;
                wave.book = wave.size != 0 ? map(be32(offset + 0xC)) : 0;
                std::memcpy(d, &wave, sizeof wave);
                break;
            }
            case Kind::loop: {
                // The console's 0x10 bytes, and the predictor state only when it is there.
                sl_jaudio_nas_loop loop{};
                loop.loop_start = be32(offset);
                loop.loop_end = be32(offset + 4);
                loop.count = be32(offset + 8);
                loop.sample_end = be32(offset + 0xC);
                for (uint32_t i = 0; 0x10 + 2 * i < item.console_size; i++)
                    loop.predictor_state[i] = static_cast<int16_t>(sl_load_be16(s + 0x10 + 2 * i));
                std::memcpy(d, &loop, item.host_size);
                break;
            }
            case Kind::book: {
                sl_jaudio_nas_book book{};
                book.order = static_cast<int32_t>(be32(offset));
                book.n_predictors = static_cast<int32_t>(be32(offset + 4));
                std::memcpy(d, &book, sizeof book);
                for (uint32_t i = sizeof book; i < item.console_size; i += 2) {
                    const uint16_t value = sl_load_be16(s + i);
                    std::memcpy(d + i, &value, 2);
                }
                break;
            }
            case Kind::envelope: std::memcpy(d, s, item.console_size); break;
            }
        }
        return error_.empty();
    }

  private:
    uint32_t be32(uint32_t offset) const { return sl_load_be32(b_ + offset); }

    bool fail(uint32_t offset, const std::string& what) {
        error_ = "bank " + std::to_string(index_) + " at " + hex(offset) + ": " + what;
        return false;
    }

    // 1 for a new structure, 0 for one the walk has reached before, -1 for an error.
    int add(uint32_t offset, Kind kind, uint32_t console_size, uint32_t host_size) {
        if (offset >= size_ || console_size > size_ - offset)
            return fail(offset, a_kind(kind) + " past the bank's " + hex(size_) + " bytes"), -1;
        const auto found = items_.find(offset);
        if (found != items_.end()) {
            if (found->second.kind != kind || found->second.console_size != console_size)
                return fail(offset, a_kind(kind) + " where a " + kind_name(found->second.kind) + " is"), -1;
            return 0;
        }
        items_.emplace(offset, Item{kind, console_size, host_size, 0});
        return 1;
    }

    // A tuned sample whose wave table the engine relocates (__WaveTouch).
    bool tuned(uint32_t at) {
        const uint32_t wave = be32(at);
        if (wave == 0)
            return fail(at, "a sample with no wave table, which the engine would read from the bank's start");
        const int added = add(wave, Kind::wave, console_wave, sizeof(sl_jaudio_nas_wavetable));
        if (added <= 0)
            return added == 0;
        const uint32_t bits = be32(wave);
        if ((bits >> 24) & 1)
            return fail(wave, "a wave table already marked relocated");
        if ((bits & 0xFFFFFF) == 0)
            return true;
        const uint32_t loop = be32(wave + 8), book = be32(wave + 0xC);
        if (loop == 0 || book == 0)
            return fail(wave, "a wave table with no loop or book, which the engine would read from the bank's start");
        if (uint64_t{loop} + 0x10 > size_)
            return fail(loop, "a loop past the bank");
        const uint32_t loop_size = be32(loop + 8) != 0 ? 0x30 : 0x10;
        if (add(loop, Kind::loop, loop_size, loop_size) < 0)
            return false;
        if (uint64_t{book} + 8 > size_)
            return fail(book, "a book past the bank");
        const uint64_t entries = uint64_t{be32(book)} * be32(book + 4);
        if (entries > size_ / 16)
            return fail(book, "a book of " + std::to_string(entries) + " predictors' orders, past the bank");
        const uint32_t book_size = 8 + static_cast<uint32_t>(entries) * 16;
        return add(book, Kind::book, book_size, book_size) >= 0;
    }

    // An envelope: delay and value pairs, to the entry that ends it.
    bool envelope(uint32_t at, uint32_t owner) {
        if (at == 0)
            return fail(owner, "an envelope at 0, which the engine would read from the bank's start");
        uint32_t length = 0;
        for (;;) {
            if (uint64_t{at} + length + 4 > size_)
                return fail(at, "an envelope with no end in the bank");
            const int16_t delay = static_cast<int16_t>(sl_load_be16(b_ + at + length));
            length += 4;
            if (ends_envelope(delay))
                break;
        }
        return add(at, Kind::envelope, length, length) >= 0;
    }

    bool lay_out() {
        uint32_t console_end = 0, host_end = 0;
        Kind previous = Kind::head;
        for (auto& [offset, item] : items_) {
            if (offset < console_end)
                return fail(offset, a_kind(item.kind) + " overlapping the " + kind_name(previous) + " before it");
            item.host_offset = round_up(host_end, 16);
            console_end = offset + item.console_size;
            host_end = item.host_offset + item.host_size;
            previous = item.kind;
        }
        host_size_ = round_up(host_end, 32);
        if (host_size_ > limits_.relocated_base)
            return fail(0,
                        hex(host_size_) + " bytes on the host, past the relocated base " + hex(limits_.relocated_base));
        const uint32_t room = entry_.cache_type == SL_JAUDIO_NAS_CACHE_PERSISTENT  ? limits_.persistent_room
                              : entry_.cache_type == SL_JAUDIO_NAS_CACHE_TEMPORARY ? limits_.temporary_room
                                                                                   : 0;
        if (room != 0 && host_size_ > room)
            return fail(0, hex(host_size_) + " bytes on the host, past its cache's " + hex(room));
        return true;
    }

    uintptr_t map(uint32_t offset) {
        const auto found = items_.find(offset);
        if (found == items_.end()) {
            fail(offset, "a pointer to no structure the walk reached");
            return 0;
        }
        return found->second.host_offset;
    }

    // Sets the fields in place, in a structure already cleared, as a copy need not keep its padding zero.
    void tuned_sample(sl_jaudio_nas_tuned_sample& tuned, uint32_t at, bool relocated) {
        tuned.wavetable = relocated ? map(be32(at)) : 0;
        const uint32_t tuning = be32(at + 4);
        std::memcpy(&tuned.tuning, &tuning, sizeof tuning);
    }

    static void put(uint8_t* d, uint32_t index, uintptr_t value) {
        std::memcpy(d + sizeof value * index, &value, sizeof value);
    }

    uint32_t index_;
    const sl_jaudio_nas_entry& entry_;
    const uint8_t* b_;
    uint32_t size_;
    const Limits& limits_;
    std::string& error_;
    uint32_t host_size_ = 0;
    std::map<uint32_t, Item> items_;
};

sl_result failed(const sl_jaudio_nas_rom_desc* desc, const std::string& error) {
    if (desc->error != nullptr && desc->error_size != 0) {
        const size_t length = std::min(error.size(), desc->error_size - 1);
        std::memcpy(desc->error, error.data(), length);
        desc->error[length] = '\0';
    }
    return SL_ERROR_IO;
}

} // namespace

sl_result sl_jaudio_nas_rom_layout(const sl_jaudio_nas_rom_desc* desc, size_t* image_size) {
    sl_jaudio_nas_rom_desc scratch;
    if (desc == nullptr || !(desc = SL_SIZED_READ(sl_jaudio_nas_rom_desc, desc, &scratch)) || image_size == nullptr ||
        desc->rom == nullptr || desc->data == nullptr || desc->bank_region >= desc->data_count ||
        (desc->banks == nullptr && desc->bank_count != 0) || desc->image == nullptr ||
        desc->image_capacity < desc->rom_size || desc->image_capacity - desc->rom_size < desc->max_growth)
        return SL_ERROR_INVALID_ARGUMENT;
    if (desc->error != nullptr && desc->error_size != 0)
        desc->error[0] = '\0';
    const sl_jaudio_nas_entry* data = desc->data;
    const uint32_t data_count = desc->data_count;
    const size_t size = desc->rom_size;

    uint64_t end = 0;
    for (uint32_t i = 0; i < data_count; i++)
        end = std::max<uint64_t>(end, uint64_t{data[i].addr} + data[i].size);
    if (end != size)
        return failed(desc, "the ROM is " + hex(size) + " bytes, and the data table's regions end at " + hex(end));
    const uint32_t region = data[desc->bank_region].addr;
    const uint32_t region_size = data[desc->bank_region].size;
    for (uint32_t i = 0; i < data_count; i++) {
        if (i != desc->bank_region && data[i].size != 0 && data[i].addr < uint64_t{region} + region_size &&
            uint64_t{data[i].addr} + data[i].size > region)
            return failed(desc, "data region " + std::to_string(i) + " overlaps the bank region");
    }

    // Each bank once, by its console address.
    std::string error;
    const Limits limits{desc->relocated_base, desc->persistent_room, desc->temporary_room};
    std::map<uint32_t, uint32_t> order;
    for (uint32_t i = 0; i < desc->bank_count; i++) {
        const sl_jaudio_nas_entry& entry = desc->banks[i];
        if (entry.size == 0)
            continue;
        if (entry.medium != SL_JAUDIO_NAS_MEDIUM_CART || uint64_t{entry.addr} + entry.size > region_size)
            return failed(desc, "bank " + std::to_string(i) + " is not in the bank region");
        order.emplace(entry.addr, i);
    }
    std::vector<uint8_t> host_banks;
    std::map<uint32_t, uint32_t> moved; // a console address's host address
    for (const auto& [addr, index] : order) {
        Bank bank(index, desc->banks[index], desc->rom + region + addr, limits, error);
        if (!bank.walk())
            return failed(desc, error);
        const uint32_t at = round_up(static_cast<uint32_t>(host_banks.size()), 32);
        host_banks.resize(at + bank.host_size());
        if (!bank.write(host_banks.data() + at))
            return failed(desc, error);
        moved[addr] = at;
    }
    const uint32_t host_size = round_up(static_cast<uint32_t>(host_banks.size()), 32);
    if (host_size < region_size || host_size - region_size > desc->max_growth)
        return failed(desc, "the banks are " + hex(host_size) + " bytes on the host and " + hex(region_size) +
                                " on the console, growing by more than " + hex(desc->max_growth) + " or shrinking");
    host_banks.resize(host_size);
    const uint32_t growth = host_size - region_size;

    // Nothing fails past here.
    for (uint32_t i = 0; i < desc->bank_count; i++) {
        sl_jaudio_nas_entry& entry = desc->banks[i];
        if (entry.size == 0)
            continue;
        const uint32_t at = moved[entry.addr];
        const auto next = moved.upper_bound(entry.addr);
        entry.size = (next != moved.end() ? next->second : host_size) - at;
        entry.addr = at;
    }
    for (uint32_t i = 0; i < data_count; i++) {
        sl_jaudio_nas_entry& entry = desc->data[i];
        if (i == desc->bank_region)
            entry.size = host_size;
        else if (entry.addr >= region + region_size)
            entry.addr += growth;
    }
    uint8_t* out = desc->image;
    std::memcpy(out, desc->rom, region);
    std::memcpy(out + region, host_banks.data(), host_size);
    std::memcpy(out + region + host_size, desc->rom + region + region_size, size - region - region_size);
    *image_size = size + growth;
    return SL_OK;
}
