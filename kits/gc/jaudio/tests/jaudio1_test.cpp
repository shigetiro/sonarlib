// SPDX-License-Identifier: GPL-3.0-or-later
// JAudio1's bank and wave set laid out for the host: a synthetic bank with every kind of structure, structures
// named twice, empty slots and a looping vector, and a synthetic wave set with every kind of structure, a shared wave
// id and the -1 the engine never relocates; then each failure. The host image is read back by following its
// pointers, so the case holds for any pointer width.
#include <sonar/kit/jaudio/jaudio1.h>

#include "sl_test.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_jaudio_jaudio1_c(void);

namespace {

uint32_t bits_of(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

uint32_t fourcc(const char* text) {
    return uint32_t{uint8_t(text[0])} << 24 | uint32_t{uint8_t(text[1])} << 16 | uint32_t{uint8_t(text[2])} << 8 |
           uint8_t(text[3]);
}

// A console file being built.
struct Bytes {
    std::vector<uint8_t> b;
    explicit Bytes(size_t size) : b(size, 0) {}
    void be32(uint32_t at, uint32_t value) {
        for (uint32_t i = 0; i < 4; i++)
            b[at + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
    }
    void be16(uint32_t at, uint16_t value) {
        b[at] = static_cast<uint8_t>(value >> 8);
        b[at + 1] = static_cast<uint8_t>(value);
    }
    void f32(uint32_t at, float value) { be32(at, bits_of(value)); }
    void magic(uint32_t at, const char* text) { be32(at, fourcc(text)); }
    void triple(uint32_t at, uint16_t a, uint16_t b_, uint16_t c) {
        be16(at, a);
        be16(at + 2, b_);
        be16(at + 4, c);
    }
};

constexpr uint32_t bank_size = 0xA70, wave_size = 0x320;

// A bank: two instrument slots naming one instrument, and a percussion set.
struct Bank : Bytes {
    Bank() : Bytes(bank_size) {
        magic(0, "IBNK");
        be32(4, bank_size);
        be32(8, 7);
        be32(0xC, 0xFFFFFFFE);
        be32(0x10, 0x12345678);
        for (uint32_t i = 0x14; i < 0x20; i++)
            b[i] = static_cast<uint8_t>(0xA0 + i);
        magic(0x20, "BANK");
        slot(0, 0x400);
        slot(2, 0x400);
        slot(0xE4, 0x600);

        // The instrument: two oscillators, a random effect, the same sensor twice, two keymaps.
        magic(0x400, "INST");
        be32(0x404, 0x11);
        f32(0x408, 0.5f);
        f32(0x40C, 2.0f);
        be32(0x410, 0x480);
        be32(0x414, 0x4A0);
        be32(0x418, 0x4C0);
        be32(0x420, 0x4D0);
        be32(0x424, 0x4D0);
        be32(0x428, 2);
        be32(0x42C, 0x500);
        be32(0x430, 0x520);
        // Oscillators sharing an attack vector, which loops back to its second triple.
        b[0x480] = 1;
        b[0x481] = 2;
        b[0x482] = 3;
        b[0x483] = 4;
        f32(0x484, 1.5f);
        be32(0x488, 0x4E0);
        be32(0x48C, 0x4F4);
        f32(0x490, 0.25f);
        f32(0x494, 0.75f);
        be32(0x4A8, 0x4E0);
        triple(0x4E0, 0, 10, 0x7FFF);
        triple(0x4E6, 1, 20, 0x8001);
        triple(0x4EC, 0xD, 0, 1);
        triple(0x4F4, 0xF, 0, 0);
        b[0x4C0] = 5;
        b[0x4C1] = 0x51;
        f32(0x4C4, 0.1f);
        f32(0x4C8, 0.2f);
        b[0x4CC] = 0xCC;
        b[0x4CF] = 0xCF;
        b[0x4D0] = 1;
        b[0x4D1] = 2;
        b[0x4D2] = 3;
        b[0x4D3] = 4;
        f32(0x4D8, 1.0f);
        // Keymaps, the second sharing the first's first region.
        b[0x500] = 60;
        b[0x503] = 0x33;
        be32(0x504, 2);
        be32(0x508, 0x540);
        be32(0x50C, 0x550);
        b[0x520] = 127;
        be32(0x524, 1);
        be32(0x528, 0x540);
        vmap(0x540, 0x40, 0x00010002, 0.8f, 1.25f);
        b[0x541] = 0x41;
        vmap(0x550, 0x7F, 0x00010003, 1.0f, 1.0f);
        vmap(0x560, 0x7F, 0x00000001, 1.0f, 0.5f);

        // The percussion set: keys 23 and 24; key 24's second region is empty.
        magic(0x600, "PER2");
        for (uint32_t i = 4; i < 0x88; i++)
            b[0x600 + i] = static_cast<uint8_t>(i);
        be32(0x600 + 0x88 + 4 * 23, 0xA20);
        be32(0x600 + 0x88 + 4 * 24, 0xA40);
        b[0x600 + 0x288 + 23] = 0x40;
        b[0x600 + 0x288 + 24] = 0xFB;
        be16(0x600 + 0x308 + 2 * 23, 10);
        be16(0x600 + 0x308 + 2 * 24, 0x1234);
        f32(0xA20, 1.0f);
        f32(0xA24, 0.9f);
        be32(0xA28, 0x4C0);
        be32(0xA30, 1);
        be32(0xA34, 0x560);
        f32(0xA40, 1.0f);
        f32(0xA44, 0.95f);
        be32(0xA50, 2);
        be32(0xA54, 0x560);
    }
    void slot(uint32_t index, uint32_t at) { be32(0x24 + 4 * index, at); }
    void vmap(uint32_t at, uint8_t velocity, uint32_t wave, float volume, float pitch) {
        b[at] = velocity;
        be32(at + 4, wave);
        f32(at + 8, volume);
        f32(at + 0xC, pitch);
    }
};

// A wave set: one archive of two waves and an empty slot, and one scene whose two lists share a wave id.
struct WaveSet : Bytes {
    WaveSet() : Bytes(wave_size) {
        magic(0, "WSYS");
        be32(4, wave_size);
        be32(8, 3);
        be32(0x10, 0x200);
        be32(0x14, 0x300);
        wave(0x20, 0x3C, 32000.0f, 0, 0x48C6, 0x8158, 0x09EE, 0xF000, 0x80001234);
        wave(0x4C, 0x3D, 22050.0f, 0x48E0, 0x1DA3, 0x34B0, 0x0001, 0x0002, 0);
        std::memcpy(b.data() + 0x80, "test.aw", 7);
        heap(0xC0);
        be32(0xEC, 7);
        be32(0xF0, 3);
        be32(0xF4, 0x20);
        be32(0xF8, 0x4C);
        magic(0x200, "WINF");
        be32(0x204, 1);
        be32(0x208, 0x80);
        be32(0x210, 0x00030000);
        heap(0x214);
        be32(0x240, 2);
        be32(0x244, 0xFFFFFFFF);
        be32(0x250, 0x00030001);
        magic(0x2A0, "C-DF");
        be32(0x2A4, 2);
        be32(0x2A8, 0x210);
        be32(0x2AC, 0x250);
        magic(0x2B0, "C-EX");
        be32(0x2B4, 1);
        be32(0x2B8, 0x210);
        magic(0x2C0, "SCNE");
        be32(0x2C4, 1);
        be32(0x2C8, 2);
        be32(0x2CC, 0x2A0);
        be32(0x2D0, 0x2B0);
        be32(0x2D8, 7);
        be32(0x2DC, 0xFFFFFFF8);
        magic(0x300, "WBCT");
        be32(0x304, 0xFFFFFFFF);
        be32(0x308, 1);
        be32(0x30C, 0x2C0);
    }
    void wave(uint32_t at, uint8_t key, float rate, uint32_t src, uint32_t length, uint32_t loop_end, uint16_t yn1,
              uint16_t yn2, uint32_t status) {
        b[at] = 0xFF;
        b[at + 2] = key;
        f32(at + 4, rate);
        be32(at + 8, src);
        be32(at + 0xC, length);
        be32(at + 0x10, 0xFFFFFFFF);
        be32(at + 0x14, 0x17BB);
        be32(at + 0x18, 0x8131);
        be32(at + 0x1C, loop_end);
        be16(at + 0x20, yn1);
        be16(at + 0x22, yn2);
        be32(at + 0x24, status);
        be32(at + 0x28, 0x88);
    }
    void heap(uint32_t at) {
        b[at] = 1;
        be16(at + 2, 2);
        be32(at + 4, 3);
        be32(at + 8, 0x80000000);
        be32(at + 0xC, 5);
        be32(at + 0x10, 6);
        for (uint32_t i = 0x14; i < 0x2C; i += 4)
            be32(at + i, 0xFFFFFF00 + i);
    }
};

struct Layout {
    std::vector<uint8_t> image = std::vector<uint8_t>(0x4000, 0xEE);
    size_t image_size = 0;
    char error[256] = {};
    sl_jaudio_file_desc desc = {};

    explicit Layout(const Bytes& file) {
        desc.data = file.b.data();
        desc.size = file.b.size();
        desc.image = image.data();
        desc.image_capacity = image.size();
        desc.error = error;
        desc.error_size = sizeof error;
    }
    sl_result bank() { return sl_jaudio_ibnk_layout(&desc, &image_size); }
    sl_result wave_set() { return sl_jaudio_wsys_layout(&desc, &image_size); }
};

template <typename T>
T read(const uint8_t* image, uintptr_t offset) {
    T value;
    std::memcpy(&value, image + offset, sizeof value);
    return value;
}

uintptr_t at(const uint8_t* image, uintptr_t array, uint32_t index) {
    return read<uintptr_t>(image, array + sizeof(uintptr_t) * index);
}

bool aligned(uintptr_t offset) { return offset != 0 && offset % 16 == 0; }

// A file with one change, which fails with `what` in the error and leaves the image as it was.
template <typename File, typename Change>
void check_fails(bool bank, Change change, const char* what) {
    File file;
    change(file);
    Layout layout(file);
    layout.image_size = 77;
    CHECK_EQ(bank ? layout.bank() : layout.wave_set(), SL_ERROR_IO);
    CHECK(std::string(layout.error).find(what) != std::string::npos);
    if (std::string(layout.error).find(what) == std::string::npos)
        std::printf("    error: %s (wanted %s)\n", layout.error, what);
    CHECK_EQ(layout.image_size, size_t{77});
    CHECK_EQ(layout.image[0], 0xEE);
}

} // namespace

TEST_CASE("jaudio1 bank: laid out for the host, its pointers to the host's structures") {
    Bank file;
    Layout layout(file);
    REQUIRE_EQ(layout.bank(), SL_OK);
    REQUIRE_EQ(layout.image_size % 32, size_t{0});
    const uint8_t* b = layout.image.data();

    const auto ibnk = read<sl_jaudio_ibnk>(b, 0);
    CHECK_EQ(ibnk.magic, fourcc("IBNK"));
    CHECK_EQ(ibnk.size, bank_size);
    CHECK_EQ(ibnk.virtual_bank, 7u);
    CHECK_EQ(ibnk.unknown_0c, -2);
    CHECK_EQ(ibnk.unknown_10, uintptr_t{0x12345678});
    for (uint32_t i = 0; i < sizeof ibnk.unknown_14; i++)
        CHECK_EQ(uint32_t{ibnk.unknown_14[i]}, 0xB4 + i);
    CHECK_EQ(ibnk.bank.magic, fourcc("BANK"));
    for (uint32_t i = 0; i < SL_JAUDIO_IBNK_SLOTS; i++) {
        if (i != 0 && i != 2 && i != 0xE4)
            CHECK_EQ(ibnk.bank.slots[i], uintptr_t{0});
    }
    // The instrument, laid out once for both slots.
    CHECK_EQ(ibnk.bank.slots[0], ibnk.bank.slots[2]);
    CHECK(aligned(ibnk.bank.slots[0]) && ibnk.bank.slots[0] >= sizeof ibnk);
    const uintptr_t inst_at = ibnk.bank.slots[0];
    const auto inst = read<sl_jaudio_ibnk_inst>(b, inst_at);
    CHECK_EQ(inst.magic, fourcc("INST"));
    CHECK_EQ(inst.flag, 0x11u);
    CHECK_EQ(inst.freq_multiplier, 0.5f);
    CHECK_EQ(inst.gain_multiplier, 2.0f);
    CHECK_EQ(inst.effects[1], uintptr_t{0});
    CHECK_EQ(inst.sensors[0], inst.sensors[1]);
    CHECK_EQ(inst.key_region_count, 2);

    // Its oscillators, which share the attack vector.
    const auto osc0 = read<sl_jaudio_ibnk_osc>(b, inst.oscillators[0]);
    CHECK(osc0.mode == 1 && osc0.unknown_01[0] == 2 && osc0.unknown_01[1] == 3 && osc0.unknown_01[2] == 4);
    CHECK(osc0.rate == 1.5f && osc0.width == 0.25f && osc0.vertex == 0.75f);
    const auto osc1 = read<sl_jaudio_ibnk_osc>(b, inst.oscillators[1]);
    CHECK_EQ(osc1.attack_vector, osc0.attack_vector);
    CHECK_EQ(osc1.release_vector, uintptr_t{0});
    CHECK(inst_at < inst.oscillators[0] && inst.oscillators[0] < inst.oscillators[1]);
    const int16_t attack[9] = {0, 10, 0x7FFF, 1, 20, -0x7FFF, 0xD, 0, 1};
    for (uint32_t i = 0; i < 9; i++)
        CHECK_EQ(read<int16_t>(b, osc0.attack_vector + 2 * i), attack[i]);
    CHECK_EQ(read<int16_t>(b, osc0.release_vector), int16_t{0xF});
    CHECK(aligned(osc0.attack_vector) && osc0.release_vector >= osc0.attack_vector + 18);

    const auto rand = read<sl_jaudio_ibnk_rand>(b, inst.effects[0]);
    CHECK(rand.id == 5 && rand.unknown_01[0] == 0x51 && rand.value == 0.1f && rand.range == 0.2f);
    CHECK(rand.unknown_0c[0] == 0xCC && rand.unknown_0c[3] == 0xCF);
    const auto sense = read<sl_jaudio_ibnk_sense>(b, inst.sensors[0]);
    CHECK(sense.id == 1 && sense.type == 2 && sense.threshold == 3 && sense.unknown_03 == 4);
    CHECK(sense.min == 0.0f && sense.max == 1.0f);

    // Its keymaps, the second sharing the first's first region.
    const uintptr_t key0_at = at(b, inst_at + offsetof(sl_jaudio_ibnk_inst, key_regions), 0);
    const uintptr_t key1_at = at(b, inst_at + offsetof(sl_jaudio_ibnk_inst, key_regions), 1);
    const auto key0 = read<sl_jaudio_ibnk_inst_keymap>(b, key0_at);
    CHECK(key0.base_key == 60 && key0.unknown_01[2] == 0x33 && key0.velocity_count == 2);
    const auto key1 = read<sl_jaudio_ibnk_inst_keymap>(b, key1_at);
    CHECK(key1.base_key == 127 && key1.velocity_count == 1);
    const uintptr_t vmap0_at = at(b, key0_at + offsetof(sl_jaudio_ibnk_inst_keymap, velocities), 0);
    CHECK_EQ(at(b, key1_at + offsetof(sl_jaudio_ibnk_inst_keymap, velocities), 0), vmap0_at);
    const auto vmap0 = read<sl_jaudio_ibnk_vmap>(b, vmap0_at);
    CHECK(vmap0.base_velocity == 0x40 && vmap0.unknown_01[0] == 0x41 && vmap0.wave == 0x00010002);
    CHECK(vmap0.volume == 0.8f && vmap0.pitch == 1.25f);
    const auto vmap1 =
        read<sl_jaudio_ibnk_vmap>(b, at(b, key0_at + offsetof(sl_jaudio_ibnk_inst_keymap, velocities), 1));
    CHECK(vmap1.base_velocity == 0x7F && vmap1.wave == 0x00010003);

    // The percussion set: its unknown bytes, its keys, pans and releases.
    const uintptr_t perc_at = ibnk.bank.slots[0xE4];
    CHECK(aligned(perc_at) && perc_at > vmap0_at);
    const auto perc = read<sl_jaudio_ibnk_perc>(b, perc_at);
    CHECK_EQ(perc.magic, fourcc("PER2"));
    for (uint32_t i = 0; i < sizeof perc.unknown_04; i++)
        CHECK_EQ(uint32_t{perc.unknown_04[i]}, 4 + i);
    for (uint32_t i = 0; i < SL_JAUDIO_IBNK_PERC_KEYS; i++) {
        if (i != 23 && i != 24)
            CHECK(perc.key_regions[i] == 0 && perc.pan[i] == 0 && perc.release[i] == 0);
    }
    CHECK(perc.pan[23] == 0x40 && perc.pan[24] == -5 && perc.release[23] == 10 && perc.release[24] == 0x1234);
    const auto pk23 = read<sl_jaudio_ibnk_perc_keymap>(b, perc.key_regions[23]);
    CHECK(pk23.pitch == 1.0f && pk23.volume == 0.9f && pk23.velocity_count == 1);
    CHECK_EQ(pk23.rand_08, inst.effects[0]);
    CHECK_EQ(pk23.rand_0c, uintptr_t{0});
    const auto pk24 = read<sl_jaudio_ibnk_perc_keymap>(b, perc.key_regions[24]);
    CHECK(pk24.volume == 0.95f && pk24.velocity_count == 2);
    const uintptr_t vmap23 = at(b, perc.key_regions[23] + offsetof(sl_jaudio_ibnk_perc_keymap, velocities), 0);
    CHECK_EQ(at(b, perc.key_regions[24] + offsetof(sl_jaudio_ibnk_perc_keymap, velocities), 0), vmap23);
    CHECK_EQ(at(b, perc.key_regions[24] + offsetof(sl_jaudio_ibnk_perc_keymap, velocities), 1), uintptr_t{0});
    CHECK_EQ(read<sl_jaudio_ibnk_vmap>(b, vmap23).wave, 1u);
    CHECK(perc.key_regions[23] < perc.key_regions[24] && perc.key_regions[24] < layout.image_size);

    // With no image, the size only; the same bank lays out the same image.
    Layout sized(file);
    sized.desc.image = nullptr;
    REQUIRE_EQ(sized.bank(), SL_OK);
    CHECK_EQ(sized.image_size, layout.image_size);
    Layout again(file);
    REQUIRE_EQ(again.bank(), SL_OK);
    CHECK(std::memcmp(again.image.data(), layout.image.data(), layout.image_size) == 0);
    CHECK_EQ(sl_test_jaudio_jaudio1_c(), 0);
}

TEST_CASE("jaudio1 wave set: laid out for the host, the pointers it never relocates kept") {
    WaveSet file;
    Layout layout(file);
    REQUIRE_EQ(layout.wave_set(), SL_OK);
    REQUIRE_EQ(layout.image_size % 32, size_t{0});
    const uint8_t* b = layout.image.data();

    const auto wsys = read<sl_jaudio_wsys>(b, 0);
    CHECK(wsys.magic == fourcc("WSYS") && wsys.size == wave_size && wsys.global_id == 3 && wsys.unknown_0c == 0);
    const auto bank = read<sl_jaudio_wsys_archive_bank>(b, wsys.wave_archive_bank);
    CHECK(bank.magic == fourcc("WINF") && bank.count == 1);
    const uintptr_t archive_at = at(b, wsys.wave_archive_bank + offsetof(sl_jaudio_wsys_archive_bank, archives), 0);
    CHECK(aligned(archive_at) && archive_at < wsys.wave_archive_bank);
    const auto archive = read<sl_jaudio_wsys_archive>(b, archive_at);
    CHECK(std::string(archive.file_path) == "test.aw");
    CHECK(archive.heap.is_root_heap == 1 && archive.heap.child_count == 2 && archive.heap.heap_id == 3);
    CHECK(archive.heap.start_address == uintptr_t{0x80000000} && archive.heap.used_size == 5);
    CHECK(archive.heap.size == 6 && archive.heap.first_child == uintptr_t{0xFFFFFF14});
    CHECK_EQ(archive.heap.next_grouped_heap, uintptr_t{0xFFFFFF28});
    CHECK(archive.file_load_status == 7 && archive.wave_count == 3);

    // The waves, before the archive as on the console; the third slot is empty.
    const uintptr_t waves = archive_at + offsetof(sl_jaudio_wsys_archive, waves);
    CHECK_EQ(at(b, waves, 2), uintptr_t{0});
    CHECK(aligned(at(b, waves, 0)) && at(b, waves, 0) < at(b, waves, 1) && at(b, waves, 1) < archive_at);
    const auto wave0 = read<sl_jaudio_wsys_wave>(b, at(b, waves, 0));
    CHECK(wave0.unknown_00 == 0xFF && wave0.comp_block_idx == 0 && wave0.key == 0x3C && wave0.rate == 32000.0f);
    CHECK(wave0.src_address == 0 && wave0.length == 0x48C6 && wave0.is_looping == -1);
    CHECK(wave0.loop_address == 0x17BB && wave0.loop_start_position == 0x8131 && wave0.unknown_1c == 0x8158);
    CHECK(wave0.loop_yn1 == 0x09EE && wave0.loop_yn2 == -0x1000);
    CHECK(wave0.file_load_status == uintptr_t{0x80001234} && wave0.unknown_28 == 0x88);
    const auto wave1 = read<sl_jaudio_wsys_wave>(b, at(b, waves, 1));
    CHECK(wave1.key == 0x3D && wave1.rate == 22050.0f && wave1.src_address == 0x48E0 && wave1.length == 0x1DA3);
    CHECK(wave1.file_load_status == 0 && wave1.loop_yn2 == 2);

    // The control group, its scene and lists, which share a wave id.
    const auto group = read<sl_jaudio_wsys_ctrl_group>(b, wsys.ctrl_group);
    CHECK(group.magic == fourcc("WBCT") && group.scene == 0xFFFFFFFF && group.count == 1);
    const uintptr_t scene_at = at(b, wsys.ctrl_group + offsetof(sl_jaudio_wsys_ctrl_group, scenes), 0);
    const auto scene = read<sl_jaudio_wsys_scene>(b, scene_at);
    CHECK(scene.magic == fourcc("SCNE") && scene.unknown_04 == 1 && scene.count == 2 && scene.cst == 0);
    CHECK(read<int32_t>(b, scene_at + offsetof(sl_jaudio_wsys_scene, ids)) == 7);
    CHECK(read<int32_t>(b, scene_at + offsetof(sl_jaudio_wsys_scene, ids) + 4) == -8);
    const auto cdf = read<sl_jaudio_wsys_ctrl>(b, scene.cdf);
    const auto cex = read<sl_jaudio_wsys_ctrl>(b, scene.cex);
    CHECK(cdf.magic == fourcc("C-DF") && cdf.count == 2 && cex.magic == fourcc("C-EX") && cex.count == 1);
    const uintptr_t id0_at = at(b, scene.cdf + offsetof(sl_jaudio_wsys_ctrl, wave_ids), 0);
    CHECK_EQ(at(b, scene.cex + offsetof(sl_jaudio_wsys_ctrl, wave_ids), 0), id0_at);
    const auto id0 = read<sl_jaudio_wsys_wave_id>(b, id0_at);
    CHECK(id0.id == 0x00030000 && id0.load_status == 2 && id0.heap.start_address == uintptr_t{0x80000000});
    CHECK_EQ(id0.data, uintptr_t{0xFFFFFFFF});
    const auto id1 = read<sl_jaudio_wsys_wave_id>(b, at(b, scene.cdf + offsetof(sl_jaudio_wsys_ctrl, wave_ids), 1));
    CHECK(id1.id == 0x00030001 && id1.data == 0);
    CHECK(archive_at < wsys.wave_archive_bank && wsys.wave_archive_bank < id0_at && id0_at < scene.cdf &&
          scene.cdf < scene.cex && scene.cex < scene_at && scene_at < wsys.ctrl_group);
}

TEST_CASE("jaudio1: each failure leaves the image as it was") {
    const bool bank = true, wave_set = false;
    check_fails<Bank>(bank, [](Bank& f) { f.magic(0, "IBNX"); }, "not 'IBNK'");
    check_fails<Bank>(bank, [](Bank& f) { f.magic(0x20, "BANX"); }, "not 'BANK'");
    check_fails<Bank>(bank, [](Bank& f) { f.slot(0x80, 0x400); }, "a voice in slot 0x80");
    check_fails<Bank>(bank, [](Bank& f) { f.magic(0x600, "PERC"); }, "'PERC', not 'PER2'");
    check_fails<Bank>(bank, [](Bank& f) { f.be32(0x430, 0); }, "a pointer of 0 to an instrument keymap");
    check_fails<Bank>(bank, [](Bank& f) { f.slot(1, 0xA50); }, "past the file's 0xA70");
    check_fails<Bank>(bank, [](Bank& f) { f.be32(0x420, 0x4C4); }, "a sensor overlapping the random effect");
    check_fails<Bank>(bank, [](Bank& f) { f.be32(0x41C, 0x480); }, "a random effect where an oscillator is");
    check_fails<Bank>(
        bank,
        [](Bank& f) {
            f.be32(0x48C, 0xA60);
            f.triple(0xA60, 1, 0, 0);
            f.triple(0xA66, 1, 0, 0);
        },
        "a vector with no end triple");
    check_fails<Bank>(bank, [](Bank& f) { f.triple(0x4EC, 0xD, 0, 3); }, "whose 0xD goes to triple 3");
    check_fails<Bank>(bank, [](Bank& f) { f.be32(0x428, 0xFFFFFFFF); }, "a count of -1");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.magic(0, "WSYX"); }, "not 'WSYS'");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.magic(0x200, "WINX"); }, "not 'WINF'");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.magic(0x300, "WBCX"); }, "not 'WBCT'");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.magic(0x2C0, "SCNX"); }, "not 'SCNE'");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0x2D0, 0x2A0); }, "'C-DF', not 'C-EX'");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0x14, 0); }, "a pointer of 0 to a control group");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0x208, 0); }, "a pointer of 0 to a wave archive");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0x2AC, 0); }, "a pointer of 0 to a wave id");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0xFC, 0x80); }, "a wave where a wave archive is");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0x2B8, 0x310); }, "past the file's 0x320");
    check_fails<WaveSet>(wave_set, [](WaveSet& f) { f.be32(0x204, 0xFFFFFFFE); }, "a count of -2");

    // And bad arguments.
    Bank file;
    Layout layout(file);
    size_t size = 0;
    CHECK_EQ(sl_jaudio_ibnk_layout(nullptr, &size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jaudio_wsys_layout(&layout.desc, nullptr), SL_ERROR_INVALID_ARGUMENT);
    layout.desc.image_capacity = 0x100;
    CHECK_EQ(layout.bank(), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(layout.image[0], 0xEE);
}
