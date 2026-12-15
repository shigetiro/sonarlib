// SPDX-License-Identifier: GPL-3.0-or-later
// MusyX 2.0 Linear and DLS ADSR envelope generator.
// Matches MusyX's timing and attenuation curves while stepping per 5 ms audio frame (160 samples) directly into
// core audio's linear per-sample ramp, eliminating 1 ms sub-frame voice splits.
#include "internal.hpp"

#include <cmath>

namespace sonar::newsyx {
namespace {

constexpr float kInvQ15 = 1.0f / 32768.0f;

bool advance_state(AdsrState& a, const Tables& tab) {
    if (a.mode == 0) {
        // Linear ADSR
        switch (a.state) {
        case 0: // init -> attack
            a.cnt = a.a_time;
            if (a.cnt != 0) {
                a.state = 1;
                a.current_vol = 0;
                a.current_delta = static_cast<int32_t>(0x7FFF0000u / a.cnt);
                return false;
            }
            [[fallthrough]];
        case 1: // attack -> decay
            a.cnt = a.d_time;
            if (a.cnt != 0) {
                a.state = 2;
                a.current_vol = 0x7FFF0000;
                a.current_delta =
                    -static_cast<int32_t>((0x7FFF0000u - (static_cast<uint32_t>(a.s_level) << 16)) / a.cnt);
                return false;
            }
            [[fallthrough]];
        case 2: // decay -> sustain or done
            if (a.s_level != 0) {
                a.state = 3;
                a.current_vol = static_cast<int32_t>(static_cast<uint32_t>(a.s_level) << 16);
                a.current_delta = 0;
                return false;
            }
            [[fallthrough]];
        case 4: // release -> done
        default:
            a.state = 5;
            a.current_vol = 0;
            a.current_delta = 0;
            return true;
        }
    }

    // DLS exponential ADSR
    switch (a.state) {
    case 0: // init -> attack
        a.cnt = a.a_time;
        if (a.cnt != 0) {
            a.state = 1;
            a.current_vol = 0;
            if (a.dls_attack_mode == 0) {
                a.current_delta = static_cast<int32_t>(0x7FFF0000u / a.cnt);
            } else {
                a.current_index = 0;
                a.current_delta = static_cast<int32_t>(0x00C10000u / a.cnt);
            }
            return false;
        }
        [[fallthrough]];
    case 1: // attack -> decay
        a.cnt = static_cast<uint32_t>(
            (static_cast<uint64_t>(a.d_time) * ((static_cast<uint32_t>(0xC1u - a.s_level) << 16) / 193u)) >> 16);
        if (a.cnt != 0) {
            a.state = 2;
            a.current_vol = 0x7FFF0000;
            a.current_index = 0x00C10000;
            a.current_delta = -static_cast<int32_t>((static_cast<uint32_t>(0xC1u - a.s_level) << 16) / a.cnt);
            return false;
        }
        [[fallthrough]];
    case 2: // decay -> sustain or done
        if (a.s_level != 0) {
            a.state = 3;
            a.current_index = static_cast<int32_t>(static_cast<uint32_t>(a.s_level) << 16);
            int32_t idx = 0xC1 - ((a.current_index + 0x8000) >> 16);
            if (idx < 0)
                idx = 0;
            else if (idx > 193)
                idx = 193;
            a.current_vol = static_cast<int32_t>(static_cast<uint32_t>(tab.attenuation[idx]) << 16);
            a.current_delta = 0;
            return false;
        }
        [[fallthrough]];
    case 4: // release -> done
    default:
        a.state = 5;
        a.current_vol = 0;
        a.current_delta = 0;
        return true;
    }
}

bool step_one_ms(AdsrState& a, const Tables& tab) {
    if (a.state == 3)
        return false;
    if (a.state == 5)
        return true;

    if (a.mode == 0) {
        a.current_vol += a.current_delta;
        if (a.current_vol < 0)
            a.current_vol = 0;
        else if (a.current_vol > 0x7FFF0000)
            a.current_vol = 0x7FFF0000;
    } else {
        if (a.dls_attack_mode == 0 && a.state == 1) {
            a.current_vol += a.current_delta;
            if (a.current_vol > 0x7FFF0000)
                a.current_vol = 0x7FFF0000;
        } else {
            a.current_index += a.current_delta;
            int32_t idx = 0xC1 - ((a.current_index + 0x8000) >> 16);
            if (idx < 0)
                idx = 0;
            else if (idx > 193)
                idx = 193;
            a.current_vol = static_cast<int32_t>(static_cast<uint32_t>(tab.attenuation[idx]) << 16);
        }
    }

    if (a.cnt > 0 && --a.cnt == 0)
        return advance_state(a, tab);
    return false;
}

} // namespace

void adsr_init_default(AdsrState& a) {
    a = AdsrState{};
    a.mode = 0;
    a.a_time = 0;
    a.d_time = 0;
    a.s_level = 0x7FFF;
    a.r_time = 0;
}

bool adsr_setup(AdsrState& a, const Tables& tab) {
    a.state = 0;
    return advance_state(a, tab);
}

bool adsr_start_release(AdsrState& a, uint32_t rtime, const Tables& tab) {
    if (a.state == 5)
        return true;
    if (a.mode == 0) {
        a.state = 4;
        a.cnt = rtime;
        if (rtime == 0) {
            a.cnt = 1;
            a.current_delta = 0;
            return true;
        }
        a.current_delta = -static_cast<int32_t>(static_cast<uint32_t>(a.current_vol) / rtime);
        return false;
    }
    // DLS mode
    if (a.dls_attack_mode == 0 && a.state == 1) {
        uint32_t scaled = static_cast<uint32_t>(a.current_vol) >> 21;
        if (scaled > 1023u)
            scaled = 1023u;
        a.current_index = static_cast<int32_t>(193u - tab.scale2index[scaled]) << 16;
    }
    const auto cnt =
        static_cast<uint32_t>(3.238342e-4f * static_cast<float>(a.current_index) * static_cast<float>(rtime)) >> 12;
    a.cnt = cnt;
    a.state = 4;
    if (cnt == 0) {
        a.cnt = 1;
        a.current_delta = 0;
        a.current_index = 0;
        a.current_vol = 0;
        return true;
    }
    a.current_delta = -static_cast<int32_t>(static_cast<uint32_t>(a.current_index) / cnt);
    return false;
}

bool adsr_release(AdsrState& a, const Tables& tab) { return adsr_start_release(a, a.r_time, tab); }

bool adsr_step_ms(AdsrState& a, uint32_t ms, const Tables& tab, float& out_start, float& out_end) {
    if (a.state == 3) {
        const float v = static_cast<float>(a.current_vol >> 16) * kInvQ15;
        out_start = v;
        out_end = v;
        return false;
    }
    if (a.state == 5) {
        out_start = 0.0f;
        out_end = 0.0f;
        return true;
    }

    out_start = static_cast<float>(a.current_vol >> 16) * kInvQ15;

    // Fast path for linear ADSR when the current phase lasts longer than this whole frame.
    if (a.mode == 0 && a.cnt > ms) {
        a.cnt -= ms;
        a.current_vol += a.current_delta * static_cast<int32_t>(ms);
        if (a.current_vol < 0)
            a.current_vol = 0;
        else if (a.current_vol > 0x7FFF0000)
            a.current_vol = 0x7FFF0000;
        out_end = static_cast<float>(a.current_vol >> 16) * kInvQ15;
        return false;
    }

    bool done = false;
    for (uint32_t i = 0; i < ms; ++i) {
        if (step_one_ms(a, tab)) {
            done = true;
            break;
        }
    }
    out_end = done ? 0.0f : static_cast<float>(a.current_vol >> 16) * kInvQ15;
    return done;
}

bool adsr_step_low_precision(AdsrState& a, const Tables& tab) {
    for (uint32_t i = 0; i < 15; ++i) {
        if (step_one_ms(a, tab))
            return true;
    }
    return false;
}

} // namespace sonar::newsyx
