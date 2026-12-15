// SPDX-License-Identifier: GPL-3.0-or-later
// A Nas_* audio ROM laid out for the host: two synthetic banks with every kind of structure, structures named
// twice, loops with and without their state, empty slots, a bank named twice and an entry of size 0; then each
// failure. The host bank is read back by following its pointers, so the case holds for any pointer width.
#include <sonar/kit/jaudio/nas_rom.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_jaudio_nas_rom_c(void);

namespace {

constexpr uint32_t seq_size = 0x40, region = 0x40, bank_a = 0x000, bank_a_size = 0x170, bank_b = 0x170,
                   bank_b_size = 0x50, region_size = bank_b + bank_b_size, waves = region + region_size,
                   waves_size = 0x20, rom_size = waves + waves_size;

uint32_t bits_of(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// The console's ROM, and the tables a game would compile in.
struct Rom {
    std::vector<uint8_t> b = std::vector<uint8_t>(rom_size, 0);
    sl_jaudio_nas_entry data[3] = {};
    sl_jaudio_nas_entry banks[4] = {};

    void be32(uint32_t at, uint32_t value) {
        for (uint32_t i = 0; i < 4; i++)
            b[at + i] = static_cast<uint8_t>(value >> (24 - 8 * i));
    }
    void be16(uint32_t at, uint16_t value) {
        b[at] = static_cast<uint8_t>(value >> 8);
        b[at + 1] = static_cast<uint8_t>(value);
    }
    void a32(uint32_t at, uint32_t value) { be32(region + bank_a + at, value); }
    void b32(uint32_t at, uint32_t value) { be32(region + bank_b + at, value); }
    void tuned(uint32_t at, uint32_t wave, float tuning) {
        a32(at, wave);
        a32(at + 4, bits_of(tuning));
    }

    Rom() {
        for (uint32_t i = 0; i < seq_size; i++)
            b[i] = static_cast<uint8_t>(0x11 + i);
        for (uint32_t i = 0; i < waves_size; i++)
            b[waves + i] = static_cast<uint8_t>(0x80 + i);

        // Bank A: three instruments (the second empty), two drums (the second empty), two sound effects (the
        // second empty).
        a32(0x00, 0x20);
        a32(0x04, 0x30);
        a32(0x08, 0x40);
        a32(0x0C, 0);
        a32(0x10, 0x60);
        a32(0x20, 0x80);
        a32(0x24, 0);
        tuned(0x30, 0xA0, 1.0f);
        tuned(0x38, 0, 0.0f);
        // An instrument with all three samples.
        b[region + 0x40] = 0;
        b[region + 0x41] = 0x10;
        b[region + 0x42] = 0x60;
        b[region + 0x43] = 3;
        a32(0x44, 0xF0);
        tuned(0x48, 0xA0, 0.5f);
        tuned(0x50, 0xB0, 1.0f);
        tuned(0x58, 0xC0, 2.0f);
        // One with only its normal sample: the others' wave tables are never relocated.
        b[region + 0x61] = 0;
        b[region + 0x62] = 0x7F;
        a32(0x64, 0xF0);
        tuned(0x68, 0xDEAD, 9.0f);
        tuned(0x70, 0xA0, 1.5f);
        tuned(0x78, 0xBEEF, 3.0f);
        // A drum.
        b[region + 0x80] = 1;
        b[region + 0x81] = 0x40;
        tuned(0x84, 0xB0, 1.25f);
        a32(0x8C, 0xF0);
        // A wave table of no size, whose loop and book are never read; one with a loop of no state; one with
        // state, sharing the book.
        a32(0xA0, (1u << 28) | (2u << 26));
        a32(0xA4, 0x100);
        a32(0xA8, 0xDEAD);
        a32(0xAC, 0xBEEF);
        a32(0xB0, (1u << 31) | (1u << 25) | 0x120);
        a32(0xB4, 0x200);
        a32(0xB8, 0x100);
        a32(0xBC, 0x140);
        a32(0xC0, 0x40);
        a32(0xC4, 0x300);
        a32(0xC8, 0x110);
        a32(0xCC, 0x140);
        // An envelope that goes on past SPECIAL4 and ends at HANG.
        be16(region + 0xF0, 100);
        be16(region + 0xF2, 0x7FFF);
        be16(region + 0xF4, 0xFFFC);
        be16(region + 0xF6, 0x1234);
        be16(region + 0xF8, 0xFFFF);
        be16(region + 0xFA, 0);
        // The loops, and a book of order 2 with one predictor.
        a32(0x100, 1);
        a32(0x104, 2);
        a32(0x108, 0);
        a32(0x10C, 3);
        a32(0x110, 4);
        a32(0x114, 5);
        a32(0x118, 2);
        a32(0x11C, 6);
        for (uint32_t i = 0; i < 16; i++)
            be16(region + 0x120 + 2 * i, static_cast<uint16_t>(0xF000 + i));
        a32(0x140, 2);
        a32(0x144, 1);
        for (uint32_t i = 0; i < 16; i++)
            be16(region + 0x148 + 2 * i, static_cast<uint16_t>(0x0100 * i + 7));

        // Bank B: one instrument, no drums or sound effects.
        b32(0x08, 0x10);
        b[region + bank_b + 0x12] = 0x7F;
        b32(0x14, 0x30);
        b32(0x20, 0x40);
        b32(0x24, bits_of(1.0f));
        b32(0x40, 0);

        data[0] = {0, seq_size, 0, 0, 0, 0, 0, 0};
        data[1] = {region, region_size, 0, 0, 0, 0, 0, 0};
        data[2] = {waves, waves_size, 0, 0, 0, 0, 0, 0};
        banks[0] = {bank_a, bank_a_size, SL_JAUDIO_NAS_MEDIUM_CART, SL_JAUDIO_NAS_CACHE_PERSISTENT, 3, 2, 2, 0};
        banks[1] = {bank_b, bank_b_size, SL_JAUDIO_NAS_MEDIUM_CART, SL_JAUDIO_NAS_CACHE_TEMPORARY, 1, 0, 0, 0};
        banks[2] = {1, 0, SL_JAUDIO_NAS_MEDIUM_CART, SL_JAUDIO_NAS_CACHE_TEMPORARY, 0, 0, 0, 0};
        banks[3] = banks[0];
    }
};

struct Layout {
    Rom& rom;
    std::vector<uint8_t> image;
    char error[256] = {};
    size_t image_size = 0;
    sl_jaudio_nas_rom_desc desc{};

    explicit Layout(Rom& r) : rom(r), image(rom_size + 0x1000, 0xCD) {
        desc.rom = rom.b.data();
        desc.rom_size = rom.b.size();
        desc.data = rom.data;
        desc.data_count = 3;
        desc.bank_region = 1;
        desc.banks = rom.banks;
        desc.bank_count = 4;
        desc.relocated_base = 0x10000;
        desc.persistent_room = 0x6000;
        desc.temporary_room = 0x1A00;
        desc.max_growth = 0x1000;
        desc.image = image.data();
        desc.image_capacity = image.size();
        desc.error = error;
        desc.error_size = sizeof error;
    }
    sl_result run() { return sl_jaudio_nas_rom_layout(&desc, &image_size); }
};

template <typename T>
T read(const uint8_t* bank, uintptr_t offset) {
    T value;
    std::memcpy(&value, bank + offset, sizeof value);
    return value;
}

// Rom's layout with one change, which fails with `what` in the error and leaves the tables as they were.
template <typename Change>
void check_fails(Change change, const char* what) {
    Rom rom;
    Layout layout(rom);
    change(rom, layout.desc);
    sl_jaudio_nas_entry data[3], banks[4];
    std::memcpy(data, rom.data, sizeof data);
    std::memcpy(banks, rom.banks, sizeof banks);
    layout.image_size = 77;
    CHECK_EQ(layout.run(), SL_ERROR_IO);
    CHECK(std::string(layout.error).find(what) != std::string::npos);
    if (std::string(layout.error).find(what) == std::string::npos)
        std::printf("    error: %s (wanted %s)\n", layout.error, what);
    CHECK(std::memcmp(data, rom.data, sizeof data) == 0);
    CHECK(std::memcmp(banks, rom.banks, sizeof banks) == 0);
    CHECK_EQ(layout.image_size, size_t{77});
}

} // namespace

TEST_CASE("jaudio nas rom: banks laid out for the host, their pointers to the host's structures") {
    Rom rom;
    Layout layout(rom);
    REQUIRE_EQ(layout.run(), SL_OK);
    CHECK_EQ(layout.error[0], '\0');

    // The regions: the sequences and waves as they were, the waves moved by what the banks grew.
    const uint32_t host_region = rom.data[1].size;
    const uint32_t growth = host_region - region_size;
    CHECK_EQ(rom.data[0].addr, 0u);
    CHECK_EQ(rom.data[0].size, seq_size);
    CHECK_EQ(rom.data[1].addr, region);
    CHECK_EQ(host_region % 32, 0u);
    CHECK_EQ(rom.data[2].addr, waves + growth);
    CHECK_EQ(rom.data[2].size, waves_size);
    CHECK_EQ(layout.image_size, size_t{rom_size + growth});
    CHECK(std::memcmp(layout.image.data(), rom.b.data(), seq_size) == 0);
    CHECK(std::memcmp(layout.image.data() + rom.data[2].addr, rom.b.data() + waves, waves_size) == 0);

    // The banks: A then B, A's size to B's start, B's to the region's end; the entry naming A again the same, and
    // the entry of size 0 as it was.
    CHECK_EQ(rom.banks[0].addr, 0u);
    CHECK_EQ(rom.banks[1].addr, rom.banks[0].size);
    CHECK_EQ(rom.banks[1].addr % 32, 0u);
    CHECK_EQ(rom.banks[1].addr + rom.banks[1].size, host_region);
    CHECK_EQ(rom.banks[2].addr, 1u);
    CHECK_EQ(rom.banks[2].size, 0u);
    CHECK_EQ(rom.banks[3].addr, rom.banks[0].addr);
    CHECK_EQ(rom.banks[3].size, rom.banks[0].size);

    const uint8_t* a = layout.image.data() + region + rom.banks[0].addr;
    const auto aligned = [](uintptr_t offset) { return offset != 0 && offset % 16 == 0; };

    // A's head and lists.
    const uintptr_t drum_list = read<uintptr_t>(a, 0), effects = read<uintptr_t>(a, sizeof(uintptr_t));
    const uintptr_t inst0 = read<uintptr_t>(a, 2 * sizeof(uintptr_t)),
                    inst2 = read<uintptr_t>(a, 4 * sizeof(uintptr_t));
    CHECK_EQ(read<uintptr_t>(a, 3 * sizeof(uintptr_t)), uintptr_t{0});
    CHECK(aligned(drum_list) && aligned(effects) && aligned(inst0) && aligned(inst2));
    CHECK(drum_list < effects && effects < inst0 && inst0 < inst2);
    const uintptr_t drum_at = read<uintptr_t>(a, drum_list);
    CHECK(aligned(drum_at) && drum_at > inst2);
    CHECK_EQ(read<uintptr_t>(a, drum_list + sizeof(uintptr_t)), uintptr_t{0});
    const auto effect0 = read<sl_jaudio_nas_sound_effect>(a, effects);
    const auto effect1 = read<sl_jaudio_nas_sound_effect>(a, effects + sizeof effect0);
    CHECK_EQ(effect0.tuned_sample.tuning, 1.0f);
    CHECK_EQ(effect1.tuned_sample.wavetable, uintptr_t{0});

    // The instruments, sharing their envelope and a wave table with the sound effect.
    const auto i0 = read<sl_jaudio_nas_instrument>(a, inst0);
    CHECK_EQ(i0.normal_range_low, 0x10);
    CHECK_EQ(i0.normal_range_high, 0x60);
    CHECK_EQ(i0.adsr_decay_idx, 3);
    CHECK_EQ(i0.low_pitch_tuned_sample.wavetable, effect0.tuned_sample.wavetable);
    CHECK_EQ(i0.low_pitch_tuned_sample.tuning, 0.5f);
    CHECK_EQ(i0.normal_pitch_tuned_sample.tuning, 1.0f);
    CHECK_EQ(i0.high_pitch_tuned_sample.tuning, 2.0f);
    const auto i2 = read<sl_jaudio_nas_instrument>(a, inst2);
    CHECK_EQ(i2.normal_range_high, 0x7F);
    CHECK_EQ(i2.envelope, i0.envelope);
    CHECK_EQ(i2.low_pitch_tuned_sample.wavetable, uintptr_t{0});
    CHECK_EQ(i2.low_pitch_tuned_sample.tuning, 9.0f);
    CHECK_EQ(i2.normal_pitch_tuned_sample.wavetable, effect0.tuned_sample.wavetable);
    CHECK_EQ(i2.normal_pitch_tuned_sample.tuning, 1.5f);
    CHECK_EQ(i2.high_pitch_tuned_sample.wavetable, uintptr_t{0});
    const auto drum = read<sl_jaudio_nas_drum>(a, drum_at);
    CHECK_EQ(drum.adsr_decay_idx, 1);
    CHECK_EQ(drum.pan, 0x40);
    CHECK_EQ(drum.tuned_sample.wavetable, i0.normal_pitch_tuned_sample.wavetable);
    CHECK_EQ(drum.tuned_sample.tuning, 1.25f);
    CHECK_EQ(drum.envelope, i0.envelope);

    // The envelope, as the console's bytes.
    CHECK(aligned(i0.envelope));
    CHECK(std::memcmp(a + i0.envelope, rom.b.data() + region + 0xF0, 12) == 0);

    // The wave tables, their fields by name.
    const auto w1 = read<sl_jaudio_nas_wavetable>(a, i0.low_pitch_tuned_sample.wavetable);
    CHECK_EQ(uint32_t(w1.codec), 1u);
    CHECK_EQ(uint32_t(w1.medium), 2u);
    CHECK_EQ(uint32_t(w1.size), 0u);
    CHECK_EQ(w1.sample, uintptr_t{0x100});
    CHECK_EQ(w1.loop, uintptr_t{0});
    CHECK_EQ(w1.book, uintptr_t{0});
    const auto w2 = read<sl_jaudio_nas_wavetable>(a, i0.normal_pitch_tuned_sample.wavetable);
    CHECK_EQ(uint32_t(w2.bit31), 1u);
    CHECK_EQ(uint32_t(w2.codec), 0u);
    CHECK_EQ(uint32_t(w2.bit26), 1u);
    CHECK_EQ(uint32_t(w2.is_relocated), 0u);
    CHECK_EQ(uint32_t(w2.size), 0x120u);
    CHECK_EQ(w2.sample, uintptr_t{0x200});
    const auto w3 = read<sl_jaudio_nas_wavetable>(a, i0.high_pitch_tuned_sample.wavetable);
    CHECK_EQ(uint32_t(w3.size), 0x40u);
    CHECK_EQ(w3.sample, uintptr_t{0x300});
    CHECK_EQ(w3.book, w2.book);
    CHECK(aligned(w2.loop) && aligned(w3.loop) && aligned(w2.book) && w2.loop < w3.loop && w3.loop < w2.book);

    // The loops, the second with its state, and the book in host order.
    const auto l1 = read<sl_jaudio_nas_loop>(a, w2.loop);
    CHECK(l1.loop_start == 1 && l1.loop_end == 2 && l1.count == 0 && l1.sample_end == 3);
    CHECK_EQ(w3.loop - w2.loop, uintptr_t{0x10});
    const auto l2 = read<sl_jaudio_nas_loop>(a, w3.loop);
    CHECK(l2.loop_start == 4 && l2.loop_end == 5 && l2.count == 2 && l2.sample_end == 6);
    for (int i = 0; i < 16; i++)
        CHECK_EQ(l2.predictor_state[i], static_cast<int16_t>(0xF000 + i));
    const auto book = read<sl_jaudio_nas_book>(a, w2.book);
    CHECK_EQ(book.order, 2);
    CHECK_EQ(book.n_predictors, 1);
    for (uintptr_t i = 0; i < 16; i++)
        CHECK_EQ(read<int16_t>(a, w2.book + sizeof book + 2 * i), static_cast<int16_t>(0x0100 * i + 7));
    CHECK(w2.book + sizeof book + 32 <= rom.banks[0].size);

    // B: its head names no lists, and its one instrument's envelope ends at ADSR_DISABLE.
    const uint8_t* b = layout.image.data() + region + rom.banks[1].addr;
    CHECK_EQ(read<uintptr_t>(b, 0), uintptr_t{0});
    CHECK_EQ(read<uintptr_t>(b, sizeof(uintptr_t)), uintptr_t{0});
    const auto bi = read<sl_jaudio_nas_instrument>(b, read<uintptr_t>(b, 2 * sizeof(uintptr_t)));
    CHECK_EQ(bi.normal_pitch_tuned_sample.tuning, 1.0f);
    CHECK(aligned(bi.envelope) && aligned(bi.normal_pitch_tuned_sample.wavetable));
    CHECK_EQ(uint32_t(read<sl_jaudio_nas_wavetable>(b, bi.normal_pitch_tuned_sample.wavetable).size), 0u);

    // The same ROM lays out the same image.
    Rom again;
    Layout second(again);
    REQUIRE_EQ(second.run(), SL_OK);
    CHECK_EQ(second.image_size, layout.image_size);
    CHECK(std::memcmp(second.image.data(), layout.image.data(), layout.image_size) == 0);
    CHECK_EQ(sl_test_jaudio_nas_rom_c(), 0);
}

TEST_CASE("jaudio nas rom: each failure leaves the tables as they were") {
    using D = sl_jaudio_nas_rom_desc;
    check_fails([](Rom&, D& d) { d.rom_size -= 1; }, "regions end at");
    check_fails(
        [](Rom& r, D&) {
            r.data[2].addr -= 0x10;
            r.data[2].size += 0x10;
        },
        "overlaps the bank region");
    check_fails([](Rom& r, D&) { r.banks[0].medium = 1; }, "not in the bank region");
    check_fails([](Rom& r, D&) { r.banks[1].size += 1; }, "not in the bank region");
    check_fails([](Rom& r, D&) { r.banks[0].instruments = 127; }, "127 instruments");
    check_fails([](Rom& r, D&) { r.a32(0x08, 0x160); }, "past the bank's");
    check_fails([](Rom& r, D&) { r.a32(0x8C, 0xF4); }, "an envelope overlapping the envelope");
    check_fails([](Rom& r, D&) { r.a32(0x8C, 0xB0); }, "an envelope where a wave table is");
    check_fails([](Rom& r, D&) { r.a32(0x50, 0); }, "no wave table");
    check_fails([](Rom& r, D&) { r.a32(0x44, 0); }, "an envelope at 0");
    check_fails([](Rom& r, D&) { r.a32(0xB8, 0); }, "no loop or book");
    check_fails([](Rom& r, D&) { r.a32(0xA0, (1u << 28) | (1u << 24)); }, "already marked relocated");
    check_fails(
        [](Rom& r, D&) {
            r.b32(0x14, 0x48);
            r.b32(0x48, 0x00050000);
            r.b32(0x4C, 0x00050000);
        },
        "an envelope with no end");
    check_fails([](Rom&, D& d) { d.temporary_room = 0x40; }, "past its cache's 0x40");
    check_fails([](Rom&, D& d) { d.relocated_base = 0x100; }, "past the relocated base");
    check_fails([](Rom&, D& d) { d.max_growth = 0x10; }, "growing by more than 0x10");

    // And bad arguments.
    Rom rom;
    Layout layout(rom);
    size_t size = 0;
    CHECK_EQ(sl_jaudio_nas_rom_layout(nullptr, &size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_jaudio_nas_rom_layout(&layout.desc, nullptr), SL_ERROR_INVALID_ARGUMENT);
    layout.desc.image_capacity = rom_size + 0xFFF;
    CHECK_EQ(layout.run(), SL_ERROR_INVALID_ARGUMENT);
    layout.desc.image_capacity = layout.image.size();
    layout.desc.bank_region = 3;
    CHECK_EQ(layout.run(), SL_ERROR_INVALID_ARGUMENT);
}
