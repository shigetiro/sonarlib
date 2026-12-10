// SPDX-License-Identifier: GPL-3.0-or-later
// MusyX 2.0 Macro Virtual Machine: complete opcode set (0x00..0x71) with event-driven wakeups.
// Macros execute until they yield (Wait / WaitMs / EndOfMacro) and sleep with zero per-frame CPU cost until their
// exact wait deadline, keyoff, sample-end, or message event arrives.
#include "internal.hpp"

#include <sonar/endian.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace sonar::newsyx {
namespace {

int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

uint32_t convert_time_units(const Engine& e, const Voice& v, uint32_t val, bool is_ms) {
    if (is_ms)
        return val << 8;
    const uint8_t set = v.midi_set == 0xFF ? 8u : (v.midi_set < kMaxMidiSets ? v.midi_set : 0u);
    const uint8_t sec = v.section < 16 ? v.section : 0u;
    const uint32_t tps = e.ticks_per_second[set][sec];
    if (tps == 0)
        return 0;
    return static_cast<uint32_t>(((static_cast<uint64_t>(val) << 16) / tps * 1000u) >> 5);
}

uint32_t adsr_convert_time_cents(int32_t time_cents) {
    return static_cast<uint32_t>(1000.0f * std::pow(2.0f, 1.27156579e-08f * static_cast<float>(time_cents)));
}

int32_t var_get32(const Engine& e, const Voice& v, bool is_ex_ctrl, uint8_t idx) {
    if (is_ex_ctrl)
        return static_cast<int32_t>(synth_get_ex_ctrl(e, v, idx));
    idx &= 0x1Fu;
    return idx < 16 ? v.local_vars[idx] : e.global_vars[idx - 16];
}

void var_set32(Engine& e, Voice& v, bool is_ex_ctrl, uint8_t idx, int32_t val) {
    if (is_ex_ctrl) {
        synth_set_ex_ctrl(e, v, idx, static_cast<int16_t>(val));
        return;
    }
    idx &= 0x1Fu;
    if (idx < 16)
        v.local_vars[idx] = val;
    else
        e.global_vars[idx - 16] = val;
}

uint32_t translate_volume_curve(const Engine& e, uint32_t volume, uint16_t curve_id) {
    if (curve_id == 0xFFFFu)
        return volume;
    uint32_t len = 0;
    const uint8_t* ptr = bank_find_curve(e, curve_id, &len);
    if (!ptr || len < 128)
        return volume;
    const uint32_t hi = (volume >> 16) & 0xFFFFu;
    const uint32_t lo = volume & 0xFFFFu;
    if (hi < 0x7Fu) {
        const int32_t d =
            static_cast<int32_t>(lo) * (static_cast<int32_t>(ptr[hi + 1]) - static_cast<int32_t>(ptr[hi]));
        return static_cast<uint32_t>(d + (static_cast<int32_t>(ptr[hi]) << 16));
    }
    return static_cast<uint32_t>(ptr[0x7F]) << 16;
}

void apply_set_pitch_from_frq(Voice& v) {
    static constexpr uint16_t kKf[13] = {
        4096, 4339, 4597, 4871, 5160, 5467, 5792, 6137, 6502, 6888, 7298, 7732, 8192,
    };
    const uint32_t frq = static_cast<uint32_t>(v.play_frq) & 0x00FFFFFFu;
    const uint32_t ofrq = v.smp_info & 0x00FFFFFFu;
    if (frq == 0 || ofrq == 0)
        return;
    if (ofrq == frq) {
        v.cur_note = static_cast<uint16_t>(v.smp_info >> 24);
        v.cur_detune = 0;
    } else if (ofrq < frq) {
        uint32_t f = (frq << 12) / ofrq;
        const uint32_t of = f >> 12;
        uint32_t no = 0;
        for (; no < 11; ++no) {
            if (of < (1u << (no + 1)))
                break;
        }
        f >>= no;
        uint32_t i = 11;
        for (; i > 0; --i) {
            if (f > kKf[i])
                break;
        }
        v.cur_note = static_cast<uint16_t>((v.smp_info >> 24) + no * 12 + i);
        v.cur_detune = static_cast<int8_t>(((f - kKf[i]) * 100u) / (kKf[i + 1] - kKf[i]));
    } else {
        uint32_t f = (ofrq << 12) / frq;
        const uint32_t of = f >> 12;
        uint32_t no = 0;
        for (; no < 11; ++no) {
            if (of < (1u << (no + 1)))
                break;
        }
        f >>= no;
        uint32_t i = 11;
        for (; i > 0; --i) {
            if (f > kKf[i])
                break;
        }
        const uint32_t key = i + no * 12;
        const uint32_t base = v.smp_info >> 24;
        if (key > base) {
            v.cur_note = 0;
            v.cur_detune = 0;
        } else {
            v.cur_note = static_cast<uint16_t>(base - key);
            v.cur_detune = static_cast<int8_t>((static_cast<int32_t>(kKf[i]) - static_cast<int32_t>(f)) * 100 /
                                               static_cast<int32_t>(kKf[i + 1] - kKf[i]));
        }
    }
    v.flags |= VF_PITCH_DIRTY;
}

bool execute_trap(Voice& v, uint8_t trap_type) {
    if (v.trap_any && trap_type < 3 && v.trap_base[trap_type] != nullptr) {
        v.mac_base = v.trap_base[trap_type];
        v.mac_count = v.trap_count[trap_type];
        v.mac_pc = v.trap_pc[trap_type];
        v.trap_base[trap_type] = nullptr;
        v.wait_until = 0;
        v.flags &= ~(VF_WAIT_KEYOFF | VF_WAIT_SAMPLE_END);
        v.mac_state = MacroState::runnable;
        return true;
    }
    return false;
}

bool op_wait(Engine& e, Voice& v, const MacroStep& op, uint64_t now) {
    uint32_t val = op.para[1] >> 16;
    if (val == 0)
        return false;

    if ((op.para[0] >> 8) & 1u) {
        if (v.flags & VF_KEYOFF) {
            if ((v.flags & VF_PEDAL_HOLD) == 0)
                return false;
            v.flags |= VF_PEDAL_DEFERRED_KEYOFF;
        }
        v.flags |= VF_WAIT_KEYOFF;
    } else {
        v.flags &= ~VF_WAIT_KEYOFF;
    }

    if ((op.para[0] >> 24) & 1u) {
        if ((v.flags & (VF_PENDING_START | VF_SAMPLE_RUNNING)) == 0)
            return false;
        v.flags |= VF_WAIT_SAMPLE_END;
    } else {
        v.flags &= ~VF_WAIT_SAMPLE_END;
    }

    if ((op.para[0] >> 16) & 1u)
        val = next_rand(e) % val;

    if (val != 0xFFFFu) {
        const bool is_ms = ((op.para[1] >> 8) & 1u) != 0;
        const uint32_t dt = convert_time_units(e, v, val, is_ms);
        const bool absolute = (op.para[1] & 1u) != 0;
        if (is_ms) {
            v.wait_until = absolute ? (v.mac_start_time + dt) : (now + dt);
        } else {
            v.wait_until = absolute ? dt : (v.wait_time + dt);
        }
        if (v.wait_until <= now) {
            v.wait_time = v.wait_until;
            v.wait_until = 0;
            return false;
        }
    } else {
        v.wait_until = UINT64_MAX;
    }
    v.mac_state = MacroState::yielded;
    return true;
}

void op_set_adsr(Engine& e, Voice& v, const MacroStep& op) {
    const auto curve_id = static_cast<uint16_t>(op.para[0] >> 8);
    uint32_t len = 0;
    const uint8_t* ptr = bank_find_curve(e, curve_id, &len);
    if (!ptr)
        return;
    const bool dls = ((op.para[0] >> 24) & 0xFFu) != 0;
    if (!dls) {
        if (len < 8)
            return;
        // Original MusyX stored linear ADSR fields little-endian inside the big-endian pool (and byte-swapped them).
        v.adsr.mode = 0;
        v.adsr.a_time = static_cast<uint16_t>(ptr[0] | (ptr[1] << 8));
        v.adsr.d_time = static_cast<uint16_t>(ptr[2] | (ptr[3] << 8));
        const uint32_t sl = static_cast<uint32_t>(ptr[4] | (ptr[5] << 8)) << 3;
        v.adsr.s_level = static_cast<uint16_t>(sl > 0x7FFFu ? 0x7FFFu : sl);
        v.adsr.r_time = static_cast<uint16_t>(ptr[6] | (ptr[7] << 8));
    } else {
        if (len < 20)
            return;
        // DLS ADSR fields are stored little-endian in MusyX pools (read byte-by-byte in synthmacros.c:333-348).
        int32_t atime = static_cast<int32_t>(ptr[0] | (ptr[1] << 8) | (ptr[2] << 16) | (ptr[3] << 24));
        int32_t dtime = static_cast<int32_t>(ptr[4] | (ptr[5] << 8) | (ptr[6] << 16) | (ptr[7] << 24));
        const uint16_t raw_sl = static_cast<uint16_t>(ptr[8] | (ptr[9] << 8));
        const uint16_t rtime = static_cast<uint16_t>(ptr[10] | (ptr[11] << 8));
        const int32_t ascale = static_cast<int32_t>(ptr[12] | (ptr[13] << 8) | (ptr[14] << 16) | (ptr[15] << 24));
        const int32_t dscale = static_cast<int32_t>(ptr[16] | (ptr[17] << 8) | (ptr[18] << 16) | (ptr[19] << 24));
        if (static_cast<uint32_t>(ascale) != 0x80000000u)
            atime +=
                static_cast<int32_t>(1.1920929e-07f * static_cast<float>(v.org_volume) * static_cast<float>(ascale));
        if (static_cast<uint32_t>(dscale) != 0x80000000u)
            dtime += static_cast<int32_t>(0.0078125f * static_cast<float>(v.org_note) * static_cast<float>(dscale));

        const uint32_t s_idx = std::min<uint32_t>(raw_sl >> 5, 128u);
        const auto s_scaled = static_cast<uint32_t>(4096.0f * e.tables.vol_dls[s_idx]);
        const uint32_t sl_q = std::min<uint32_t>(s_scaled >> 2, 1023u);

        v.adsr.mode = 1;
        v.adsr.dls_attack_mode = 0;
        v.adsr.a_time = static_cast<uint16_t>(adsr_convert_time_cents(atime) & 0xFFFFu);
        v.adsr.d_time = static_cast<uint16_t>(adsr_convert_time_cents(dtime) & 0xFFFFu);
        v.adsr.s_level = static_cast<uint16_t>(0xC1u - e.tables.scale2index[sl_q]);
        v.adsr.r_time = rtime;
    }
    v.flags |= VF_CUSTOM_ADSR;
}

void op_set_pitch_adsr(Engine& e, Voice& v, const MacroStep& op) {
    const auto curve_id = static_cast<uint16_t>(op.para[0] >> 8);
    uint32_t len = 0;
    const uint8_t* ptr = bank_find_curve(e, curve_id, &len);
    if (!ptr || len < 20)
        return;

    v.pitch_adsr_range = static_cast<int16_t>(static_cast<int8_t>(op.para[1]) << 8);
    const int16_t cents = static_cast<int16_t>((static_cast<int16_t>(static_cast<int8_t>(op.para[1] >> 8)) << 8) / 100);
    if (v.pitch_adsr_range >= 0)
        v.pitch_adsr_range = static_cast<int16_t>(v.pitch_adsr_range + cents);
    else
        v.pitch_adsr_range = static_cast<int16_t>(v.pitch_adsr_range - cents);

    int32_t atime = static_cast<int32_t>(ptr[0] | (ptr[1] << 8) | (ptr[2] << 16) | (ptr[3] << 24));
    int32_t dtime = static_cast<int32_t>(ptr[4] | (ptr[5] << 8) | (ptr[6] << 16) | (ptr[7] << 24));
    const uint16_t raw_sl = static_cast<uint16_t>(ptr[8] | (ptr[9] << 8));
    const uint16_t rtime = static_cast<uint16_t>(ptr[10] | (ptr[11] << 8));
    const int32_t ascale = static_cast<int32_t>(ptr[12] | (ptr[13] << 8) | (ptr[14] << 16) | (ptr[15] << 24));
    const int32_t dscale = static_cast<int32_t>(ptr[16] | (ptr[17] << 8) | (ptr[18] << 16) | (ptr[19] << 24));
    if (static_cast<uint32_t>(ascale) != 0x80000000u)
        atime += static_cast<int32_t>(1.1920929e-07f * static_cast<float>(v.org_volume) * static_cast<float>(ascale));
    if (static_cast<uint32_t>(dscale) != 0x80000000u)
        dtime += static_cast<int32_t>(0.0078125f * static_cast<float>(v.org_note) * static_cast<float>(dscale));

    v.pitch_adsr.mode = 1;
    v.pitch_adsr.dls_attack_mode = 0;
    v.pitch_adsr.a_time = static_cast<uint16_t>(adsr_convert_time_cents(atime) & 0xFFFFu);
    v.pitch_adsr.d_time = static_cast<uint16_t>(adsr_convert_time_cents(dtime) & 0xFFFFu);
    const uint32_t sl_q = std::min<uint32_t>(raw_sl >> 2, 1023u);
    v.pitch_adsr.s_level = static_cast<uint16_t>(193u - e.tables.scale2index[sl_q]);
    v.pitch_adsr.r_time = rtime;
    adsr_setup(v.pitch_adsr, e.tables);
    v.flags |= VF_PITCH_ADSR | VF_PITCH_DIRTY;
}

void op_select_source(Engine& e, Voice& v, CtrlDest& dest, const MacroStep& op, uint32_t dirty_flag) {
    const uint32_t w0 = op.para[0];
    int32_t scale = static_cast<int32_t>(w0 & 0xFFFF0000u) / 100;
    const int32_t frac = (static_cast<int32_t>(static_cast<int8_t>(op.para[1] >> 16)) << 8) / 100;
    scale = (scale < 0) ? (scale - frac) : (scale + frac);
    const uint8_t comb = static_cast<uint8_t>(op.para[1] & 0xFFu);
    const bool is_var = ((op.para[1] >> 8) & 0xFFu) != 0;
    synth_add_ctrl_source(dest, static_cast<uint8_t>(w0 >> 8), scale, comb, is_var);
    if (dirty_flag & 0x80000000u) {
        if (v.midi_set < kMaxMidiSets && v.midi < kMaxMidiChannels)
            e.global_midi_dirty[v.midi_set][v.midi] |= dirty_flag;
    } else {
        v.midi_dirty_flags |= dirty_flag;
        v.flags |= VF_VOL_DIRTY | VF_PITCH_DIRTY | VF_PAN_DIRTY;
    }
}

void op_envelope(Engine& e, Voice& v, const MacroStep& op, uint32_t start_vol) {
    uint32_t t = op.para[1] >> 16;
    const bool is_ms = ((op.para[1] >> 8) & 1u) != 0;
    t = convert_time_units(e, v, t, is_ms);
    int32_t mstime = static_cast<int32_t>(t >> 8);
    if (mstime <= 0)
        mstime = 1;

    uint32_t tvol = (v.volume * ((op.para[0] >> 8) & 0xFFu)) >> 7;
    tvol += ((op.para[0] >> 16) & 0xFFu) << 16;
    if (tvol > 0x7F0000u)
        tvol = 0x7F0000u;

    const auto curve = static_cast<uint16_t>(((op.para[0] >> 24) & 0xFFu) | ((op.para[1] & 0xFFu) << 8));
    tvol = translate_volume_curve(e, tvol, curve);

    v.env_target = tvol;
    v.env_current = start_vol;
    v.env_delta = static_cast<int32_t>(static_cast<int64_t>(tvol) - static_cast<int64_t>(start_vol)) / mstime;
    v.volume = start_vol;
    v.flags |= VF_ENV_ACTIVE | VF_VOL_DIRTY;
}

void op_panning_setup(Voice& v, const MacroStep& op, uint32_t pi) {
    const uint32_t width = (op.para[0] >> 16) & 0xFFFFu;
    const int32_t delta_pan = static_cast<int8_t>(op.para[1] & 0xFFu);
    v.pan_time[pi] = width << 8;
    v.panning[pi] = ((op.para[0] >> 8) & 0xFFu) << 16;
    v.pan_target[pi] =
        static_cast<uint32_t>(clamp_i32(static_cast<int32_t>(v.panning[pi]) + (delta_pan << 16), 0, 0x7F0000));
    v.pan_delta[pi] = width != 0 ? (delta_pan << 16) / static_cast<int32_t>(width) : (delta_pan << 16);
    v.flags |= VF_PAN_DIRTY | VF_VOL_DIRTY;
}

void run_macro_burst(Engine& e, int32_t voice_idx, uint64_t now) {
    Voice& v = e.voices[voice_idx];
    for (uint32_t steps = 0; steps < 32 && v.active && v.mac_state == MacroState::runnable; ++steps) {
        if (!v.mac_base || v.mac_pc >= v.mac_count) {
            synth_free_voice(e, voice_idx);
            return;
        }
        MacroStep op = v.mac_base[v.mac_pc++];
        const uint8_t code = static_cast<uint8_t>(op.para[0] & 0x7Fu);
        bool yielded = false;

        switch (code) {
        case 0x00: // EndOfMacro
        case 0x01: // Stop
            synth_free_voice(e, voice_idx);
            return;

        case 0x02: // IfKey
            if (v.cur_note >= ((op.para[0] >> 8) & 0xFFu)) {
                uint32_t cnt = 0;
                if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                    v.mac_base = m;
                    v.mac_count = cnt;
                    v.mac_pc = op.para[1] & 0xFFFFu;
                }
            }
            break;

        case 0x03: // IfVelocity
            if (((v.volume >> 16) & 0xFFu) >= ((op.para[0] >> 8) & 0xFFu)) {
                uint32_t cnt = 0;
                if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                    v.mac_base = m;
                    v.mac_count = cnt;
                    v.mac_pc = op.para[1] & 0xFFFFu;
                }
            }
            break;

        case 0x04: // Wait
            yielded = op_wait(e, v, op, now);
            break;

        case 0x05: { // Loop
            if (v.loop_count == 0) {
                const uint16_t cnt = static_cast<uint16_t>(op.para[1] >> 16);
                if ((op.para[0] >> 16) & 1u)
                    v.loop_count = cnt != 0 ? static_cast<uint16_t>(next_rand(e) % cnt) : 0u;
                else
                    v.loop_count = cnt;
                if (v.loop_count != 0xFFFFu)
                    ++v.loop_count;
            }
            bool take = true;
            if (v.loop_count != 0xFFFFu && --v.loop_count == 0)
                take = false;
            if (take) {
                if (((op.para[0] >> 8) & 1u) && (v.flags & (VF_KEYOFF | VF_PEDAL_HOLD)) == VF_KEYOFF) {
                    v.loop_count = 0;
                } else if (((op.para[0] >> 24) & 1u) && (v.flags & (VF_PENDING_START | VF_SAMPLE_RUNNING)) == 0) {
                    v.loop_count = 0;
                } else {
                    v.mac_pc = op.para[1] & 0xFFFFu;
                }
            }
            break;
        }

        case 0x06: { // Goto
            uint32_t cnt = 0;
            if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                v.mac_base = m;
                v.mac_count = cnt;
                v.mac_pc = op.para[1] & 0xFFFFu;
            } else {
                synth_free_voice(e, voice_idx);
                return;
            }
            break;
        }

        case 0x07:                // WaitMs
            op.para[1] |= 0x100u; // set ms flag (bit 8)
            yielded = op_wait(e, v, op, now);
            break;

        case 0x08: { // PlayMacro
            int32_t key = static_cast<int32_t>(v.org_note) + static_cast<int8_t>((op.para[0] >> 8) & 0xFFu);
            key = clamp_i32(key, 0, 127);
            if (v.fx_flag)
                key |= 0x80;
            v.block = true;
            const int32_t child = macro_start(
                e, static_cast<uint16_t>(op.para[0] >> 16), static_cast<uint8_t>((op.para[1] >> 16) & 0xFFu),
                static_cast<uint8_t>((op.para[1] >> 24) & 0xFFu), v.alloc_id, static_cast<uint8_t>(key),
                static_cast<uint8_t>(v.volume >> 16), static_cast<uint8_t>(v.panning[0] >> 16), v.midi, v.midi_set,
                v.section, static_cast<uint16_t>(op.para[1] & 0xFFFFu), v.track, false, v.vgroup, v.studio,
                v.itd_mode == 0);
            v.block = false;
            if (child >= 0) {
                Voice& cv = e.voices[child];
                cv.public_vid = v.public_vid;
                v.last_child_vid = cv.public_vid;
                cv.parent = static_cast<int8_t>(voice_idx);
                if (v.child >= 0) {
                    cv.child = v.child;
                    e.voices[v.child].parent = static_cast<int8_t>(child);
                }
                v.child = static_cast<int8_t>(child);
                if (v.fx_flag) {
                    // Clone key FX MIDI controllers (vol, pan, reverb, pitch bend, doppler).
                    static constexpr uint8_t kClone[5] = {7, 10, 0x5B, 0x80, 0x84};
                    for (uint8_t cc : kClone)
                        synth_set_midi_ctrl14(e, cc, static_cast<uint8_t>(child), 0xFF,
                                              synth_get_midi_ctrl(e, cc, static_cast<uint8_t>(voice_idx), 0xFF));
                }
            } else {
                v.last_child_vid = kInvalidId;
            }
            break;
        }

        case 0x09: { // SendKeyOff
            const uint32_t match_id =
                (static_cast<uint32_t>(static_cast<uint8_t>(v.org_note + ((op.para[0] >> 8) & 0xFFu))) << 8) |
                (static_cast<uint32_t>(static_cast<uint16_t>(op.para[0] >> 16)) << 16);
            for (uint32_t k = 0; k < e.num_voices; ++k) {
                if (e.voices[k].active && e.voices[k].internal_id == (match_id | k))
                    macro_notify_keyoff(e, static_cast<int32_t>(k));
            }
            break;
        }

        case 0x0A: // IfModulation
            if (v.midi != 0xFF) {
                const uint8_t mod =
                    static_cast<uint8_t>(synth_eval_ctrl(e, &v, v.inp_modulation, v.midi, v.midi_set) >> 7);
                if (mod >= ((op.para[0] >> 8) & 0xFFu)) {
                    uint32_t cnt = 0;
                    if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                        v.mac_base = m;
                        v.mac_count = cnt;
                        v.mac_pc = op.para[1] & 0xFFFFu;
                    }
                }
            }
            break;

        case 0x0B: { // SetPianoPanning
            int32_t delta =
                (static_cast<int32_t>(v.cur_note) << 16) - (static_cast<int32_t>((op.para[0] >> 16) & 0xFFu) << 16);
            const int32_t scale = static_cast<int8_t>((op.para[0] >> 8) & 0xFFu);
            delta = (delta * scale) >> 7;
            delta += static_cast<int32_t>((op.para[0] >> 24) & 0xFFu) << 16;
            const auto clamped = static_cast<uint32_t>(clamp_i32(delta, 0, 0x7F0000));
            v.panning[0] = v.pan_target[0] = clamped;
            v.flags |= VF_PAN_DIRTY | VF_VOL_DIRTY;
            break;
        }

        case 0x0C: op_set_adsr(e, v, op); break;

        case 0x0D: { // ScaleVolume
            const uint32_t scale = (op.para[0] >> 8) & 0xFFu;
            const uint32_t base = ((op.para[1] >> 8) & 0xFFu) == 0 ? v.volume : v.org_volume;
            uint32_t nv = (base * scale) / 0x7Fu + (((op.para[0] >> 16) & 0xFFu) << 16);
            if (nv > 0x7F0000u)
                nv = 0x7F0000u;
            const auto curve = static_cast<uint16_t>(((op.para[0] >> 24) & 0xFFu) | ((op.para[1] & 0xFFu) << 8));
            v.volume = translate_volume_curve(e, nv, curve);
            v.flags |= VF_VOL_DIRTY;
            break;
        }

        case 0x0E: op_panning_setup(v, op, 0); break;
        case 0x0F: op_envelope(e, v, op, v.volume); break;

        case 0x10: { // StartSample
            const auto smp_id = static_cast<uint16_t>(op.para[0] >> 8);
            const SampleEntry* smp = bank_find_sample(e, smp_id);
            if (!smp)
                break;
            uint32_t off = 0;
            switch ((op.para[0] >> 24) & 0xFFu) {
            case 0: off = op.para[1]; break;
            case 1: off = ((0x7Fu - ((v.volume >> 16) & 0x7Fu)) * op.para[1]) / 0x7Fu; break;
            case 2: off = (((v.volume >> 16) & 0x7Fu) * op.para[1]) / 0x7Fu; break;
            default: off = 0; break;
            }
            if (smp->length > 0 && off >= smp->length)
                off = smp->length - 1u;
            v.smp_id = smp_id;
            v.smp_info = smp->info;
            v.smp_start_offset = off;
            if ((v.flags & VF_CUSTOM_ADSR) == 0)
                adsr_init_default(v.adsr);
            if ((v.flags & VF_CUSTOM_SRC) == 0) {
                v.src_type = 0;
                v.poly_bank = 1;
            }
            if (v.play_frq != -1)
                apply_set_pitch_from_frq(v);
            v.flags |= VF_PENDING_START | VF_PITCH_DIRTY | VF_VOL_DIRTY;
            v.flags &= ~VF_STOP_SAMPLE_PENDING;
            break;
        }

        case 0x11: // StopSample
            v.flags |= VF_STOP_SAMPLE_PENDING;
            v.flags &= ~VF_PENDING_START;
            break;

        case 0x12: // KeyOff
            v.flags |= VF_MACRO_KEYOFF_PENDING;
            break;

        case 0x13: // IfRandom
            if (static_cast<uint8_t>(next_rand(e)) >= ((op.para[0] >> 8) & 0xFFu)) {
                uint32_t cnt = 0;
                if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                    v.mac_base = m;
                    v.mac_count = cnt;
                    v.mac_pc = op.para[1] & 0xFFFFu;
                }
            }
            break;

        case 0x14: op_envelope(e, v, op, 0); break;
        case 0x15: op_panning_setup(v, op, 1); break;

        case 0x16: { // SetADSRFromCtrl
            const uint8_t c_at = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            const uint8_t c_dt = static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu);
            const uint8_t c_sl = static_cast<uint8_t>((op.para[0] >> 24) & 0xFFu);
            const uint8_t c_rt = static_cast<uint8_t>(op.para[1] & 0xFFu);
            const float s_scale = e.tables.vol_dls[synth_get_midi_ctrl(e, c_sl, v.midi, v.midi_set) >> 7];
            v.adsr.mode = 1;
            v.adsr.dls_attack_mode = 0;
            v.adsr.a_time =
                static_cast<uint16_t>(e.tables.midi_to_ms[synth_get_midi_ctrl(e, c_at, v.midi, v.midi_set) >> 7]);
            v.adsr.d_time =
                static_cast<uint16_t>(e.tables.midi_to_ms[synth_get_midi_ctrl(e, c_dt, v.midi, v.midi_set) >> 7]);
            v.adsr.s_level = static_cast<uint16_t>(
                193u - e.tables.scale2index[std::min<uint32_t>(static_cast<uint32_t>(1023.0f * s_scale), 1023u)]);
            v.adsr.r_time =
                static_cast<uint16_t>(e.tables.midi_to_ms[synth_get_midi_ctrl(e, c_rt, v.midi, v.midi_set) >> 7]);
            v.flags |= VF_CUSTOM_ADSR;
            break;
        }

        case 0x17: { // RandomKey
            uint8_t k1, k2;
            if (((op.para[1] >> 8) & 0xFFu) == 0) {
                k1 = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
                k2 = static_cast<uint8_t>((op.para[0] >> 24) & 0xFFu);
                if (k1 > k2)
                    std::swap(k1, k2);
            } else {
                k1 = static_cast<uint8_t>(clamp_i32(
                    static_cast<int32_t>(v.cur_note) - static_cast<int32_t>((op.para[0] >> 8) & 0xFFu), 0, 127));
                k2 = static_cast<uint8_t>(clamp_i32(
                    static_cast<int32_t>(v.cur_note) + static_cast<int32_t>((op.para[0] >> 24) & 0xFFu), 0, 127));
            }
            const int8_t det = (op.para[1] & 0xFFu) ? static_cast<int8_t>((next_rand(e) % 201u) - 100)
                                                    : static_cast<int8_t>((op.para[0] >> 16) & 0xFFu);
            v.cur_note = static_cast<uint16_t>((k1 + (next_rand(e) % (static_cast<uint32_t>(k2 - k1) + 1u))) & 0x7Fu);
            v.cur_detune = det;
            v.flags |= VF_PITCH_DIRTY;
            break;
        }

        case 0x18: { // AddKey
            int32_t n =
                ((op.para[0] >> 24) & 0xFFu) == 0 ? static_cast<int32_t>(v.cur_note) : static_cast<int32_t>(v.org_note);
            n += static_cast<int8_t>((op.para[0] >> 8) & 0xFFu);
            v.cur_note = static_cast<uint16_t>(clamp_i32(n, 0, 127));
            v.cur_detune = static_cast<int8_t>((op.para[0] >> 16) & 0xFFu);
            v.flags |= VF_PITCH_DIRTY;
            op.para[0] = 4u;
            yielded = op_wait(e, v, op, now);
            break;
        }

        case 0x19: { // SetKey
            v.cur_note = static_cast<uint16_t>((op.para[0] >> 8) & 0x7Fu);
            v.cur_detune = static_cast<int8_t>((op.para[0] >> 16) & 0xFFu);
            v.flags |= VF_PITCH_DIRTY;
            op.para[0] = 4u;
            yielded = op_wait(e, v, op, now);
            break;
        }

        case 0x1A: { // LastKey
            const int32_t n = static_cast<int32_t>(v.last_note) + static_cast<int8_t>((op.para[0] >> 8) & 0xFFu);
            v.cur_note = static_cast<uint16_t>(clamp_i32(n, 0, 127));
            v.cur_detune = static_cast<int8_t>((op.para[0] >> 16) & 0xFFu);
            v.flags |= VF_PITCH_DIRTY;
            op.para[0] = 4u;
            yielded = op_wait(e, v, op, now);
            break;
        }

        case 0x1B: { // Portamento
            v.port_type = static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu);
            v.port_duration = convert_time_units(e, v, op.para[1] >> 16, ((op.para[1] >> 8) & 1u) != 0);
            const uint8_t mode = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            if (mode == 0) {
                if (v.midi != 0xFF)
                    synth_set_midi_ctrl(e, 0x41, v.midi, v.midi_set, 0);
                v.flags &= ~VF_PORTAMENTO;
            } else if (mode == 1 ||
                       (mode == 2 && v.midi != 0xFF && synth_get_midi_ctrl(e, 0x41, v.midi, v.midi_set) > 0x1F80u)) {
                if (mode == 1 && v.midi != 0xFF)
                    synth_set_midi_ctrl(e, 0x41, v.midi, v.midi_set, 0x7F);
                if ((v.flags & VF_PORTAMENTO) == 0 && (v.flags & VF_PORTAMENTO_LEGATO) == 0) {
                    v.port_time = (v.port_type == 1 && (v.flags & VF_PORTAMENTO_INIT) == 0) ? 0u : v.port_duration;
                    v.port_cur_pitch = static_cast<uint32_t>(v.last_note) << 16;
                }
                v.flags |= VF_PORTAMENTO | VF_PITCH_DIRTY;
            }
            break;
        }

        case 0x1C: { // Vibrato
            if (((op.para[0] >> 24) & 3u) != 0)
                v.flags |= VF_VIBRATO_MOD;
            else
                v.flags &= ~VF_VIBRATO_MOD;
            const uint32_t per = convert_time_units(e, v, op.para[1] >> 16, ((op.para[1] >> 8) & 1u) != 0);
            if (per != 0) {
                v.flags |= VF_VIBRATO_ACTIVE | VF_PITCH_DIRTY;
                v.vib_period = per;
                int8_t hi = static_cast<int8_t>((op.para[0] >> 8) & 0xFFu);
                int8_t lo = static_cast<int8_t>((op.para[0] >> 16) & 0xFFu);
                if (hi < 0) {
                    v.vib_cent_range = static_cast<uint8_t>(lo < 0 ? -lo : lo);
                    v.vib_key_range = static_cast<uint8_t>(-hi);
                    v.vib_cur_time = per >> 1;
                } else {
                    if (lo < 0) {
                        if (hi == 0) {
                            v.vib_cent_range = static_cast<uint8_t>(-lo);
                            v.vib_cur_time = per >> 1;
                        } else {
                            v.vib_cent_range = static_cast<uint8_t>(100 - lo);
                            --hi;
                            v.vib_cur_time = 0;
                        }
                    } else {
                        v.vib_cent_range = static_cast<uint8_t>(lo);
                        v.vib_cur_time = 0;
                    }
                    v.vib_key_range = static_cast<uint8_t>(hi);
                }
            } else {
                v.flags &= ~VF_VIBRATO_ACTIVE;
            }
            break;
        }

        case 0x1D:
        case 0x1E: { // PitchSweep 0 / 1
            const uint32_t num = code - 0x1Du;
            v.sweep_off[num] = 0;
            v.sweep_num[num] = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            v.sweep_cnt[num] = static_cast<int32_t>(v.sweep_num[num]) << 16;
            const int32_t d = static_cast<int16_t>(op.para[0] >> 16);
            const int32_t pitch_d = d >= 0 ? static_cast<int32_t>(frq_to_pitch(static_cast<uint32_t>(d)))
                                           : -static_cast<int32_t>(frq_to_pitch(static_cast<uint32_t>(-d)));
            v.sweep_add[num] = pitch_d << 16;
            v.flags |= VF_PITCH_DIRTY;
            op.para[0] = 0u;
            yielded = op_wait(e, v, op, now);
            break;
        }

        case 0x1F: // SetPitch
            v.play_frq = static_cast<int32_t>((op.para[0] >> 8) | (op.para[1] & 0xFFu));
            if (v.smp_info != 0xFFFFFFFFu)
                apply_set_pitch_from_frq(v);
            break;

        case 0x20: op_set_pitch_adsr(e, v, op); break;

        case 0x21: { // ScaleVolumeDLS
            const uint16_t scale = static_cast<uint16_t>(op.para[0] >> 8);
            const uint32_t base = ((op.para[0] >> 24) & 0xFFu) == 0 ? v.volume : v.org_volume;
            uint32_t nv = ((base >> 5) * scale) >> 7;
            if (nv > 0x7F0000u)
                nv = 0x7F0000u;
            v.volume = nv;
            v.flags |= VF_VOL_DIRTY;
            break;
        }

        case 0x22: { // SetMod2Vibrato
            int16_t sc = static_cast<int16_t>(static_cast<int8_t>((op.para[0] >> 8) & 0xFFu) << 8);
            const int16_t c = static_cast<int16_t>(
                (static_cast<int16_t>(static_cast<int8_t>((op.para[0] >> 16) & 0xFFu)) << 8) / 100);
            v.vib_mod_add_scale = sc >= 0 ? static_cast<int16_t>(sc + c) : static_cast<int16_t>(sc - c);
            break;
        }

        case 0x23: // SetupTremolo
            v.tre_scale = static_cast<uint16_t>(op.para[0] >> 8);
            v.tre_mod_add_scale = static_cast<uint16_t>(op.para[1]);
            v.tre_cur_scale = 1.0f;
            v.flags |= VF_VOL_DIRTY;
            break;

        case 0x24: // Return
            if (v.call_depth > 0) {
                v.mac_base = v.call_stack[v.call_index].base;
                v.mac_count = v.call_stack[v.call_index].count;
                v.mac_pc = v.call_stack[v.call_index].pc;
                v.call_index = static_cast<uint8_t>((v.call_index - 1) & 3u);
                --v.call_depth;
            }
            break;

        case 0x25: { // Gosub
            uint32_t cnt = 0;
            if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                v.call_index = static_cast<uint8_t>((v.call_index + 1) & 3u);
                v.call_stack[v.call_index] = {v.mac_base, v.mac_count, v.mac_pc};
                if (++v.call_depth > 4)
                    v.call_depth = 4;
                v.mac_base = m;
                v.mac_count = cnt;
                v.mac_pc = op.para[1] & 0xFFFFu;
            } else {
                synth_free_voice(e, voice_idx);
                return;
            }
            break;
        }

        case 0x28: { // TrapEvent
            uint32_t cnt = 0;
            const uint8_t t = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            if (t < 3) {
                if (const MacroStep* m = bank_find_macro(e, static_cast<uint16_t>(op.para[0] >> 16), &cnt)) {
                    v.trap_base[t] = m;
                    v.trap_count[t] = cnt;
                    v.trap_pc[t] = op.para[1] & 0xFFFFu;
                    v.trap_any = true;
                    if (t == 0 && (v.flags & (VF_KEYOFF | VF_PEDAL_HOLD)) == (VF_KEYOFF | VF_PEDAL_HOLD))
                        v.flags |= VF_PEDAL_DEFERRED_KEYOFF;
                }
            }
            break;
        }

        case 0x29: { // UntrapEvent
            const uint8_t t = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            if (t < 3)
                v.trap_base[t] = nullptr;
            v.trap_any = (v.trap_base[0] != nullptr || v.trap_base[1] != nullptr || v.trap_base[2] != nullptr);
            break;
        }

        case 0x2A: { // SendMessage
            const uint8_t idx = static_cast<uint8_t>((op.para[1] >> 8) & 0x1Fu);
            const int32_t msg = idx < 16 ? v.local_vars[idx] : e.global_vars[idx - 16];
            if (((op.para[0] >> 8) & 0xFFu) == 0) {
                const auto mid = static_cast<uint16_t>(op.para[0] >> 16);
                if (mid != 0xFFFFu) {
                    for (uint32_t k = 0; k < e.num_voices; ++k) {
                        if (e.voices[k].active && e.voices[k].macro_id == mid)
                            macro_post_message(e, e.voices[k].public_vid, msg);
                    }
                }
            } else {
                const uint8_t vi = static_cast<uint8_t>(op.para[1] & 0x1Fu);
                const uint32_t target_vid = static_cast<uint32_t>(vi < 16 ? v.local_vars[vi] : e.global_vars[vi - 16]);
                macro_post_message(e, target_vid, msg);
            }
            break;
        }

        case 0x2B: { // GetMessage
            int32_t msg = 0;
            if (v.mesg_num > 0) {
                msg = v.mesg_queue[v.mesg_read];
                v.mesg_read = static_cast<uint8_t>((v.mesg_read + 1) & 3u);
                --v.mesg_num;
            }
            var_set32(e, v, false, static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu), msg);
            break;
        }

        case 0x2C: { // GetVID
            const uint32_t val = ((op.para[0] >> 16) & 0xFFu) == 0 ? v.public_vid : v.last_child_vid;
            var_set32(e, v, false, static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu), static_cast<int32_t>(val));
            break;
        }

        case 0x30: { // AddAgeCounter
            const int32_t a = static_cast<int32_t>(v.age >> 15) + static_cast<int16_t>(op.para[0] >> 16);
            v.age = a < 0 ? 0u : (a > 0xFFFF ? 0x7FFF8000u : static_cast<uint32_t>(a) << 15);
            break;
        }
        case 0x31: v.age = static_cast<uint32_t>(static_cast<uint16_t>(op.para[0] >> 16)) << 15; break;
        case 0x32: { // SendFlag
            const uint8_t idx = static_cast<uint8_t>((op.para[0] >> 8) & 0x0Fu);
            e.global_vars[idx] = static_cast<int32_t>((op.para[0] >> 16) & 0xFFu);
            break;
        }
        case 0x33:
            v.pb_upper_range = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            v.pb_lower_range = static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu);
            v.flags |= VF_PITCH_DIRTY;
            break;
        case 0x34:
            v.rev_vol_scale = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            v.rev_vol_offset = static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu);
            v.flags |= VF_VOL_DIRTY;
            break;
        case 0x35: v.flags |= VF_PITCHBEND_AFTER_KEYOFF; break;
        case 0x36: v.priority = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu); break;
        case 0x37: {
            const int32_t p = static_cast<int32_t>(v.priority) + static_cast<int16_t>(op.para[0] >> 16);
            v.priority = static_cast<uint8_t>(clamp_i32(p, 0, 255));
            break;
        }
        case 0x38: v.age_speed = op.para[1] != 0 ? static_cast<uint16_t>((v.age >> 8) / op.para[1]) : 0u; break;
        case 0x39: {
            const uint32_t a = (((v.volume >> 16) & 0xFFu) * (op.para[1] & 0xFFFFu) >> 7) + (op.para[0] >> 16);
            v.age = a > 60000u ? 0x75300000u : (a << 15);
            break;
        }

        case 0x40: op_select_source(e, v, v.inp_volume, op, 0x1u); break;
        case 0x41: op_select_source(e, v, v.inp_panning, op, 0x2u); break;
        case 0x42: op_select_source(e, v, v.inp_pitch_bend, op, 0x8u); break;
        case 0x43: op_select_source(e, v, v.inp_modulation, op, 0x20u); break;
        case 0x44: op_select_source(e, v, v.inp_pedal, op, 0x40u); break;
        case 0x45: op_select_source(e, v, v.inp_portamento, op, 0x80u); break;
        case 0x46: op_select_source(e, v, v.inp_reverb, op, 0x200u); break;
        case 0x47: op_select_source(e, v, v.inp_sur_panning, op, 0x4u); break;
        case 0x48: op_select_source(e, v, v.inp_doppler, op, 0x10u); break;
        case 0x49: op_select_source(e, v, v.inp_tremolo, op, 0x1000u); break;
        case 0x4A: op_select_source(e, v, v.inp_pre_aux_a, op, 0x100u); break;
        case 0x4B: op_select_source(e, v, v.inp_pre_aux_b, op, 0x400u); break;
        case 0x4C: op_select_source(e, v, v.inp_post_aux_b, op, 0x800u); break;
        case 0x4D: {
            const uint8_t ai = static_cast<uint8_t>((op.para[1] >> 24) & 3u);
            if (v.studio < kMaxStudios)
                op_select_source(e, v, e.inp_aux_a[v.studio][ai], op, 0x80000000u | (1u << ai));
            break;
        }
        case 0x4E: {
            const uint8_t bi = static_cast<uint8_t>((op.para[1] >> 24) & 3u);
            if (v.studio < kMaxStudios)
                op_select_source(e, v, e.inp_aux_b[v.studio][bi], op, 0x80000000u | (16u << bi));
            break;
        }

        case 0x50: { // SetupLFO
            const uint8_t n = static_cast<uint8_t>((op.para[0] >> 8) & 1u);
            const uint32_t per = static_cast<uint32_t>(static_cast<uint16_t>(op.para[0] >> 16)) << 8;
            if (v.lfo[n].period != 0)
                v.lfo[n].time = static_cast<uint32_t>(static_cast<uint16_t>(op.para[1])) << 8;
            v.lfo[n].period = per;
            break;
        }

        case 0x58: // ModeSelect
            v.vol_table = ((op.para[0] >> 8) & 0xFFu) ? 1u : 0u;
            v.itd_mode = ((op.para[0] >> 16) & 0xFFu) ? 0u : 1u;
            v.flags |= VF_VOL_DIRTY;
            break;

        case 0x59: { // SetKeyGroup
            v.key_group = 0;
            const uint8_t kg = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            const bool kill = ((op.para[0] >> 16) & 0xFFu) != 0;
            if (kg != 0) {
                for (uint32_t k = 0; k < e.num_voices; ++k) {
                    if (k != static_cast<uint32_t>(voice_idx) && e.voices[k].active && e.voices[k].key_group == kg) {
                        if (kill)
                            synth_kill_voice(e, static_cast<int32_t>(k));
                        else
                            macro_notify_keyoff(e, static_cast<int32_t>(k));
                    }
                }
                v.key_group = kg;
            }
            break;
        }

        case 0x5A: // SRCModeSelect
            v.src_type = static_cast<uint8_t>((op.para[0] >> 8) & 0xFFu);
            v.poly_bank = static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu);
            v.flags |= VF_CUSTOM_SRC;
            break;

        case 0x60:
        case 0x61:
        case 0x62:
        case 0x63:
        case 0x64: { // VarCalculation (+, -, *, /, +imm)
            const uint8_t vop = static_cast<uint8_t>(code - 0x60u);
            const int32_t s1 = static_cast<int16_t>(
                var_get32(e, v, ((op.para[0] >> 24) & 0xFFu) != 0, static_cast<uint8_t>(op.para[1] & 0xFFu)));
            const int32_t s2 = (vop == 4)
                                   ? static_cast<int16_t>(op.para[1] >> 8)
                                   : static_cast<int16_t>(var_get32(e, v, ((op.para[1] >> 8) & 0xFFu) != 0,
                                                                    static_cast<uint8_t>((op.para[1] >> 16) & 0xFFu)));
            int32_t res = 0;
            if (vop == 0 || vop == 4)
                res = s1 + s2;
            else if (vop == 1)
                res = s1 - s2;
            else if (vop == 2)
                res = s1 * s2;
            else if (vop == 3)
                res = s2 != 0 ? (s1 / s2) : 0;
            var_set32(e, v, ((op.para[0] >> 8) & 0xFFu) != 0, static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu),
                      clamp_i32(res, -0x8000, 0x7FFF));
            break;
        }

        case 0x65: // SetVarImmediate
            var_set32(e, v, ((op.para[0] >> 8) & 0xFFu) != 0, static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu),
                      static_cast<int16_t>(op.para[1] & 0xFFFFu));
            break;

        case 0x70:
        case 0x71: { // IfVarCompare (== / <)
            const int32_t a =
                var_get32(e, v, ((op.para[0] >> 8) & 0xFFu) != 0, static_cast<uint8_t>((op.para[0] >> 16) & 0xFFu));
            const int32_t b =
                var_get32(e, v, ((op.para[0] >> 24) & 0xFFu) != 0, static_cast<uint8_t>(op.para[1] & 0xFFu));
            bool cond = (code == 0x70) ? (a == b) : (a < b);
            if (((op.para[1] >> 8) & 0xFFu) != 0)
                cond = !cond;
            if (cond)
                v.mac_pc = (op.para[1] >> 16) & 0xFFFFu;
            break;
        }

        default: break;
        }

        if (yielded)
            break;
    }
}

} // namespace

int32_t macro_start(Engine& e, uint16_t macro_id, uint8_t prio, uint8_t max_voices, uint16_t alloc_id, uint8_t key,
                    uint8_t vol, uint8_t pan, uint8_t midi, uint8_t midi_set, uint8_t section, uint16_t step,
                    uint16_t track_id, bool new_vid, uint8_t vgroup, uint8_t studio, bool itd) {
    uint32_t step_count = 0;
    const MacroStep* macro = bank_find_macro(e, macro_id, &step_count);
    if (!macro || step_count == 0)
        return -1;

    const bool is_fx = (key & 0x80u) != 0;
    if (!is_fx && midi_set < kMaxMidiSets && midi < kMaxMidiChannels) {
        if (e.seq_midi_prio[midi_set][midi] != 0xFF)
            prio = e.seq_midi_prio[midi_set][midi];
    }

    const int32_t idx = synth_allocate_voice(e, prio, max_voices, alloc_id, is_fx);
    if (idx < 0)
        return -1;

    Voice& v = e.voices[idx];
    const sl_voice core_handle = v.core_voice;
    v = Voice{};
    v.core_voice = core_handle;
    v.active = true;
    v.macro_id = macro_id;
    v.alloc_id = alloc_id;
    v.priority = prio;
    v.age = 0x75300000u;
    v.age_speed = 0x400u;
    v.mac_base = macro;
    v.mac_count = step_count;
    v.mac_pc = step < step_count ? step : 0u;
    v.mac_state = MacroState::runnable;
    v.mac_start_time = e.clock_time;
    v.wait_time = e.clock_time;
    v.last_low_time = e.clock_time;
    v.vgroup = vgroup;
    v.studio = studio < e.num_studios ? studio : 0u;
    v.track = static_cast<uint8_t>(track_id);
    v.itd_mode = itd ? 0u : 1u;

    const uint8_t clean_key = key & 0x7Fu;
    v.org_note = clean_key;
    v.cur_note = clean_key;
    v.cur_detune = 0;
    v.volume = static_cast<uint32_t>(vol) << 16;
    v.org_volume = v.volume;
    v.panning[0] = v.pan_target[0] = static_cast<uint32_t>(pan) << 16;
    v.panning[1] = v.pan_target[1] = 0;
    v.rev_vol_scale = 128;

    if (is_fx) {
        v.fx_flag = 1;
        v.midi = static_cast<uint8_t>(idx);
        v.midi_set = 0xFF;
        v.section = 0;
        synth_reset_midi_ctrl(e, static_cast<uint8_t>(idx), 0xFF, true);
        v.pb_lower_range = v.pb_upper_range = e.fx_pb_range[idx];
        v.last_note = clean_key;
        e.fx_last_note[idx] = clean_key;
    } else {
        v.fx_flag = 0;
        v.midi = midi;
        v.midi_set = midi_set;
        v.section = section;
        if (midi_set < kMaxMidiSets && midi < kMaxMidiChannels) {
            v.pb_lower_range = v.pb_upper_range = e.midi_pb_range[midi_set][midi];
            const uint8_t ln = e.midi_last_note[midi_set][midi];
            v.last_note = ln != 0xFF ? ln : clean_key;
            e.midi_last_note[midi_set][midi] = clean_key;
        } else {
            v.pb_lower_range = v.pb_upper_range = 2;
            v.last_note = clean_key;
        }
    }

    synth_init_voice_ctrls(v);
    adsr_init_default(v.adsr);
    v.port_last_ctrl = v.midi != 0xFF ? synth_get_midi_ctrl(e, 65, v.midi, v.midi_set) : 0u;
    v.internal_id =
        static_cast<uint32_t>(idx) | (static_cast<uint32_t>(macro_id) << 16) | (static_cast<uint32_t>(clean_key) << 8);
    if (new_vid) {
        uint32_t vid = e.next_vid++;
        if (vid == kInvalidId)
            vid = e.next_vid++;
        v.public_vid = vid;
    }
    v.flags = VF_VOL_DIRTY | VF_PITCH_DIRTY | VF_PAN_DIRTY;

    e.active_voice_mask |= 1ull << idx;
    const uint32_t act = static_cast<uint32_t>(std::popcount(e.active_voice_mask | e.stream_slot_mask));
    e.stats.active_voices = act;
    if (act > e.stats.peak_voices)
        e.stats.peak_voices = act;

    return idx;
}

void macro_step_voice(Engine& e, int32_t voice_idx, uint64_t frame_end_time) {
    Voice& v = e.voices[voice_idx];
    uint64_t now = e.clock_time;
    // Allow multiple sub-frame waits (< 5 ms) to execute accurately at their exact millisecond within this frame!
    for (uint32_t iter = 0; iter < 6 && v.active; ++iter) {
        if (v.mac_state == MacroState::yielded) {
            if (v.wait_until > frame_end_time)
                break;
            now = std::max(now, v.wait_until);
            v.wait_time = v.wait_until;
            v.wait_until = 0;
            v.flags &= ~(VF_WAIT_KEYOFF | VF_WAIT_SAMPLE_END);
            v.mac_state = MacroState::runnable;
        }
        if (v.mac_state != MacroState::runnable)
            break;
        run_macro_burst(e, voice_idx, now);
    }
}

void macro_notify_sample_end(Engine& e, int32_t voice_idx) {
    Voice& v = e.voices[voice_idx];
    if (!v.active)
        return;
    if (v.mac_state == MacroState::yielded) {
        if (!execute_trap(v, 1) && (v.flags & VF_WAIT_SAMPLE_END)) {
            v.wait_until = 0;
            v.wait_time = e.clock_time;
            v.flags &= ~(VF_WAIT_KEYOFF | VF_WAIT_SAMPLE_END);
            v.mac_state = MacroState::runnable;
        }
    }
}

void macro_notify_keyoff(Engine& e, int32_t voice_idx) {
    Voice& v = e.voices[voice_idx];
    if (!v.active)
        return;
    v.flags |= VF_KEYOFF;
    if (v.mac_base != nullptr) {
        if ((v.flags & VF_PEDAL_HOLD) == 0) {
            if (!execute_trap(v, 0) && (v.flags & VF_WAIT_KEYOFF)) {
                v.wait_until = 0;
                v.wait_time = e.clock_time;
                v.flags &= ~(VF_WAIT_KEYOFF | VF_WAIT_SAMPLE_END);
                v.mac_state = MacroState::runnable;
            }
        } else {
            v.flags |= VF_PEDAL_DEFERRED_KEYOFF;
        }
    }
}

void macro_set_pedal(Engine& e, int32_t voice_idx, bool hold) {
    Voice& v = e.voices[voice_idx];
    if (!v.active)
        return;
    if (hold) {
        v.flags |= VF_PEDAL_HOLD;
        return;
    }
    if (v.mac_base != nullptr && (v.flags & VF_PEDAL_DEFERRED_KEYOFF)) {
        if (!execute_trap(v, 0) && (v.flags & VF_WAIT_KEYOFF)) {
            v.wait_until = 0;
            v.wait_time = e.clock_time;
            v.flags &= ~(VF_WAIT_KEYOFF | VF_WAIT_SAMPLE_END);
            v.mac_state = MacroState::runnable;
        }
    }
    v.flags &= ~(VF_PEDAL_HOLD | VF_PEDAL_DEFERRED_KEYOFF);
}

void macro_post_message(Engine& e, uint32_t vid, int32_t mesg) {
    if (vid == kInvalidId)
        return;
    uint64_t mask = e.active_voice_mask;
    while (mask) {
        const uint32_t i = static_cast<uint32_t>(std::countr_zero(mask));
        mask &= mask - 1;
        Voice& v = e.voices[i];
        if (v.public_vid == vid) {
            if (v.mesg_num < 4) {
                ++v.mesg_num;
                v.mesg_queue[v.mesg_write] = mesg;
                v.mesg_write = static_cast<uint8_t>((v.mesg_write + 1) & 3u);
                execute_trap(v, 2);
            }
            return;
        }
    }
}

} // namespace sonar::newsyx
