// SPDX-License-Identifier: GPL-3.0-or-later
// The SDK's settings, reset and main memory on core: the settings read and set as the SDK's values, a reset's code
// reads back at the next boot as the console reported it, and main memory starts as the console's boot left it.
#include <sonar/kit/dolphin_os/dolphin_os.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>

namespace {

struct Captured {
    unsigned char state[128];
    size_t size = 0;
    int calls = 0;
};

sl_result capture_reset(void* user, const void* state, size_t size) {
    auto* c = static_cast<Captured*>(user);
    ++c->calls;
    if (size > sizeof c->state)
        return SL_ERROR_OUT_OF_MEMORY;
    std::memcpy(c->state, state, size);
    c->size = size;
    return SL_ERROR_UNSUPPORTED; // a handler that returns did not reset
}

// Resets with the capturing handler and makes the captured state the boot's, as the next process would see it.
void reset_and_boot(int32_t reset, uint32_t code, const void* region, size_t region_size) {
    Captured captured;
    sl_os_set_reset_handler(capture_reset, &captured);
    CHECK_EQ(sl_dolphin_os_reset_system(reset, code, region, region_size), SL_ERROR_UNSUPPORTED);
    sl_os_set_reset_handler(nullptr, nullptr);
    REQUIRE_EQ(captured.calls, 1);
    REQUIRE_EQ(sl_os_reset_state_parse(captured.state, captured.size), SL_OK);
}

} // namespace

TEST_CASE("the settings read and set as the SDK's values") {
    sl_os_settings defaults{};
    REQUIRE_EQ(sl_os_settings_set(&defaults), SL_OK);
    CHECK_EQ(sl_dolphin_os_sound_mode(), SL_DOLPHIN_OS_SOUND_STEREO);
    CHECK_EQ(sl_dolphin_os_progressive_mode(), 0u);
    CHECK_EQ(sl_dolphin_os_font_encode(), SL_DOLPHIN_OS_FONT_ANSI);

    sl_dolphin_os_set_sound_mode(SL_DOLPHIN_OS_SOUND_MONO);
    CHECK_EQ(sl_dolphin_os_sound_mode(), SL_DOLPHIN_OS_SOUND_MONO);
    sl_os_settings settings{};
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.sound_mode, SL_OS_SOUND_MONO);
    sl_dolphin_os_set_sound_mode(3u); // the low bit, as the SDK's flag took it
    CHECK_EQ(sl_dolphin_os_sound_mode(), SL_DOLPHIN_OS_SOUND_STEREO);

    sl_dolphin_os_set_progressive_mode(1u);
    CHECK_EQ(sl_dolphin_os_progressive_mode(), 1u);
    sl_os_settings_get(&settings);
    CHECK_EQ(settings.progressive_scan, SL_OS_TOGGLE_ON);
    CHECK_EQ(settings.sound_mode, SL_OS_SOUND_STEREO); // a change keeps the other settings
    sl_dolphin_os_set_progressive_mode(2u);
    CHECK_EQ(sl_dolphin_os_progressive_mode(), 0u);

    // Surround, which only the Wii has, reads as stereo; the font encoding is the port's.
    settings.sound_mode = SL_OS_SOUND_SURROUND;
    settings.font_encoding = SL_OS_FONT_SHIFT_JIS;
    REQUIRE_EQ(sl_os_settings_set(&settings), SL_OK);
    CHECK_EQ(sl_dolphin_os_sound_mode(), SL_DOLPHIN_OS_SOUND_STEREO);
    CHECK_EQ(sl_dolphin_os_font_encode(), SL_DOLPHIN_OS_FONT_SJIS);
    REQUIRE_EQ(sl_os_settings_set(&defaults), SL_OK);
}

TEST_CASE("a reset's code reads back at the next boot as the console reported it") {
    CHECK_EQ(sl_dolphin_os_reset_code(), 0u); // a power-on boot

    // A hot reset passed the code through the reset register, shifted left by three.
    reset_and_boot(SL_DOLPHIN_OS_RESET_HOTRESET, 0xE0000123u, nullptr, 0);
    CHECK_EQ(sl_dolphin_os_reset_code(), 0x123u);

    // A restart reboots the disc, which reports only that it restarted, and keeps the region.
    const uint32_t region[4] = {1, 2, 3, 4};
    reset_and_boot(SL_DOLPHIN_OS_RESET_RESTART, 0x80000000u, region, sizeof region);
    CHECK_EQ(sl_dolphin_os_reset_code(), SL_DOLPHIN_OS_RESETCODE_RESTART);
    uint32_t kept[4] = {};
    size_t kept_size = 0;
    CHECK_EQ(sl_os_boot_reset(nullptr, kept, sizeof kept, &kept_size), 1);
    CHECK_EQ(kept_size, sizeof region);
    CHECK(std::memcmp(kept, region, sizeof region) == 0);

    // A shutdown is the port's to handle, and a region larger than core keeps fails without resetting.
    Captured captured;
    sl_os_set_reset_handler(capture_reset, &captured);
    CHECK_EQ(sl_dolphin_os_reset_system(SL_DOLPHIN_OS_RESET_SHUTDOWN, 0, nullptr, 0), SL_ERROR_UNSUPPORTED);
    CHECK_EQ(sl_dolphin_os_reset_system(SL_DOLPHIN_OS_RESET_RESTART, 0, region, SL_OS_RESET_REGION_MAX + 1),
             SL_ERROR_INVALID_ARGUMENT);
    sl_os_set_reset_handler(nullptr, nullptr);
    CHECK_EQ(captured.calls, 0);
}

TEST_CASE("main memory starts with low memory, and the arena past it") {
    CHECK(sl_dolphin_os_memory_base() == nullptr);
    CHECK(sl_dolphin_os_arena_lo() == reinterpret_cast<void*>(-1));
    CHECK(sl_dolphin_os_arena_hi() == nullptr);
    CHECK_EQ(sl_dolphin_os_memory_create(SL_DOLPHIN_OS_LOW_MEMORY_SIZE, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_dolphin_os_memory_create(0x100010u, nullptr), SL_ERROR_INVALID_ARGUMENT);

    const uint32_t size = 0x100000u;
    sl_mem_arena_desc options{};
    options.guard_size = 64;
    options.name = "ignored";
    options.place_align = 3; // the kit places it itself
    REQUIRE_EQ(sl_dolphin_os_memory_create(size, &options), SL_OK);
    CHECK_EQ(sl_dolphin_os_memory_create(size, nullptr), SL_ERROR_ALREADY_INITIALIZED);
    auto* base = static_cast<unsigned char*>(sl_dolphin_os_memory_base());
    REQUIRE(base != nullptr);
    if constexpr (sizeof(void*) == 8) // placed: a pointer into it, cast to 32 bits, is the console's address
        CHECK_EQ(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(base)), SL_DOLPHIN_OS_BASE_CACHED);
    CHECK_EQ(sl_dolphin_os_memory_size(), size);
    uint32_t recorded = 0;
    std::memcpy(&recorded, base + SL_DOLPHIN_OS_LOW_MEMORY_SIZE_FIELD, sizeof recorded);
    CHECK_EQ(recorded, size);
    CHECK_EQ(base[0], 0);
    CHECK_EQ(base[SL_DOLPHIN_OS_LOW_MEMORY_SIZE - 1], 0);
    CHECK(sl_dolphin_os_arena_lo() == base + SL_DOLPHIN_OS_LOW_MEMORY_SIZE);
    CHECK(sl_dolphin_os_arena_hi() == base + size);

    sl_mem_arena_info info{};
    REQUIRE_EQ(sl_mem_arena_get_info(sl_dolphin_os_memory_arena(), &info), SL_OK);
    CHECK_EQ(info.kind, SL_MEM_ARENA_MAIN);
    CHECK_EQ(info.size, size);
    CHECK_EQ(info.guard_size, 64u);
    CHECK_EQ(static_cast<const char*>(info.name), "main memory");
    base[size - 1] = 0xAB; // the last byte is the game's
    CHECK_EQ(sl_mem_arena_check(sl_dolphin_os_memory_arena()), SL_OK);

    sl_dolphin_os_set_arena_lo(base + 0x4000);
    sl_dolphin_os_set_arena_hi(base + 0x8000);
    CHECK(sl_dolphin_os_arena_lo() == base + 0x4000);
    CHECK(sl_dolphin_os_arena_hi() == base + 0x8000);

    sl_dolphin_os_memory_destroy();
    CHECK(sl_dolphin_os_memory_base() == nullptr);
    CHECK_EQ(sl_dolphin_os_memory_size(), 0u);
    CHECK_EQ(sl_dolphin_os_memory_arena().id, 0u);
    CHECK(sl_dolphin_os_arena_lo() == reinterpret_cast<void*>(-1));
    sl_dolphin_os_memory_destroy();
}
