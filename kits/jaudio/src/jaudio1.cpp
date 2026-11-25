// SPDX-License-Identifier: GPL-3.0-or-later
// JAudio1's bank and wave set laid out for the host (jaudio1.h). The console's file is read as the engine reads
// it, big-endian with 32-bit offsets, by Bank_Test's and Wave_Test's walk; the host's is written field by field.
#include <sonar/endian.h>
#include <sonar/base/sized.h>
#include <sonar/kit/jaudio/jaudio1.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

#if UINTPTR_MAX == UINT64_MAX
static_assert(sizeof(sl_jaudio_jaheap) == 0x48);
static_assert(offsetof(sl_jaudio_ibnk, bank) == 0x28);
static_assert(sizeof(sl_jaudio_ibnk) == 0x7B0);
static_assert(offsetof(sl_jaudio_ibnk_perc, pan) == 0x488);
static_assert(sizeof(sl_jaudio_ibnk_perc) == 0x608);
static_assert(offsetof(sl_jaudio_ibnk_perc_keymap, velocities) == 0x20);
static_assert(sizeof(sl_jaudio_ibnk_osc) == 0x20);
static_assert(offsetof(sl_jaudio_ibnk_inst, key_regions) == 0x48);
static_assert(offsetof(sl_jaudio_wsys_archive, waves) == 0x90);
static_assert(sizeof(sl_jaudio_wsys_wave) == 0x38);
static_assert(offsetof(sl_jaudio_wsys_scene, ids) == 0x28);
static_assert(sizeof(sl_jaudio_wsys_wave_id) == 0x60);
#endif
static_assert(sizeof(sl_jaudio_ibnk_vmap) == 0x10);
static_assert(sizeof(sl_jaudio_ibnk_sense) == 0x0C);
static_assert(sizeof(sl_jaudio_ibnk_rand) == 0x10);

constexpr uint32_t magic(const char (&text)[5]) {
    return uint32_t{uint8_t(text[0])} << 24 | uint32_t{uint8_t(text[1])} << 16 | uint32_t{uint8_t(text[2])} << 8 |
           uint8_t(text[3]);
}

// The console's sizes: a structure's fixed part, before the array its count gives.
constexpr uint32_t console_ibnk = 0x24 + 4 * SL_JAUDIO_IBNK_SLOTS, console_inst = 0x2C, console_inst_keymap = 0x08,
                   console_perc = 0x408, console_perc_keymap = 0x14, console_osc = 0x18, console_wsys = 0x18,
                   console_archive_bank = 0x08, console_archive = 0x74, console_wave = 0x2C, console_ctrl_group = 0x0C,
                   console_scene = 0x18, console_ctrl = 0x08, console_wave_id = 0x38, console_jaheap = 0x2C;

uint32_t round_up(uint32_t value, uint32_t to) { return (value + to - 1) & ~(to - 1); }

std::string hex(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "0x%llX", static_cast<unsigned long long>(value));
    return text;
}

std::string quoted(uint32_t value) {
    std::string text = "'";
    for (int shift = 24; shift >= 0; shift -= 8) {
        const char c = static_cast<char>(value >> shift);
        text += c >= 0x20 && c < 0x7F ? c : '?';
    }
    return text + "'";
}

enum class Kind : uint8_t {
    ibnk,
    inst,
    osc,
    vector,
    rand,
    sense,
    inst_keymap,
    vmap,
    perc,
    perc_keymap,
    wsys,
    archive_bank,
    archive,
    wave,
    ctrl_group,
    scene,
    ctrl,
    wave_id
};

const char* kind_name(Kind kind) {
    switch (kind) {
    case Kind::ibnk: return "bank";
    case Kind::inst: return "instrument";
    case Kind::osc: return "oscillator";
    case Kind::vector: return "vector";
    case Kind::rand: return "random effect";
    case Kind::sense: return "sensor";
    case Kind::inst_keymap: return "instrument keymap";
    case Kind::vmap: return "velocity region";
    case Kind::perc: return "percussion set";
    case Kind::perc_keymap: return "percussion keymap";
    case Kind::wsys: return "wave set";
    case Kind::archive_bank: return "archive table";
    case Kind::archive: return "wave archive";
    case Kind::wave: return "wave";
    case Kind::ctrl_group: return "control group";
    case Kind::scene: return "scene";
    case Kind::ctrl: return "control list";
    case Kind::wave_id: return "wave id";
    }
    return "?";
}

// The kind with its article, for errors.
std::string a_kind(Kind kind) {
    const std::string name = kind_name(kind);
    return (std::strchr("aeiou", name[0]) != nullptr ? "an " : "a ") + name;
}

struct Item {
    Kind kind;
    uint32_t console_size;
    uint32_t host_size;
    uint32_t count; // of the array after the fixed part
    uint32_t host_offset;
};

// Copies a host structure's fixed part, `size` bytes, to `d`.
template <typename T>
void put(uint8_t* d, const T& value, size_t size) {
    std::memcpy(d, &value, size);
}

template <typename T>
T zeroed() {
    T value;
    std::memset(&value, 0, sizeof value);
    return value;
}

// One file: the walk, the layout, then the host image.
class File {
  public:
    File(const uint8_t* data, size_t size, std::string& error) : b_(data), size_(size), error_(error) {}

    bool walk_ibnk() {
        if (!fits(0, console_ibnk, Kind::ibnk) || !is(0, "IBNK", Kind::ibnk) || !is(0x20, "BANK", Kind::ibnk))
            return false;
        add(0, Kind::ibnk, console_ibnk, sizeof(sl_jaudio_ibnk), 0);
        for (uint32_t i = 0; i < SL_JAUDIO_IBNK_SLOTS; i++) {
            relocate(0x24 + 4 * i);
            const uint32_t slot = be32(0x24 + 4 * i);
            if (slot == 0)
                continue;
            if (i >= SL_JAUDIO_IBNK_FIRST_VOICE && i < SL_JAUDIO_IBNK_FIRST_PERC)
                return fail(slot, "a voice in slot " + hex(i) + ", whose contents are unknown");
            if (!(i < SL_JAUDIO_IBNK_FIRST_VOICE ? inst(slot) : perc(slot)))
                return false;
        }
        return lay_out();
    }

    bool walk_wsys() {
        if (!fits(0, console_wsys, Kind::wsys) || !is(0, "WSYS", Kind::wsys))
            return false;
        add(0, Kind::wsys, console_wsys, sizeof(sl_jaudio_wsys), 0);
        relocate(0x10);
        relocate(0x14);
        return followed(0x10, Kind::archive_bank) && archive_bank(be32(0x10)) && followed(0x14, Kind::ctrl_group) &&
               ctrl_group(be32(0x14)) && lay_out();
    }

    uint32_t host_size() const { return host_size_; }

    // Writes the host image at `out`, host_size() bytes already zero.
    void write(uint8_t* out) const {
        for (const auto& [offset, item] : items_) {
            uint8_t* d = out + item.host_offset;
            const uint8_t* s = b_ + offset;
            switch (item.kind) {
            case Kind::ibnk: {
                auto ibnk = zeroed<sl_jaudio_ibnk>();
                ibnk.magic = be32(offset);
                ibnk.size = be32(offset + 4);
                ibnk.virtual_bank = be32(offset + 8);
                ibnk.unknown_0c = s32(offset + 0xC);
                ibnk.unknown_10 = be32(offset + 0x10);
                std::memcpy(ibnk.unknown_14, s + 0x14, sizeof ibnk.unknown_14);
                ibnk.bank.magic = be32(offset + 0x20);
                for (uint32_t i = 0; i < SL_JAUDIO_IBNK_SLOTS; i++)
                    ibnk.bank.slots[i] = map(offset + 0x24 + 4 * i);
                put(d, ibnk, sizeof ibnk);
                break;
            }
            case Kind::inst: {
                auto inst = zeroed<sl_jaudio_ibnk_inst>();
                inst.magic = be32(offset);
                inst.flag = be32(offset + 4);
                inst.freq_multiplier = f32(offset + 8);
                inst.gain_multiplier = f32(offset + 0xC);
                for (uint32_t i = 0; i < 2; i++) {
                    inst.oscillators[i] = map(offset + 0x10 + 4 * i);
                    inst.effects[i] = map(offset + 0x18 + 4 * i);
                    inst.sensors[i] = map(offset + 0x20 + 4 * i);
                }
                inst.key_region_count = s32(offset + 0x28);
                put(d, inst, offsetof(sl_jaudio_ibnk_inst, key_regions));
                pointers(d + offsetof(sl_jaudio_ibnk_inst, key_regions), offset + console_inst, item.count);
                break;
            }
            case Kind::osc: {
                auto osc = zeroed<sl_jaudio_ibnk_osc>();
                osc.mode = s[0];
                std::memcpy(osc.unknown_01, s + 1, sizeof osc.unknown_01);
                osc.rate = f32(offset + 4);
                osc.attack_vector = map(offset + 8);
                osc.release_vector = map(offset + 0xC);
                osc.width = f32(offset + 0x10);
                osc.vertex = f32(offset + 0x14);
                put(d, osc, sizeof osc);
                break;
            }
            case Kind::vector:
                for (uint32_t i = 0; i < item.console_size; i += 2) {
                    const uint16_t value = sl_load_be16(s + i);
                    std::memcpy(d + i, &value, 2);
                }
                break;
            case Kind::rand: {
                auto rand = zeroed<sl_jaudio_ibnk_rand>();
                rand.id = s[0];
                std::memcpy(rand.unknown_01, s + 1, sizeof rand.unknown_01);
                rand.value = f32(offset + 4);
                rand.range = f32(offset + 8);
                std::memcpy(rand.unknown_0c, s + 0xC, sizeof rand.unknown_0c);
                put(d, rand, sizeof rand);
                break;
            }
            case Kind::sense: {
                auto sense = zeroed<sl_jaudio_ibnk_sense>();
                sense.id = s[0];
                sense.type = s[1];
                sense.threshold = s[2];
                sense.unknown_03 = s[3];
                sense.min = f32(offset + 4);
                sense.max = f32(offset + 8);
                put(d, sense, sizeof sense);
                break;
            }
            case Kind::inst_keymap: {
                auto keymap = zeroed<sl_jaudio_ibnk_inst_keymap>();
                keymap.base_key = s[0];
                std::memcpy(keymap.unknown_01, s + 1, sizeof keymap.unknown_01);
                keymap.velocity_count = be32(offset + 4);
                put(d, keymap, offsetof(sl_jaudio_ibnk_inst_keymap, velocities));
                pointers(d + offsetof(sl_jaudio_ibnk_inst_keymap, velocities), offset + console_inst_keymap,
                         item.count);
                break;
            }
            case Kind::vmap: {
                auto vmap = zeroed<sl_jaudio_ibnk_vmap>();
                vmap.base_velocity = s[0];
                std::memcpy(vmap.unknown_01, s + 1, sizeof vmap.unknown_01);
                vmap.wave = be32(offset + 4);
                vmap.volume = f32(offset + 8);
                vmap.pitch = f32(offset + 0xC);
                put(d, vmap, sizeof vmap);
                break;
            }
            case Kind::perc: {
                auto perc = zeroed<sl_jaudio_ibnk_perc>();
                perc.magic = be32(offset);
                std::memcpy(perc.unknown_04, s + 4, sizeof perc.unknown_04);
                for (uint32_t i = 0; i < SL_JAUDIO_IBNK_PERC_KEYS; i++) {
                    perc.key_regions[i] = map(offset + 0x88 + 4 * i);
                    perc.pan[i] = static_cast<int8_t>(s[0x288 + i]);
                    perc.release[i] = sl_load_be16(s + 0x308 + 2 * i);
                }
                put(d, perc, sizeof perc);
                break;
            }
            case Kind::perc_keymap: {
                auto keymap = zeroed<sl_jaudio_ibnk_perc_keymap>();
                keymap.pitch = f32(offset);
                keymap.volume = f32(offset + 4);
                keymap.rand_08 = map(offset + 8);
                keymap.rand_0c = map(offset + 0xC);
                keymap.velocity_count = s32(offset + 0x10);
                put(d, keymap, offsetof(sl_jaudio_ibnk_perc_keymap, velocities));
                pointers(d + offsetof(sl_jaudio_ibnk_perc_keymap, velocities), offset + console_perc_keymap,
                         item.count);
                break;
            }
            case Kind::wsys: {
                auto wsys = zeroed<sl_jaudio_wsys>();
                wsys.magic = be32(offset);
                wsys.size = be32(offset + 4);
                wsys.global_id = s32(offset + 8);
                wsys.unknown_0c = s32(offset + 0xC);
                wsys.wave_archive_bank = map(offset + 0x10);
                wsys.ctrl_group = map(offset + 0x14);
                put(d, wsys, sizeof wsys);
                break;
            }
            case Kind::archive_bank: {
                auto bank = zeroed<sl_jaudio_wsys_archive_bank>();
                bank.magic = be32(offset);
                bank.count = s32(offset + 4);
                put(d, bank, offsetof(sl_jaudio_wsys_archive_bank, archives));
                pointers(d + offsetof(sl_jaudio_wsys_archive_bank, archives), offset + console_archive_bank,
                         item.count);
                break;
            }
            case Kind::archive: {
                auto archive = zeroed<sl_jaudio_wsys_archive>();
                std::memcpy(archive.file_path, s, sizeof archive.file_path);
                archive.heap = jaheap(offset + 0x40);
                archive.file_load_status = be32(offset + 0x6C);
                archive.wave_count = s32(offset + 0x70);
                put(d, archive, offsetof(sl_jaudio_wsys_archive, waves));
                pointers(d + offsetof(sl_jaudio_wsys_archive, waves), offset + console_archive, item.count);
                break;
            }
            case Kind::wave: {
                auto wave = zeroed<sl_jaudio_wsys_wave>();
                wave.unknown_00 = s[0];
                wave.comp_block_idx = s[1];
                wave.key = s[2];
                wave.unknown_03 = s[3];
                wave.rate = f32(offset + 4);
                wave.src_address = s32(offset + 8);
                wave.length = s32(offset + 0xC);
                wave.is_looping = s32(offset + 0x10);
                wave.loop_address = s32(offset + 0x14);
                wave.loop_start_position = s32(offset + 0x18);
                wave.unknown_1c = s32(offset + 0x1C);
                wave.loop_yn1 = static_cast<int16_t>(sl_load_be16(s + 0x20));
                wave.loop_yn2 = static_cast<int16_t>(sl_load_be16(s + 0x22));
                wave.file_load_status = be32(offset + 0x24);
                wave.unknown_28 = be32(offset + 0x28);
                put(d, wave, sizeof wave);
                break;
            }
            case Kind::ctrl_group: {
                auto group = zeroed<sl_jaudio_wsys_ctrl_group>();
                group.magic = be32(offset);
                group.scene = be32(offset + 4);
                group.count = s32(offset + 8);
                put(d, group, offsetof(sl_jaudio_wsys_ctrl_group, scenes));
                pointers(d + offsetof(sl_jaudio_wsys_ctrl_group, scenes), offset + console_ctrl_group, item.count);
                break;
            }
            case Kind::scene: {
                auto scene = zeroed<sl_jaudio_wsys_scene>();
                scene.magic = be32(offset);
                scene.unknown_04 = be32(offset + 4);
                scene.count = be32(offset + 8);
                scene.cdf = map(offset + 0xC);
                scene.cex = map(offset + 0x10);
                scene.cst = map(offset + 0x14);
                put(d, scene, offsetof(sl_jaudio_wsys_scene, ids));
                for (uint32_t i = 0; i < item.count; i++) {
                    const int32_t id = s32(offset + console_scene + 4 * i);
                    std::memcpy(d + offsetof(sl_jaudio_wsys_scene, ids) + 4 * i, &id, 4);
                }
                break;
            }
            case Kind::ctrl: {
                auto ctrl = zeroed<sl_jaudio_wsys_ctrl>();
                ctrl.magic = be32(offset);
                ctrl.count = s32(offset + 4);
                put(d, ctrl, offsetof(sl_jaudio_wsys_ctrl, wave_ids));
                pointers(d + offsetof(sl_jaudio_wsys_ctrl, wave_ids), offset + console_ctrl, item.count);
                break;
            }
            case Kind::wave_id: {
                auto id = zeroed<sl_jaudio_wsys_wave_id>();
                id.id = be32(offset);
                id.heap = jaheap(offset + 4);
                id.load_status = be32(offset + 0x30);
                id.data = be32(offset + 0x34);
                put(d, id, sizeof id);
                break;
            }
            }
        }
    }

  private:
    uint32_t be32(uint32_t offset) const { return sl_load_be32(b_ + offset); }
    int32_t s32(uint32_t offset) const { return static_cast<int32_t>(be32(offset)); }
    float f32(uint32_t offset) const { return sl_load_be_f32(b_ + offset); }

    bool fail(uint32_t offset, const std::string& what) {
        error_ = "at " + hex(offset) + ": " + what;
        return false;
    }

    bool fits(uint32_t offset, uint64_t console_size, Kind kind) {
        if (offset >= size_ || console_size > size_ - offset)
            return fail(offset, a_kind(kind) + " of " + hex(console_size) + " bytes, past the file's " + hex(size_));
        return true;
    }

    bool is(uint32_t offset, const char (&expected)[5], Kind kind) {
        if (be32(offset) != magic(expected))
            return fail(offset, a_kind(kind) + " with the magic " + quoted(be32(offset)) + ", not '" + expected + "'");
        return true;
    }

    // A pointer at `at` that the engine follows, so it may not be 0.
    bool followed(uint32_t at, Kind kind) {
        if (be32(at) == 0)
            return fail(at, "a pointer of 0 to " + a_kind(kind) + ", which the engine follows");
        return true;
    }

    // A count at `at`, read as the engine reads it: signed where it declares an int.
    bool count(uint32_t at, bool is_signed, Kind kind, uint32_t& out) {
        out = be32(at);
        if (is_signed && static_cast<int32_t>(out) < 0)
            return fail(at, a_kind(kind) + " with a count of " + std::to_string(static_cast<int32_t>(out)));
        return true;
    }

    // 1 for a new structure, 0 for one the walk has reached before, -1 for an error.
    int add(uint32_t offset, Kind kind, uint64_t console_size, uint64_t host_size, uint32_t n) {
        if (!fits(offset, console_size, kind))
            return -1;
        const auto found = items_.find(offset);
        if (found != items_.end()) {
            if (found->second.kind != kind)
                return fail(offset, a_kind(kind) + " where " + a_kind(found->second.kind) + " is"), -1;
            return 0;
        }
        items_.emplace(offset, Item{kind, static_cast<uint32_t>(console_size), static_cast<uint32_t>(host_size), n, 0});
        return 1;
    }

    // Marks the pointer at `at` as one the engine relocates.
    void relocate(uint32_t at) { relocated_.push_back(at); }

    // A structure with an array of `n` after a fixed part, as the walk adds it.
    int add_array(uint32_t offset, Kind kind, uint32_t console_fixed, size_t host_fixed, uint32_t n,
                  uint32_t element = 4, uint32_t host_element = sizeof(uintptr_t)) {
        return add(offset, kind, console_fixed + uint64_t{element} * n, host_fixed + uint64_t{host_element} * n, n);
    }

    bool inst(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_inst, Kind::inst) || !count(at + 0x28, true, Kind::inst, n))
            return false;
        const int added = add_array(at, Kind::inst, console_inst, offsetof(sl_jaudio_ibnk_inst, key_regions), n);
        if (added <= 0)
            return added == 0;
        for (uint32_t i = 0; i < 2; i++) {
            if (!osc(at + 0x10 + 4 * i) || !leaf(at + 0x18 + 4 * i, Kind::rand, 0x10) ||
                !leaf(at + 0x20 + 4 * i, Kind::sense, 0x0C))
                return false;
        }
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t at_keymap = at + console_inst + 4 * i;
            relocate(at_keymap);
            if (!followed(at_keymap, Kind::inst_keymap) || !inst_keymap(be32(at_keymap)))
                return false;
        }
        return true;
    }

    bool osc(uint32_t at) {
        relocate(at);
        const uint32_t p = be32(at);
        if (p == 0)
            return true;
        const int added = add(p, Kind::osc, console_osc, sizeof(sl_jaudio_ibnk_osc), 0);
        if (added <= 0)
            return added == 0;
        return vector(p + 8) && vector(p + 0xC);
    }

    // An oscillator's vector: int16 triples, to one whose first value is 0xD, 0xE or 0xF.
    bool vector(uint32_t at) {
        relocate(at);
        const uint32_t p = be32(at);
        if (p == 0)
            return true;
        uint32_t triples = 0;
        int16_t first = 0;
        do {
            if (uint64_t{p} + 6 * (triples + 1) > size_)
                return fail(p, "a vector with no end triple in the file");
            first = static_cast<int16_t>(sl_load_be16(b_ + p + 6 * triples));
            triples++;
        } while (first != 0xD && first != 0xE && first != 0xF);
        if (first == 0xD) {
            const uint32_t target = sl_load_be16(b_ + p + 6 * (triples - 1) + 4);
            if (target >= triples)
                return fail(p, "a vector of " + std::to_string(triples) + " triples whose 0xD goes to triple " +
                                   std::to_string(target));
        }
        return add(p, Kind::vector, 6 * triples, 6 * triples, 0) >= 0;
    }

    // A structure that holds no pointers, named by the pointer at `at`; 0 is empty. Its host size is the console's
    // unless given.
    bool leaf(uint32_t at, Kind kind, uint32_t console_size, size_t host_size = 0) {
        relocate(at);
        const uint32_t p = be32(at);
        return p == 0 || add(p, kind, console_size, host_size != 0 ? host_size : console_size, 0) >= 0;
    }

    bool velocities(uint32_t at, uint32_t n) {
        for (uint32_t i = 0; i < n; i++) {
            if (!leaf(at + 4 * i, Kind::vmap, sizeof(sl_jaudio_ibnk_vmap)))
                return false;
        }
        return true;
    }

    bool inst_keymap(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_inst_keymap, Kind::inst_keymap) || !count(at + 4, false, Kind::inst_keymap, n))
            return false;
        const int added =
            add_array(at, Kind::inst_keymap, console_inst_keymap, offsetof(sl_jaudio_ibnk_inst_keymap, velocities), n);
        return added == 0 || (added > 0 && velocities(at + console_inst_keymap, n));
    }

    bool perc(uint32_t at) {
        if (!fits(at, console_perc, Kind::perc) || !is(at, "PER2", Kind::perc))
            return false;
        const int added = add(at, Kind::perc, console_perc, sizeof(sl_jaudio_ibnk_perc), 0);
        if (added <= 0)
            return added == 0;
        for (uint32_t i = 0; i < SL_JAUDIO_IBNK_PERC_KEYS; i++) {
            const uint32_t at_keymap = at + 0x88 + 4 * i;
            relocate(at_keymap);
            if (be32(at_keymap) != 0 && !perc_keymap(be32(at_keymap)))
                return false;
        }
        return true;
    }

    bool perc_keymap(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_perc_keymap, Kind::perc_keymap) || !count(at + 0x10, true, Kind::perc_keymap, n))
            return false;
        const int added =
            add_array(at, Kind::perc_keymap, console_perc_keymap, offsetof(sl_jaudio_ibnk_perc_keymap, velocities), n);
        if (added <= 0)
            return added == 0;
        return leaf(at + 8, Kind::rand, 0x10) && leaf(at + 0xC, Kind::rand, 0x10) &&
               velocities(at + console_perc_keymap, n);
    }

    bool archive_bank(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_archive_bank, Kind::archive_bank) || !is(at, "WINF", Kind::archive_bank) ||
            !count(at + 4, true, Kind::archive_bank, n))
            return false;
        const int added =
            add_array(at, Kind::archive_bank, console_archive_bank, offsetof(sl_jaudio_wsys_archive_bank, archives), n);
        if (added <= 0)
            return added == 0;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t at_archive = at + console_archive_bank + 4 * i;
            relocate(at_archive);
            if (!followed(at_archive, Kind::archive) || !archive(be32(at_archive)))
                return false;
        }
        return true;
    }

    bool archive(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_archive, Kind::archive) || !count(at + 0x70, true, Kind::archive, n))
            return false;
        const int added = add_array(at, Kind::archive, console_archive, offsetof(sl_jaudio_wsys_archive, waves), n);
        if (added <= 0)
            return added == 0;
        for (uint32_t i = 0; i < n; i++) {
            if (!leaf(at + console_archive + 4 * i, Kind::wave, console_wave, sizeof(sl_jaudio_wsys_wave)))
                return false;
        }
        return true;
    }

    bool ctrl_group(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_ctrl_group, Kind::ctrl_group) || !is(at, "WBCT", Kind::ctrl_group) ||
            !count(at + 8, true, Kind::ctrl_group, n))
            return false;
        const int added =
            add_array(at, Kind::ctrl_group, console_ctrl_group, offsetof(sl_jaudio_wsys_ctrl_group, scenes), n);
        if (added <= 0)
            return added == 0;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t at_scene = at + console_ctrl_group + 4 * i;
            relocate(at_scene);
            if (!followed(at_scene, Kind::scene) || !scene(be32(at_scene)))
                return false;
        }
        return true;
    }

    bool scene(uint32_t at) {
        uint32_t n = 0;
        if (!fits(at, console_scene, Kind::scene) || !is(at, "SCNE", Kind::scene) ||
            !count(at + 8, false, Kind::scene, n))
            return false;
        const int added = add_array(at, Kind::scene, console_scene, offsetof(sl_jaudio_wsys_scene, ids), n, 4, 4);
        if (added <= 0)
            return added == 0;
        return ctrl(at + 0xC, "C-DF") && ctrl(at + 0x10, "C-EX") && ctrl(at + 0x14, "C-ST");
    }

    bool ctrl(uint32_t at, const char (&slot)[5]) {
        relocate(at);
        const uint32_t p = be32(at);
        if (p == 0)
            return true;
        uint32_t n = 0;
        if (!fits(p, console_ctrl, Kind::ctrl) || !is(p, slot, Kind::ctrl) || !count(p + 4, true, Kind::ctrl, n))
            return false;
        const int added = add_array(p, Kind::ctrl, console_ctrl, offsetof(sl_jaudio_wsys_ctrl, wave_ids), n);
        if (added <= 0)
            return added == 0;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t at_id = p + console_ctrl + 4 * i;
            relocate(at_id);
            if (!followed(at_id, Kind::wave_id) ||
                add(be32(at_id), Kind::wave_id, console_wave_id, sizeof(sl_jaudio_wsys_wave_id), 0) < 0)
                return false;
        }
        return true;
    }

    bool lay_out() {
        uint64_t console_end = 0, host_end = 0;
        Kind previous = Kind::ibnk;
        for (auto& [offset, item] : items_) {
            if (offset < console_end)
                return fail(offset, a_kind(item.kind) + " overlapping the " + kind_name(previous) + " before it");
            host_end = (host_end + 15) & ~uint64_t{15};
            if (host_end > UINT32_MAX)
                return fail(offset, a_kind(item.kind) + " past 4 GiB on the host");
            item.host_offset = static_cast<uint32_t>(host_end);
            console_end = offset + uint64_t{item.console_size};
            host_end += item.host_size;
            previous = item.kind;
        }
        if (host_end > UINT32_MAX - 31)
            return fail(0, "a file past 4 GiB on the host");
        host_size_ = round_up(static_cast<uint32_t>(host_end), 32);
        std::sort(relocated_.begin(), relocated_.end());
        return true;
    }

    // The host value of the pointer at `at`: its target's offset in the image if the engine relocates it, else
    // the console's value.
    uintptr_t map(uint32_t at) const {
        const uint32_t value = be32(at);
        if (value == 0 || !std::binary_search(relocated_.begin(), relocated_.end(), at))
            return value;
        return items_.at(value).host_offset;
    }

    // `n` relocated pointers from the console's `at`, to `d`.
    void pointers(uint8_t* d, uint32_t at, uint32_t n) const {
        for (uint32_t i = 0; i < n; i++) {
            const uintptr_t value = map(at + 4 * i);
            std::memcpy(d + sizeof value * i, &value, sizeof value);
        }
    }

    sl_jaudio_jaheap jaheap(uint32_t at) const {
        auto heap = zeroed<sl_jaudio_jaheap>();
        heap.is_root_heap = b_[at];
        heap.memory_type = b_[at + 1];
        heap.child_count = sl_load_be16(b_ + at + 2);
        heap.heap_id = be32(at + 4);
        heap.start_address = be32(at + 8);
        heap.used_size = be32(at + 0xC);
        heap.size = be32(at + 0x10);
        heap.first_child = be32(at + 0x14);
        heap.parent = be32(at + 0x18);
        heap.next_sibling = be32(at + 0x1C);
        heap.group_owner = be32(at + 0x20);
        heap.first_grouped_heap = be32(at + 0x24);
        heap.next_grouped_heap = be32(at + 0x28);
        static_assert(console_jaheap == 0x2C);
        return heap;
    }

    const uint8_t* b_;
    size_t size_;
    std::string& error_;
    uint32_t host_size_ = 0;
    std::map<uint32_t, Item> items_;
    std::vector<uint32_t> relocated_; // the console offsets of the pointers the engine relocates
};

sl_result failed(const sl_jaudio_file_desc* desc, const char* file, const std::string& error) {
    if (desc->error != nullptr && desc->error_size != 0) {
        const std::string text = std::string(file) + " " + error;
        const size_t length = std::min(text.size(), desc->error_size - 1);
        std::memcpy(desc->error, text.data(), length);
        desc->error[length] = '\0';
    }
    return SL_ERROR_IO;
}

sl_result layout(const sl_jaudio_file_desc* desc, size_t* image_size, bool bank) {
    if (desc == nullptr || image_size == nullptr || desc->data == nullptr || desc->size > UINT32_MAX)
        return SL_ERROR_INVALID_ARGUMENT;
    if (desc->error != nullptr && desc->error_size != 0)
        desc->error[0] = '\0';
    std::string error;
    File file(desc->data, desc->size, error);
    if (!(bank ? file.walk_ibnk() : file.walk_wsys()))
        return failed(desc, bank ? "bank" : "wave set", error);
    if (desc->image == nullptr) {
        *image_size = file.host_size();
        return SL_OK;
    }
    if (desc->image_capacity < file.host_size())
        return SL_ERROR_INVALID_ARGUMENT;
    std::memset(desc->image, 0, file.host_size());
    file.write(desc->image);
    *image_size = file.host_size();
    return SL_OK;
}

} // namespace

sl_result sl_jaudio_ibnk_layout(const sl_jaudio_file_desc* desc, size_t* image_size) {
    sl_jaudio_file_desc scratch;
    if (desc && !(desc = SL_SIZED_READ(sl_jaudio_file_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    return layout(desc, image_size, true);
}

sl_result sl_jaudio_wsys_layout(const sl_jaudio_file_desc* desc, size_t* image_size) {
    sl_jaudio_file_desc scratch;
    if (desc && !(desc = SL_SIZED_READ(sl_jaudio_file_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    return layout(desc, image_size, false);
}
