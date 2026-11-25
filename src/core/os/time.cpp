// SPDX-License-Identifier: GPL-3.0-or-later
// The time base's public face, the calendar and the system settings.
#include "os/cpu.hpp"
#include "runtime/settings.hpp"

#include <sonar/log.h>
#include <sonar/base/rate.h>
#include <sonar/base/sized.h>
#include <sonar/base/config.h>
#include <sonar/rate.h>
#include <sonar/settings.h>

#include <chrono>
#include <cstring>
#include <ctime>
#include <mutex>

namespace sonar::os {
namespace {

std::mutex settings_lock;
sl_os_settings settings_value{}; // under settings_lock; kept across sl_os_stop and sl_os_start

constexpr int64_t seconds_per_day = 86400;

// Days from 2000-01-01 to year-month-day in the proleptic Gregorian calendar (Howard Hinnant's days_from_civil,
// shifted to the 2000 epoch).
int64_t days_from_2000(int64_t year, int64_t month, int64_t day) {
    year -= month <= 2 ? 1 : 0;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const int64_t year_of_era = year - era * 400;
    const int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146097 + day_of_era - 719468 - 10957;
}

bool leap(int64_t year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

int32_t days_in_month(int64_t year, int32_t month) {
    static constexpr int32_t days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && leap(year) ? 29 : days[month - 1];
}

uint32_t running_hz() {
    Cpu* c = cpu();
    return c ? c->hz : SL_OS_TIME_BASE_GAMECUBE;
}

bool to_ticks(const sl_os_calendar& cal, uint32_t hz, uint64_t* out) {
    if (cal.year < 2000 || cal.month < 1 || cal.month > 12 || cal.day < 1 ||
        cal.day > days_in_month(cal.year, cal.month) || cal.hour < 0 || cal.hour > 23 || cal.minute < 0 ||
        cal.minute > 59 || cal.second < 0 || cal.second > 59 || cal.millisecond < 0 || cal.millisecond > 999 ||
        cal.microsecond < 0 || cal.microsecond > 999)
        return false;
    const int64_t days = days_from_2000(cal.year, cal.month, cal.day);
    const uint64_t seconds =
        static_cast<uint64_t>(days * seconds_per_day + cal.hour * 3600 + cal.minute * 60 + cal.second);
    if (seconds > UINT64_MAX / hz)
        return false;
    // Rounded up, so the ticks name a time no earlier than the calendar's and convert back to the same fields.
    const uint64_t micros = static_cast<uint64_t>(cal.millisecond) * 1000 + static_cast<uint64_t>(cal.microsecond);
    const uint64_t fraction = (micros * hz + 999999) / 1000000;
    const uint64_t whole = seconds * hz;
    if (whole > UINT64_MAX - fraction)
        return false;
    *out = whole + fraction;
    return true;
}

template <typename Enum>
bool enum_in_range(const Enum* field, uint32_t max) {
    static_assert(sizeof(Enum) == sizeof(uint32_t), "C enums are int-sized on every supported ABI");
    uint32_t value = 0;
    std::memcpy(&value, field, sizeof value);
    return value <= max;
}

// The binding to the library settings (sl_os_settings_bind). Handles are looked up by key on each use rather than
// kept, since sl_shutdown forgets every registration and its watches; a key that is not registered means unbound.
namespace system_key {
constexpr const char* language = "sonar.system.language";
constexpr const char* sound_mode = "sonar.system.sound_mode";
constexpr const char* progressive_scan = "sonar.system.progressive_scan";
constexpr const char* component_cable = "sonar.system.component_cable";
constexpr const char* pal60 = "sonar.system.pal60";
constexpr const char* clock_offset = "sonar.system.clock_offset";
} // namespace system_key

constexpr const char* language_names[] = {"english", "german", "french", "spanish", "italian", "dutch", "japanese"};
constexpr const char* sound_mode_names[] = {"mono", "stereo", "surround"};

// Choices are the enums' values from 1 in order, and a toggle is ON or OFF, so each maps by arithmetic.
template <typename Enum>
Enum from_index(uint32_t index) {
    return static_cast<Enum>(index + 1);
}

sl_os_toggle from_bool(int value) { return value ? SL_OS_TOGGLE_ON : SL_OS_TOGGLE_OFF; }

bool same(sl_setting a, sl_setting b) { return a.id != 0 && a.id == b.id; }

template <typename Field>
void write_field(Field sl_os_settings::* field, Field value) {
    std::lock_guard<std::mutex> guard(settings_lock);
    settings_value.*field = value;
}

// A watch: copies the one setting that changed into its field. Runs outside the settings lock, and reads the
// setting before taking settings_lock, so that lock never waits on the settings store.
void adopt_setting(void*, sl_setting setting) {
    using S = sl_os_settings;
    if (same(setting, sl_settings_find(system_key::language)))
        write_field(&S::language, from_index<sl_os_language>(sl_settings_get_choice(setting)));
    else if (same(setting, sl_settings_find(system_key::sound_mode)))
        write_field(&S::sound_mode, from_index<sl_os_sound_mode>(sl_settings_get_choice(setting)));
    else if (same(setting, sl_settings_find(system_key::progressive_scan)))
        write_field(&S::progressive_scan, from_bool(sl_settings_get_bool(setting)));
    else if (same(setting, sl_settings_find(system_key::component_cable)))
        write_field(&S::component_cable, from_bool(sl_settings_get_bool(setting)));
    else if (same(setting, sl_settings_find(system_key::pal60)))
        write_field(&S::pal60, from_bool(sl_settings_get_bool(setting)));
    else if (same(setting, sl_settings_find(system_key::clock_offset)))
        write_field(&S::clock_offset_ticks, sl_settings_get_int(setting));
}

// Stores a field in its library setting when bound; zero resets the setting. Call with no lock held: the store
// may run adopt_setting at once. Stores nothing during a replay: the game's change already acts in os, and the
// recording gives the same change at the tick boundary, so a replayed game never changes the player's settings.
void store_choice(const char* key, uint32_t value) {
    const sl_setting setting = sl_settings_find(key);
    if (setting.id && !settings_replaying())
        (void)(value ? sl_settings_set_choice(setting, value - 1) : sl_settings_reset(setting));
}

void store_toggle(const char* key, sl_os_toggle value) {
    const sl_setting setting = sl_settings_find(key);
    if (setting.id && !settings_replaying())
        (void)(value ? sl_settings_set_bool(setting, value == SL_OS_TOGGLE_ON) : sl_settings_reset(setting));
}

void store_clock_offset(int64_t offset) {
    const sl_setting setting = sl_settings_find(system_key::clock_offset);
    if (setting.id && !settings_replaying())
        (void)sl_settings_set_int(setting, offset);
}

sl_result register_choice(const char* key, const char* label, const char* const* names, uint32_t count,
                          uint32_t default_index) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_CHOICE;
    desc.apply = SL_SETTING_APPLY_TICK;
    desc.label = label;
    desc.choices = names;
    desc.choice_count = count;
    desc.default_int = default_index;
    sl_setting setting;
    return sl_settings_register(&desc, &setting);
}

sl_result register_bool(const char* key, const char* label, const char* help, bool default_value) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_BOOL;
    desc.apply = SL_SETTING_APPLY_TICK;
    desc.label = label;
    desc.help = help;
    desc.default_int = default_value ? 1 : 0;
    sl_setting setting;
    return sl_settings_register(&desc, &setting);
}

sl_result register_system_settings() {
    sl_result result = register_choice(system_key::language, "Console language", language_names, 7, 0);
    if (result == SL_OK)
        result = register_choice(system_key::sound_mode, "Console sound mode", sound_mode_names, 3, 1);
    if (result == SL_OK)
        result = register_bool(system_key::progressive_scan, "Progressive scan", nullptr, false);
    if (result == SL_OK)
        result = register_bool(system_key::component_cable, "Component cable",
                               "Games offer progressive scan only with this on", true);
    if (result == SL_OK)
        result = register_bool(system_key::pal60, "PAL 60 Hz (EuRGB60)", nullptr, false);
    if (result == SL_OK) {
        sl_setting_desc desc{};
        desc.key = system_key::clock_offset;
        desc.type = SL_SETTING_INT;
        desc.apply = SL_SETTING_APPLY_TICK;
        desc.flags = SL_SETTING_HIDDEN;
        sl_setting setting;
        result = sl_settings_register(&desc, &setting);
    }
    return result;
}

} // namespace

int64_t clock_offset() {
    std::lock_guard<std::mutex> guard(settings_lock);
    return settings_value.clock_offset_ticks;
}

void set_clock_offset(int64_t offset) {
    std::lock_guard<std::mutex> guard(settings_lock);
    settings_value.clock_offset_ticks = offset;
}

bool start_calendar(sl_os_calendar& out) {
    const Cpu* c = cpu();
    if (!c)
        return false;
    sl_os_ticks_to_calendar(c->start_ticks, &out);
    return true;
}

uint64_t calendar_start_ticks(const sl_os_calendar* calendar, uint32_t hz) {
    sl_os_calendar local{};
    if (calendar) {
        local = *calendar;
    } else {
        const auto now = std::chrono::system_clock::now();
        const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
        std::tm tm{};
#if defined(SL_PLATFORM_WINDOWS)
        localtime_s(&tm, &seconds);
#else
        localtime_r(&seconds, &tm);
#endif
        const auto micros =
            std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count() % 1000000;
        local.year = tm.tm_year + 1900;
        local.month = tm.tm_mon + 1;
        local.day = tm.tm_mday;
        local.hour = tm.tm_hour;
        local.minute = tm.tm_min;
        local.second = tm.tm_sec > 59 ? 59 : tm.tm_sec; // a leap second
        local.millisecond = static_cast<int32_t>(micros < 0 ? 0 : micros / 1000);
        local.microsecond = static_cast<int32_t>(micros < 0 ? 0 : micros % 1000);
    }
    uint64_t ticks = 0;
    if (!to_ticks(local, hz, &ticks)) {
        SL_WARN("os", "start date %04d-%02d-%02d is not a valid date from 2000 on; the time base starts at 2000-01-01",
                local.year, local.month, local.day);
        return 0;
    }
    return ticks;
}

} // namespace sonar::os

using namespace sonar;
using namespace sonar::os;

extern "C" {

uint32_t sl_os_time_base_hz(void) { return running_hz(); }

uint64_t sl_os_ns_to_ticks(uint64_t ns) { return ns_to_ticks(ns, running_hz()); }

uint64_t sl_os_ticks_to_ns(uint64_t ticks) { return ticks_to_ns(ticks, running_hz()); }

sl_result sl_os_set_ticks(uint64_t ticks) {
    Cpu* c = cpu();
    if (!c)
        return SL_ERROR_NOT_INITIALIZED;
    int64_t offset = 0;
    {
        Lock lock(c->m);
        // Modular difference: the offset is whatever brings system time to `ticks`, either way.
        offset = static_cast<int64_t>(ticks - system_ticks(*c));
        set_clock_offset(offset);
        if (context(*c) == Context::Game)
            handoff(lock, *c, tls_thread);
    }
    store_clock_offset(offset);
    return SL_OK;
}

void sl_os_ticks_to_calendar(uint64_t ticks, sl_os_calendar* out) {
    if (!out)
        return;
    const uint32_t hz = running_hz();
    const uint64_t seconds = ticks / hz;
    const uint64_t nanos = sl_muldiv_u64(ticks % hz, SL_NS_PER_SECOND, hz);
    const int64_t days = static_cast<int64_t>(seconds / seconds_per_day);
    const int64_t time_of_day = static_cast<int64_t>(seconds % seconds_per_day);

    // civil_from_days, from the 2000 epoch.
    const int64_t z = days + 10957 + 719468;
    const int64_t era = z / 146097;
    const int64_t day_of_era = z - era * 146097;
    const int64_t year_of_era = (day_of_era - day_of_era / 1460 + day_of_era / 36524 - day_of_era / 146096) / 365;
    const int64_t day_of_year = day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const int64_t mp = (5 * day_of_year + 2) / 153;
    const int64_t day = day_of_year - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = year_of_era + era * 400 + (month <= 2 ? 1 : 0);

    out->year = static_cast<int32_t>(year);
    out->month = static_cast<int32_t>(month);
    out->day = static_cast<int32_t>(day);
    out->hour = static_cast<int32_t>(time_of_day / 3600);
    out->minute = static_cast<int32_t>(time_of_day / 60 % 60);
    out->second = static_cast<int32_t>(time_of_day % 60);
    out->millisecond = static_cast<int32_t>(nanos / 1000000);
    out->microsecond = static_cast<int32_t>(nanos / 1000 % 1000);
    out->weekday = static_cast<int32_t>((days + 6) % 7); // 2000-01-01 was a Saturday
    out->year_day = static_cast<int32_t>(days - days_from_2000(year, 1, 1));
}

sl_result sl_os_calendar_to_ticks(const sl_os_calendar* calendar, uint64_t* ticks) {
    if (!calendar || !ticks)
        return SL_ERROR_INVALID_ARGUMENT;
    return to_ticks(*calendar, running_hz(), ticks) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

sl_result sl_os_settings_get(sl_os_settings* out) {
    if (!out || !SL_SIZED_CHECK(sl_os_settings, out))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_os_settings value;
    {
        std::lock_guard<std::mutex> guard(settings_lock);
        value = settings_value;
    }
    if (value.language == SL_OS_LANGUAGE_DEFAULT)
        value.language = SL_OS_LANGUAGE_ENGLISH;
    if (value.sound_mode == SL_OS_SOUND_DEFAULT)
        value.sound_mode = SL_OS_SOUND_STEREO;
    if (value.progressive_scan == SL_OS_TOGGLE_DEFAULT)
        value.progressive_scan = SL_OS_TOGGLE_OFF;
    if (value.component_cable == SL_OS_TOGGLE_DEFAULT)
        value.component_cable = SL_OS_TOGGLE_ON;
    if (value.pal60 == SL_OS_TOGGLE_DEFAULT)
        value.pal60 = SL_OS_TOGGLE_OFF;
    if (value.font_encoding == SL_OS_FONT_DEFAULT)
        value.font_encoding = SL_OS_FONT_ANSI;
    SL_SIZED_WRITE(sl_os_settings, out, value);
    return SL_OK;
}

sl_result sl_os_settings_set(const sl_os_settings* settings) {
    sl_os_settings scratch;
    if (!settings || !(settings = SL_SIZED_READ(sl_os_settings, settings, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    // C callers can store any int in an enum field, and loading an out-of-range value as the C++ enum type is
    // undefined, so each field is read as its bytes.
    if (!enum_in_range(&settings->language, SL_OS_LANGUAGE_JAPANESE) ||
        !enum_in_range(&settings->sound_mode, SL_OS_SOUND_SURROUND) ||
        !enum_in_range(&settings->progressive_scan, SL_OS_TOGGLE_ON) ||
        !enum_in_range(&settings->component_cable, SL_OS_TOGGLE_ON) ||
        !enum_in_range(&settings->pal60, SL_OS_TOGGLE_ON) ||
        !enum_in_range(&settings->font_encoding, SL_OS_FONT_SHIFT_JIS))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_os_settings old;
    {
        std::lock_guard<std::mutex> guard(settings_lock);
        old = settings_value;
        settings_value = *settings;
    }
    // Only the fields it changes are stored. A kit's read-modify-write for an SDK call that sets one field writes the
    // rest back as they are in effect, and storing those would store a command-line override as the player's value.
    if (settings->language != old.language)
        store_choice(system_key::language, static_cast<uint32_t>(settings->language));
    if (settings->sound_mode != old.sound_mode)
        store_choice(system_key::sound_mode, static_cast<uint32_t>(settings->sound_mode));
    if (settings->progressive_scan != old.progressive_scan)
        store_toggle(system_key::progressive_scan, settings->progressive_scan);
    if (settings->component_cable != old.component_cable)
        store_toggle(system_key::component_cable, settings->component_cable);
    if (settings->pal60 != old.pal60)
        store_toggle(system_key::pal60, settings->pal60);
    if (settings->clock_offset_ticks != old.clock_offset_ticks)
        store_clock_offset(settings->clock_offset_ticks);
    return SL_OK;
}

sl_result sl_os_settings_bind(void) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (sl_settings_find(system_key::language).id)
        return SL_ERROR_ALREADY_INITIALIZED;
    const sl_result result = register_system_settings();
    if (result != SL_OK)
        return result;
    for (const char* key : {system_key::language, system_key::sound_mode, system_key::progressive_scan,
                            system_key::component_cable, system_key::pal60, system_key::clock_offset})
        adopt_setting(nullptr, sl_settings_find(key));
    return sl_settings_add_watch(adopt_setting, nullptr);
}

} // extern "C"

namespace sonar {

VirtualTime& deterministic_time() {
    static VirtualTime time;
    return time;
}

} // namespace sonar
