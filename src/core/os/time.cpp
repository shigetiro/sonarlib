// The time base's public face, the calendar and the system settings.
#include "os/cpu.hpp"

#include <sonar/base/log.h>
#include <sonar/base/rate.h>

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

} // namespace

int64_t clock_offset() {
    std::lock_guard<std::mutex> guard(settings_lock);
    return settings_value.clock_offset_ticks;
}

void set_clock_offset(int64_t offset) {
    std::lock_guard<std::mutex> guard(settings_lock);
    settings_value.clock_offset_ticks = offset;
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
    Lock lock(c->m);
    // Modular difference: the offset is whatever brings system time to `ticks`, either way.
    set_clock_offset(static_cast<int64_t>(ticks - system_ticks(*c)));
    if (context(*c) == Context::Game)
        handoff(lock, *c, tls_thread);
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

void sl_os_settings_get(sl_os_settings* out) {
    if (!out)
        return;
    {
        std::lock_guard<std::mutex> guard(settings_lock);
        *out = settings_value;
    }
    if (out->language == SL_OS_LANGUAGE_DEFAULT)
        out->language = SL_OS_LANGUAGE_ENGLISH;
    if (out->sound_mode == SL_OS_SOUND_DEFAULT)
        out->sound_mode = SL_OS_SOUND_STEREO;
    if (out->progressive_scan == SL_OS_TOGGLE_DEFAULT)
        out->progressive_scan = SL_OS_TOGGLE_OFF;
    if (out->component_cable == SL_OS_TOGGLE_DEFAULT)
        out->component_cable = SL_OS_TOGGLE_ON;
    if (out->pal60 == SL_OS_TOGGLE_DEFAULT)
        out->pal60 = SL_OS_TOGGLE_OFF;
    if (out->font_encoding == SL_OS_FONT_DEFAULT)
        out->font_encoding = SL_OS_FONT_ANSI;
}

sl_result sl_os_settings_set(const sl_os_settings* settings) {
    if (!settings)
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
    std::lock_guard<std::mutex> guard(settings_lock);
    settings_value = *settings;
    return SL_OK;
}

} // extern "C"

namespace sonar {

VirtualTime& deterministic_time() {
    static VirtualTime time;
    return time;
}

} // namespace sonar
