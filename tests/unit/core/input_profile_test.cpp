// SPDX-License-Identifier: GPL-3.0-or-later
// The GameCube profile's quantization (input/profile.hpp): stick tables, the octagonal gate, deadzones in device
// space before quantization, the calibrated origin, and triggers.
#include "input/profile.hpp"

#include "sl_test.hpp"

#include <cmath>
#include <initializer_list>
#include <set>
#include <string>

using namespace sonar::input;

namespace {

constexpr double pi = 3.14159265358979323846;

const ProfileDesc& gc() { return *find_profile(SL_INPUT_PROFILE_GAMECUBE); }

struct Counts {
    int32_t x;
    int32_t y;
};

// A device-space direction at full deflection, angle counterclockwise from right with up positive (device y is
// positive down), through deadzone, gate and quantization.
Counts full(uint32_t stick, double degrees, bool octagonal = false) {
    StickSettings settings = gc().stick_defaults[stick];
    settings.octagonal_gate = octagonal ? 1 : 0;
    double x = std::cos(degrees * pi / 180.0);
    double y = -std::sin(degrees * pi / 180.0);
    apply_stick_deadzone(settings, x, y);
    Counts c{};
    quantize_stick(gc().sticks[stick], settings, x, y, c.x, c.y);
    return c;
}

// A main-stick deflection of `magnitude` straight right, through the default deadzone.
int32_t right(double magnitude) {
    const StickSettings& settings = gc().stick_defaults[SL_INPUT_GC_STICK_MAIN];
    double x = magnitude, y = 0.0;
    apply_stick_deadzone(settings, x, y);
    Counts c{};
    quantize_stick(gc().sticks[SL_INPUT_GC_STICK_MAIN], settings, x, y, c.x, c.y);
    CHECK_EQ(c.y, 0);
    return c.x;
}

} // namespace

TEST_CASE("the GameCube profile describes PADStatus") {
    REQUIRE(find_profile(SL_INPUT_PROFILE_GAMECUBE) != nullptr);
    CHECK(find_profile(SL_INPUT_PROFILE_NONE) == nullptr);
    CHECK(find_profile(99) == nullptr);
    CHECK_EQ(gc().axis_count, uint8_t{SL_INPUT_GC_AXIS_COUNT});
    CHECK_EQ(gc().buttons, uint64_t{0x1f7f});
    CHECK_EQ(profile_axis_count(SL_INPUT_PROFILE_GAMECUBE), uint8_t{6});
    CHECK_EQ(profile_axis_count(SL_INPUT_PROFILE_NONE), uint8_t{0});
}

TEST_CASE("every profile names each control once") {
    uint32_t profiles = 0;
    for (uint32_t id = 0; id < 256; ++id) {
        const ProfileDesc* p = find_profile(id);
        if (!p)
            continue;
        ++profiles;
        std::set<std::string> names;
        const auto lowercase = [](const char* name) {
            if (!name || !*name)
                return false;
            for (const char* c = name; *c; ++c)
                if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '-'))
                    return false;
            return true;
        };
        uint64_t named = 0;
        for (uint32_t i = 0; i < p->button_name_count; ++i) {
            const ButtonName& b = p->button_names[i];
            CHECK(lowercase(b.name));
            CHECK(b.bit < 64);
            CHECK((p->buttons >> b.bit & 1u) != 0);
            CHECK((named >> b.bit & 1u) == 0);
            named |= uint64_t{1} << b.bit;
            CHECK(names.insert(b.name).second);
        }
        CHECK_EQ(named, p->buttons);
        for (uint32_t a = 0; a < p->axis_count; ++a) {
            CHECK(lowercase(p->axis_names[a]));
            CHECK(names.insert(p->axis_names[a]).second);
        }
    }
    CHECK_EQ(profiles, 1u);
    CHECK_EQ(std::string(gc().button_names[0].name), "left");
    CHECK_EQ(std::string(gc().axis_names[SL_INPUT_GC_AXIS_TRIGGER_R]), "trigger-r");
}

TEST_CASE("rounding takes halves away from zero") {
    CHECK_EQ(round_half_away(0.5), 1);
    CHECK_EQ(round_half_away(-0.5), -1);
    CHECK_EQ(round_half_away(1.49), 1);
    CHECK_EQ(round_half_away(-2.5), -3);
    CHECK_EQ(round_half_away(NAN), 0);
    CHECK_EQ(round_half_away(1e300), INT32_MAX);
}

TEST_CASE("main stick quantization at key angles, round stick") {
    struct Row {
        double degrees;
        int32_t x, y;
    };
    // Radius 0.7937125 * 127 = 100.80: right 101, a diagonal 100.80 * cos 45 = 71.28, 22.5 degrees (93.13, 38.57).
    const Row rows[] = {
        {0, 101, 0},     {90, 0, 101},   {180, -101, 0}, {270, 0, -101}, {45, 71, 71},      {135, -71, 71},
        {225, -71, -71}, {315, 71, -71}, {22.5, 93, 39}, {67.5, 39, 93}, {202.5, -93, -39},
    };
    for (const Row& row : rows) {
        const Counts c = full(SL_INPUT_GC_STICK_MAIN, row.degrees);
        CHECK_EQ(c.x, row.x);
        CHECK_EQ(c.y, row.y);
    }
}

TEST_CASE("C-stick quantization at key angles") {
    // Radius 0.7221375 * 127 = 91.71: right 92, a diagonal 64.85.
    CHECK_EQ(full(SL_INPUT_GC_STICK_C, 0).x, 92);
    CHECK_EQ(full(SL_INPUT_GC_STICK_C, 90).y, 92);
    CHECK_EQ(full(SL_INPUT_GC_STICK_C, 180).x, -92);
    const Counts diagonal = full(SL_INPUT_GC_STICK_C, 45);
    CHECK_EQ(diagonal.x, 65);
    CHECK_EQ(diagonal.y, 65);
}

TEST_CASE("the octagonal gate pulls a round stick back between its corners") {
    // Corners (0, 45, 90... degrees) reach full deflection.
    for (double degrees : {0.0, 45.0, 90.0, 135.0, 180.0, 225.0, 270.0, 315.0}) {
        const Counts round = full(SL_INPUT_GC_STICK_MAIN, degrees);
        const Counts gated = full(SL_INPUT_GC_STICK_MAIN, degrees, true);
        CHECK_EQ(gated.x, round.x);
        CHECK_EQ(gated.y, round.y);
    }
    // Edge middles reach cos 22.5 = 0.924 of it: 22.5 degrees reads (100.80 * 0.8536, 100.80 * 0.3536).
    const Counts mid = full(SL_INPUT_GC_STICK_MAIN, 22.5, true);
    CHECK_EQ(mid.x, 86);
    CHECK_EQ(mid.y, 36);
    const Counts mid2 = full(SL_INPUT_GC_STICK_MAIN, 112.5, true);
    CHECK_EQ(mid2.x, -36);
    CHECK_EQ(mid2.y, 86);
    const Counts mid3 = full(SL_INPUT_GC_STICK_MAIN, -22.5, true);
    CHECK_EQ(mid3.x, 86);
    CHECK_EQ(mid3.y, -36);

    // Inside the octagon nothing changes.
    double x = 0.5, y = -0.5;
    gate_stick(true, x, y);
    CHECK_EQ(x, 0.5);
    CHECK_EQ(y, -0.5);
    // Without the gate only the unit circle limits.
    x = 2.0;
    y = 0.0;
    gate_stick(false, x, y);
    CHECK_NEAR(x, 1.0, 1e-12);
}

TEST_CASE("the stick deadzone applies in device space, before quantization") {
    // Deadzone 0.08, saturation 0.95: the range between rescales to 0..1 before scaling to 100.80 counts.
    CHECK_EQ(right(0.0), 0);
    CHECK_EQ(right(0.05), 0);
    CHECK_EQ(right(0.08), 0);
    // Just past the deadzone the game sees a small deflection, as on hardware: (0.09 - 0.08) / 0.87 * 100.80.
    CHECK_EQ(right(0.09), 1);
    CHECK_EQ(right(0.5), 49);
    CHECK_EQ(right(0.95), 101);
    CHECK_EQ(right(1.0), 101);
    // Radial: a diagonal whose components are each inside the deadzone is past it as a whole.
    const StickSettings& settings = gc().stick_defaults[SL_INPUT_GC_STICK_MAIN];
    double x = 0.06, y = 0.06;
    apply_stick_deadzone(settings, x, y);
    CHECK(x > 0.0);
    CHECK_NEAR(x, y, 1e-12);
    // Quantizing the raw value first and cutting afterwards would lose the direction of small deflections; the
    // deadzone sees the unquantized vector.
    x = 0.0849;
    y = 0.0;
    apply_stick_deadzone(settings, x, y);
    CHECK(x > 0.0);
}

TEST_CASE("a calibrated origin shrinks one side of the range, as ClampS8 did") {
    const StickDesc& stick = gc().sticks[SL_INPUT_GC_STICK_MAIN];
    CHECK_EQ(stick_counts_to_value(stick, 0, 10), 0);
    CHECK_EQ(stick_counts_to_value(stick, 101, 10), 101);
    CHECK_EQ(stick_counts_to_value(stick, 120, 10), 117);   // raw clamps at 255: 127 - 10
    CHECK_EQ(stick_counts_to_value(stick, -200, 10), -128); // ClampS8 keeps -128 + 10 - 10
    CHECK_EQ(stick_counts_to_value(stick, -200, -10), -118);
    CHECK_EQ(stick_counts_to_value(stick, 200, -10), 127);
    CHECK_EQ(stick_counts_to_value(stick, 127, 0), 127);
    CHECK_EQ(stick_counts_to_value(stick, -128, 0), -128);
    CHECK_EQ(stick_counts_to_value(stick, -129, 0), -128);
}

TEST_CASE("triggers map travel onto 0..255") {
    const TriggerDesc& l = gc().triggers[SL_INPUT_GC_TRIGGER_L];
    const TriggerSettings& settings = gc().trigger_defaults[SL_INPUT_GC_TRIGGER_L];
    CHECK_EQ(l.click_bit, int8_t{SL_INPUT_GC_BIT_L});
    CHECK_EQ(quantize_trigger(l, apply_trigger_deadzone(settings, 0.0)), 0);
    CHECK_EQ(quantize_trigger(l, apply_trigger_deadzone(settings, 0.02)), 0);
    // (0.5 - 0.03) / 0.92 * 255 = 130.27
    CHECK_EQ(quantize_trigger(l, apply_trigger_deadzone(settings, 0.5)), 130);
    CHECK_EQ(quantize_trigger(l, apply_trigger_deadzone(settings, 0.95)), 255);
    CHECK_EQ(quantize_trigger(l, 2.0), 255);
}
