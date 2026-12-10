// SPDX-License-Identifier: GPL-3.0-or-later
// MusyX 2.0 synthesizer, voice allocation/stealing, MIDI controller routing, volume/pan/surround/DPL2 math,
// and direct core audio voice driving.
#include "internal.hpp"

#include <sonar/log.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace sonar::newsyx {
namespace {

constexpr const char* kLogModule = "newsyx.synth";

// Initial MIDI controller cold-reset values (MIDI spec + MusyX defaults).
constexpr uint8_t kColdReset(uint32_t i) {
    if (i == 7 || i == 11 || i == 98 || i == 99 || i == 100 || i == 101)
        return 127;
    if (i == 10 || i == 128 || i == 132)
        return 64;
    return 0;
}

uint32_t ctz64(uint64_t x) { return static_cast<uint32_t>(std::countr_zero(x)); }

uint32_t popcnt64(uint64_t x) { return static_cast<uint32_t>(std::popcount(x)); }

int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---- Volume / Panning / Surround / DPL2 (MusyX hw_volconv semantics, fast single-precision) ---------------------

struct PanInfo {
    uint32_t pan_i, pan_im;
    uint32_t span_i, span_im;
    uint32_t rpan_i, rpan_im;
    float pan_f, pan_fm;
    float span_f, span_fm;
    float rpan_f, rpan_fm;
};

inline float pan_interp(const float tab[4], uint32_t idx, float frac) {
    const uint32_t i0 = idx < 3u ? idx : 3u;
    const uint32_t i1 = (idx + 1u) < 3u ? (idx + 1u) : 3u;
    return (1.0f - frac) * tab[i0] + frac * tab[i1];
}

inline float vol_curve(const float tab[129], float vol) {
    if (vol <= 0.0f)
        return 0.0f;
    if (vol >= 1.0f)
        return 1.0f;
    const float scaled = vol * 127.0f;
    const auto i = static_cast<uint32_t>(scaled);
    const float frac = scaled - static_cast<float>(i);
    const uint32_t idx = i < 127u ? i : 127u;
    return (1.0f - frac) * tab[idx] + frac * tab[idx + 1u];
}

inline void calc_bus_std(const float tab[129], float vol, const PanInfo& pi, float& vl, float& vr, float& vs) {
    if (vol <= 0.0f) {
        vl = vr = vs = 0.0f;
        return;
    }
    const float f = vol_curve(tab, vol);
    vs = f * pan_interp(kPanTab, pi.span_i, pi.span_f) * 0.7079f;
    const float front = f * pan_interp(kPanTab, pi.span_im, pi.span_fm);
    vr = front * pan_interp(kPanTab, pi.pan_i, pi.pan_f);
    vl = front * pan_interp(kPanTab, pi.pan_im, pi.pan_fm);
}

inline void calc_bus_dpl2(const float tab[129], float vol, const PanInfo& pi, float& fvl, float& fvr, float& rvl,
                          float& rvr) {
    if (vol <= 0.0f) {
        fvl = fvr = rvl = rvr = 0.0f;
        return;
    }
    const float v = vol_curve(tab, vol);
    const float rear = v * pan_interp(kPanTab, pi.span_i, pi.span_f);
    const float front = v * pan_interp(kPanTab, pi.span_im, pi.span_fm);
    fvr = front * pan_interp(kPanTab, pi.pan_i, pi.pan_f);
    fvl = front * pan_interp(kPanTab, pi.pan_im, pi.pan_fm);
    const uint32_t ri0 = pi.rpan_i < 3u ? pi.rpan_i : 3u;
    const uint32_t ri1 = (pi.rpan_i + 1u) < 3u ? (pi.rpan_i + 1u) : 3u;
    rvr = rear * ((1.0f - pi.rpan_f) * kPanTabDpl2[ri0] + pi.rpan_f * kPanTab[ri1]);
    const uint32_t rm0 = pi.rpan_im < 3u ? pi.rpan_im : 3u;
    const uint32_t rm1 = (pi.rpan_im + 1u) < 3u ? (pi.rpan_im + 1u) : 3u;
    rvl = rear * ((1.0f - pi.rpan_fm) * kPanTabDpl2[rm0] + pi.rpan_fm * kPanTab[rm1]);
}

inline void split_0_2(float x, uint32_t& out_i, float& out_f) {
    if (x <= 0.0f) {
        out_i = 0;
        out_f = 0.0f;
    } else if (x >= 2.0f) {
        out_i = 2;
        out_f = 0.0f;
    } else {
        out_i = static_cast<uint32_t>(x);
        out_f = x - static_cast<float>(out_i);
    }
}

// ---- Controller Destination Helpers -----------------------------------------------------------------------------

uint16_t get_dest_cached(const Engine& e, Voice& v, CtrlDest& dest, uint32_t bit) {
    if ((v.midi_dirty_flags & bit) == 0)
        return dest.cached_value;
    v.midi_dirty_flags &= ~bit;
    return synth_eval_ctrl(e, &v, dest, v.midi, v.midi_set);
}

// ---- Pitch & Sample Setup ---------------------------------------------------------------------------------------

uint32_t convert_cents_to_pitch(const Engine& e, const Voice& v, uint32_t ccents) {
    const auto note = static_cast<uint8_t>(std::min<uint32_t>(ccents >> 16, 127u));
    uint32_t cpitch = get_note_pitch(e, note, v.smp_info) << 16;
    const uint32_t detune = ccents & 0xFFFFu;
    if (detune != 0) {
        const uint32_t base = cpitch >> 16;
        const uint32_t up = static_cast<uint32_t>(pitch_up_one(static_cast<int32_t>(base))) & 0xFFFFu;
        cpitch += detune * (up - base);
    }
    return cpitch;
}

bool bind_voice_sample(Engine& e, Voice& v) {
    const SampleEntry* smp = bank_find_sample(e, v.smp_id);
    if (!smp || smp->byte_size == 0)
        return false;

    sl_voice_source src{};
    src.struct_size = sizeof src;
    if (smp->backing == SampleBacking::ram_slab) {
        src.data = smp->ram_ptr;
        src.size = smp->byte_size;
    } else {
        src.data = nullptr;
        src.size = smp->byte_size;
        src.read = bank_read_sample_bytes;
        src.read_user = reinterpret_cast<void*>(static_cast<uintptr_t>(smp->id));
    }

    uint32_t offset = v.smp_start_offset;
    if (smp->length > 0 && offset >= smp->length)
        offset = smp->length - 1u;

    switch (smp->comp_type) {
    case 0:
    case 4:
    case 5: {
        src.format = SL_VOICE_FORMAT_DSP_ADPCM;
        std::memcpy(src.coefs, smp->coefs, sizeof src.coefs);
        src.adpcm.pred_scale = smp->initial_ps;
        src.adpcm.yn1 = 0;
        src.adpcm.yn2 = 0;
        src.loop_adpcm.pred_scale = smp->loop_ps;
        src.loop_adpcm.yn1 = smp->loop_y1;
        src.loop_adpcm.yn2 = smp->loop_y0;
        src.stream = (smp->comp_type == 4 || smp->comp_type == 5) ? 1 : 0;

        const uint32_t max_nibble = smp->byte_size * 2u - 1u;
        src.current = 2u;
        if (smp->loop_length != 0) {
            src.looping = 1;
            const uint32_t lbn = smp->loop_offset / 14u;
            const uint32_t lbo = smp->loop_offset - lbn * 14u;
            src.loop = lbn * 16u + 2u + lbo;
            const uint32_t end_smp = smp->loop_offset + smp->loop_length - 1u;
            const uint32_t ebn = end_smp / 14u;
            const uint32_t ebo = end_smp - ebn * 14u;
            src.end = ebn * 16u + 2u + ebo;
        } else {
            src.looping = 0;
            const uint32_t end_smp = smp->length > 0 ? smp->length - 1u : 0u;
            const uint32_t ebn = end_smp / 14u;
            const uint32_t ebo = end_smp - ebn * 14u;
            src.loop = 0;
            src.end = ebn * 16u + 2u + ebo;
        }
        if (src.end > max_nibble)
            src.end = max_nibble;
        if ((src.end & 15u) < 2u && src.end >= 2u)
            src.end = (src.end & ~15u) - 1u;
        if (src.loop > max_nibble)
            src.loop = 2u;
        if (src.current > src.end)
            src.current = 2u;
        break;
    }
    case 1: {
        // DSP-ADPCM+ with per-block seek table
        src.format = SL_VOICE_FORMAT_DSP_ADPCM;
        std::memcpy(src.coefs, smp->coefs, sizeof src.coefs);
        const uint32_t blk = (offset + 13u) / 14u;
        if (smp->plus_blocks && blk < smp->plus_block_count) {
            src.adpcm.pred_scale = smp->plus_blocks[blk].ps;
            src.adpcm.yn1 = smp->plus_blocks[blk].y1;
            src.adpcm.yn2 = smp->plus_blocks[blk].y0;
        } else {
            src.adpcm.pred_scale = smp->initial_ps;
            src.adpcm.yn1 = 0;
            src.adpcm.yn2 = 0;
        }
        src.loop_adpcm.pred_scale = smp->loop_ps;
        src.loop_adpcm.yn1 = smp->loop_y1;
        src.loop_adpcm.yn2 = smp->loop_y0;
        const uint32_t max_nibble = smp->byte_size * 2u - 1u;
        src.current = blk * 16u + 2u;
        if (smp->loop_length != 0) {
            src.looping = 1;
            const uint32_t lbn = smp->loop_offset / 14u;
            const uint32_t lbo = smp->loop_offset - lbn * 14u;
            src.loop = lbn * 16u + 2u + lbo;
            const uint32_t end_smp = smp->loop_offset + smp->loop_length - 1u;
            const uint32_t ebn = end_smp / 14u;
            const uint32_t ebo = end_smp - ebn * 14u;
            src.end = ebn * 16u + 2u + ebo;
        } else {
            src.looping = 0;
            const uint32_t end_smp = smp->length > 0 ? smp->length - 1u : 0u;
            const uint32_t ebn = end_smp / 14u;
            const uint32_t ebo = end_smp - ebn * 14u;
            src.loop = 0;
            src.end = ebn * 16u + 2u + ebo;
        }
        if (src.end > max_nibble)
            src.end = max_nibble;
        if ((src.end & 15u) < 2u && src.end >= 2u)
            src.end = (src.end & ~15u) - 1u;
        if (src.current > src.end)
            src.current = 2u;
        break;
    }
    case 2: {
        // 16-bit big-endian PCM
        src.format = SL_VOICE_FORMAT_PCM16_BE;
        const uint32_t max_smp = smp->byte_size / 2u > 0 ? (smp->byte_size / 2u - 1u) : 0u;
        src.current = std::min(offset, max_smp);
        if (smp->loop_length != 0) {
            src.looping = 1;
            src.loop = std::min(smp->loop_offset, max_smp);
            src.end = std::min(smp->loop_offset + smp->loop_length - 1u, max_smp);
        } else {
            src.looping = 0;
            src.loop = 0;
            src.end = std::min(smp->length > 0 ? smp->length - 1u : 0u, max_smp);
        }
        if (src.current > src.end)
            src.current = 0;
        break;
    }
    case 3: {
        // 8-bit signed PCM
        src.format = SL_VOICE_FORMAT_PCM8;
        const uint32_t max_smp = smp->byte_size > 0 ? (smp->byte_size - 1u) : 0u;
        src.current = std::min(offset, max_smp);
        if (smp->loop_length != 0) {
            src.looping = 1;
            src.loop = std::min(smp->loop_offset, max_smp);
            src.end = std::min(smp->loop_offset + smp->loop_length - 1u, max_smp);
        } else {
            src.looping = 0;
            src.loop = 0;
            src.end = std::min(smp->length > 0 ? smp->length - 1u : 0u, max_smp);
        }
        if (src.current > src.end)
            src.current = 0;
        break;
    }
    default: return false;
    }

    const sl_result r = sl_voice_set_source(v.core_voice, &src);
    if (r != SL_OK) {
        note_voice_error(e, r, "set_source");
        return false;
    }
    return true;
}

void update_voice_pitch(Engine& e, Voice& v, uint32_t delta_time) {
    // 1. LFOs (only if period > 0)
    for (uint32_t j = 0; j < 2; ++j) {
        if (v.lfo[j].period == 0)
            continue;
        v.lfo[j].time += delta_time;
        const uint32_t div = v.lfo[j].period >> 8;
        const uint16_t angle = div != 0 ? static_cast<uint16_t>(((v.lfo[j].time % v.lfo[j].period) * 16u) / div) : 0u;
        v.lfo[j].value = e.tables.sin12(angle);
        if (v.lfo[j].value != v.lfo[j].last_value) {
            v.lfo[j].last_value = v.lfo[j].value;
            if (v.lfo_used[j]) {
                v.lfo_used[j] = 0;
                v.midi_dirty_flags |= 0x1FFFu;
            }
        }
    }

    // 2. Vibrato
    if ((v.flags & VF_VIBRATO_ACTIVE) && v.vib_period != 0) {
        v.vib_cur_time += delta_time;
        const uint32_t div = v.vib_period >> 8;
        const uint16_t angle = div != 0 ? static_cast<uint16_t>(((v.vib_cur_time % v.vib_period) * 16u) / div) : 0u;
        v.vib_cur_offset = e.tables.sin12(angle);
    }

    // 3. Pitch sweeps
    if (v.sweep_num[0] | v.sweep_num[1]) {
        const uint32_t cnt_delta = delta_time << 4;
        for (uint32_t j = 0; j < 2; ++j) {
            if (v.sweep_num[j] == 0)
                continue;
            v.sweep_cnt[j] -= static_cast<int32_t>(cnt_delta);
            if (v.sweep_cnt[j] <= 0) {
                v.sweep_cnt[j] = static_cast<int32_t>(v.sweep_num[j]) << 16;
                v.sweep_off[j] = 0;
            } else {
                v.sweep_off[j] += static_cast<uint32_t>((v.sweep_add[j] >> 12) * static_cast<int32_t>(delta_time));
            }
        }
    }

    // 4. Panning ramps
    for (uint32_t j = 0; j < 2; ++j) {
        if (v.panning[j] == v.pan_target[j])
            continue;
        if (v.pan_time[j] <= delta_time) {
            v.panning[j] = v.pan_target[j];
            v.pan_time[j] = 0;
        } else {
            v.pan_time[j] -= delta_time;
            const int32_t p =
                static_cast<int32_t>(v.pan_target[j]) - static_cast<int32_t>(v.pan_time[j] >> 8) * v.pan_delta[j];
            v.panning[j] = static_cast<uint32_t>(clamp_i32(p, 0, 0x7F0000));
        }
        v.flags |= VF_PAN_DIRTY;
    }

    // 5. Pitch ADSR
    if (v.flags & VF_PITCH_ADSR) {
        if (adsr_step_low_precision(v.pitch_adsr, e.tables))
            v.flags &= ~VF_PITCH_ADSR;
    }

    // 6. Compute final cents & pitch ratio
    int32_t ccents = static_cast<int32_t>(v.cur_note) * 65536 + (static_cast<int32_t>(v.cur_detune) * 65536) / 100;

    // Pitch bend
    int32_t pbend = v.pb_last;
    if ((v.flags & (VF_SAMPLE_RUNNING | VF_PENDING_START | VF_PITCHBEND_AFTER_KEYOFF)) != 0) {
        if (v.midi != 0xFF) {
            pbend = static_cast<int32_t>(get_dest_cached(e, v, v.inp_pitch_bend, 8u));
            v.pb_last = static_cast<uint16_t>(pbend);
        }
    }
    if (pbend != 0x2000) {
        const int32_t d = pbend - 0x2000;
        ccents += (d < 0 ? static_cast<int32_t>(v.pb_lower_range) : static_cast<int32_t>(v.pb_upper_range)) * d * 8;
    }

    // Vibrato modulation
    if (v.flags & VF_VIBRATO_ACTIVE) {
        const uint16_t mod = get_dest_cached(e, v, v.inp_modulation, 0x20u);
        int32_t vrange =
            static_cast<int32_t>(v.vib_key_range) * 256 + (static_cast<int32_t>(v.vib_cent_range) * 256) / 100;
        if (v.vib_mod_add_scale != 0)
            vrange += (static_cast<int32_t>(v.vib_mod_add_scale) * static_cast<int32_t>((mod >> 7) & 0x1FFu)) >> 7;
        const int32_t voff = (v.flags & VF_VIBRATO_MOD)
                                 ? ((v.vib_cur_offset * static_cast<int32_t>((mod >> 7) & 0x1FFu)) >> 7)
                                 : v.vib_cur_offset;
        ccents += (vrange * voff) >> 4;
    }

    // Portamento
    if (v.midi != 0xFF) {
        const uint16_t port = synth_get_midi_ctrl(e, 65, v.midi, v.midi_set);
        if (port != v.port_last_ctrl ||
            (v.flags & (VF_PORTAMENTO_LEGATO | VF_PORTAMENTO_INIT)) == VF_PORTAMENTO_LEGATO) {
            if (port <= 0x1F80u) {
                v.flags &= ~VF_PORTAMENTO;
            } else {
                if ((v.flags & VF_PORTAMENTO) == 0 && (v.flags & VF_PORTAMENTO_LEGATO) == 0) {
                    v.port_time = (v.port_type == 1 && (v.flags & VF_PORTAMENTO_INIT) == 0) ? 0u : v.port_duration;
                    v.port_cur_pitch = static_cast<uint32_t>(v.last_note) << 16;
                }
                v.flags |= VF_PORTAMENTO;
            }
            v.flags |= VF_PORTAMENTO_INIT;
            v.port_last_ctrl = port;
        }
    }
    if ((v.flags & VF_PORTAMENTO) && static_cast<int32_t>((v.port_duration - v.port_time) >> 8) > 0) {
        const uint32_t old_p = v.port_cur_pitch;
        const auto target_c = static_cast<uint32_t>(std::max<int32_t>(ccents, 0));
        v.port_cur_pitch += static_cast<uint32_t>(static_cast<int32_t>(delta_time) *
                                                  (static_cast<int32_t>(target_c - v.port_cur_pitch) >> 8) /
                                                  static_cast<int32_t>((v.port_duration - v.port_time) >> 8));
        if ((old_p < target_c && v.port_cur_pitch < target_c) || (old_p > target_c && v.port_cur_pitch > target_c)) {
            ccents = static_cast<int32_t>(v.port_cur_pitch);
            v.port_time += delta_time;
        } else {
            v.port_time = v.port_duration;
        }
    }

    if (v.flags & VF_PITCH_ADSR)
        ccents += (static_cast<int32_t>(v.pitch_adsr_range) * (v.pitch_adsr.current_vol >> 16)) >> 7;

    if (ccents < 0)
        ccents = 0;

    uint32_t cpitch = convert_cents_to_pitch(e, v, static_cast<uint32_t>(ccents));
    cpitch += v.sweep_off[0] + v.sweep_off[1];
    const uint16_t doppler = get_dest_cached(e, v, v.inp_doppler, 0x10u);
    uint32_t raw_pitch = ((cpitch >> 16) * doppler) >> 13;
    if (raw_pitch >= 0x4000u)
        raw_pitch = 0x3FFFu;

    if (static_cast<uint16_t>(raw_pitch) != v.cur_pitch_raw || (v.flags & VF_PITCH_DIRTY)) {
        v.cur_pitch_raw = static_cast<uint16_t>(raw_pitch);
        // MusyX raw pitch is 4.12 fixed point (0x1000 = 1.0x), DSP ratio is raw_pitch * 16 / 65536 = raw_pitch / 4096.
        const float pitch_ratio = static_cast<float>(raw_pitch) * (1.0f / 4096.0f);
        v.core_params.pitch = pitch_ratio > 64.0f ? 64.0f : pitch_ratio;
        v.flags |= VF_NEEDS_CORE_PUSH;
    }
    v.flags &= ~VF_PITCH_DIRTY;
}

bool is_voice_heard(const Engine& e, uint8_t studio_idx) {
    for (uint8_t s = 0; s < e.num_studios; ++s) {
        if (e.studios[s].active && e.studios[s].is_master)
            return s == studio_idx;
    }
    return studio_idx == 0;
}

void update_voice_volume_and_sends(Engine& e, Voice& v) {
    bool vol_update = (v.flags & VF_VOL_DIRTY) != 0;
    v.flags &= ~VF_VOL_DIRTY;

    // 1. Macro volume envelope (5 ms step)
    if (v.flags & VF_ENV_ACTIVE) {
        const int64_t next = static_cast<int64_t>(v.env_current) + static_cast<int64_t>(v.env_delta) * kFrameMs;
        if (v.env_delta < 0) {
            if (next <= static_cast<int64_t>(v.env_target)) {
                v.env_current = v.env_target;
                v.flags &= ~VF_ENV_ACTIVE;
            } else {
                v.env_current = static_cast<uint32_t>(next);
            }
        } else {
            if (next >= static_cast<int64_t>(v.env_target)) {
                v.env_current = v.env_target;
                v.flags &= ~VF_ENV_ACTIVE;
            } else {
                v.env_current = static_cast<uint32_t>(next);
            }
        }
        v.volume = v.env_current;
        vol_update = true;
    }

    // 2. Master volume fader scale
    const uint8_t vg = v.vgroup < kMaxFaders ? v.vgroup : 0;
    const MasterFader& mf = e.faders[vg];
    float fader_scale = mf.pause_vol * mf.volume * e.faders[v.fx_flag ? 22 : 21].volume;
    if (v.track != 0xFF && v.track < kMaxTracks)
        fader_scale *= static_cast<float>(e.track_volume[v.track]) * (1.0f / 127.0f);
    if (fader_scale != v.last_fader_scale) {
        v.last_fader_scale = fader_scale;
        vol_update = true;
    }

    // 3. Tremolo
    float voice_vol = static_cast<float>(v.volume) * (1.0f / (8192.0f * 1016.0f));
    if ((v.tre_scale | v.tre_mod_add_scale) != 0) {
        const uint16_t mod = get_dest_cached(e, v, v.inp_modulation, 0x20u);
        const uint16_t tre = get_dest_cached(e, v, v.inp_tremolo, 0x1000u);
        const float lfo =
            static_cast<float>(8192 - ((8192 - (static_cast<int16_t>(tre) - 8192)) >> 1)) * (1.0f / 8192.0f);
        const float mscale =
            1.0f - static_cast<float>(mod) * static_cast<float>(4096 - v.tre_mod_add_scale) * 1.490207e-08f;
        const float scale = static_cast<float>(v.tre_scale) * mscale * (1.0f / 4096.0f);
        if (v.tre_cur_scale < scale) {
            v.tre_cur_scale = std::min(v.tre_cur_scale + 0.2f, scale);
        } else if (v.tre_cur_scale > scale) {
            v.tre_cur_scale = std::max(v.tre_cur_scale - 0.2f, scale);
        }
        voice_vol *= 1.0f - lfo * (1.0f - v.tre_cur_scale);
        vol_update = true;
    }

    // 4. Pan & Surround Pan
    if ((e.output_flags & 1u) == 0) {
        if ((v.flags & VF_PAN_DIRTY) || (v.midi_dirty_flags & 0x6u) != 0) {
            v.flags &= ~VF_PAN_DIRTY;
            const int32_t pan_ctrl = static_cast<int32_t>(get_dest_cached(e, v, v.inp_panning, 0x2u)) - 8192;
            v.last_pan =
                static_cast<uint32_t>(clamp_i32(static_cast<int32_t>(v.panning[0]) + pan_ctrl * 512, 0, 0x7F0000));
            if ((e.output_flags & 2u) != 0) {
                const uint32_t sp =
                    v.panning[1] + static_cast<uint32_t>(get_dest_cached(e, v, v.inp_sur_panning, 0x4u)) * 512u;
                v.last_span = sp > 0x7F0000u ? 0x7F0000u : sp;
            } else {
                v.last_span = 0;
            }
            vol_update = true;
        } else if ((e.output_flags & 2u) == 0) {
            v.last_span = 0;
        }
    } else {
        v.last_pan = 0x400000u;
        v.last_span = 0;
        if (v.flags & VF_PAN_DIRTY) {
            v.flags &= ~VF_PAN_DIRTY;
            vol_update = true;
        }
    }

    if (!vol_update && (v.midi_dirty_flags & 0xF01u) == 0)
        return;

    const float pre_vol = voice_vol;
    const float post_vol =
        voice_vol * fader_scale * static_cast<float>(get_dest_cached(e, v, v.inp_volume, 0x1u)) * (1.0f / 16383.0f);
    const float auxa =
        (static_cast<float>(v.rev_vol_offset) * (1.0f / 127.0f)) +
        (pre_vol * static_cast<float>(get_dest_cached(e, v, v.inp_pre_aux_a, 0x100u)) * (1.0f / 16383.0f)) +
        (static_cast<float>(v.rev_vol_scale) * post_vol *
         static_cast<float>(get_dest_cached(e, v, v.inp_reverb, 0x200u)) * (1.0f / 16383.0f) * (1.0f / 127.0f));
    const float auxb =
        (pre_vol * static_cast<float>(get_dest_cached(e, v, v.inp_pre_aux_b, 0x400u)) * (1.0f / 16383.0f)) +
        (post_vol * static_cast<float>(get_dest_cached(e, v, v.inp_post_aux_b, 0x800u)) * (1.0f / 16383.0f));

    if (is_voice_heard(e, v.studio)) {
        const bool dpl2 = v.studio < kMaxStudios && e.studios[v.studio].type == 1;
        synth_calc_sends(e, v.vol_table, post_vol, v.last_pan, v.last_span, auxa, auxb, v.itd_mode == 0, dpl2,
                         v.core_params.sends);
    } else {
        std::memset(v.core_params.sends, 0, sizeof v.core_params.sends);
    }
    v.flags |= VF_NEEDS_CORE_PUSH;
}

// ---- Recursive Keymap / Layer Resolution ------------------------------------------------------------------------

int32_t start_layer(Engine& e, uint16_t layer_id, int32_t prio, uint8_t max_voices, uint16_t alloc_id, uint8_t key,
                    uint8_t vol, uint8_t pan, uint8_t midi, uint8_t midi_set, uint8_t section, uint16_t step,
                    uint16_t track_id, bool new_vid, uint8_t vgroup, uint8_t studio, bool itd, int depth);

int32_t start_keymap(Engine& e, uint16_t keymap_id, int32_t prio, uint8_t max_voices, uint16_t alloc_id, uint8_t key,
                     uint8_t vol, uint8_t pan, uint8_t midi, uint8_t midi_set, uint8_t section, uint16_t step,
                     uint16_t track_id, bool new_vid, uint8_t vgroup, uint8_t studio, bool itd, int depth) {
    if (depth > 8)
        return -1;
    uint32_t count = 0;
    const KeymapEntry* km = bank_find_keymap(e, keymap_id, &count);
    const uint8_t o = key & 0x7Fu;
    if (!km || o >= count)
        return -1;
    const KeymapEntry& ent = km[o];
    if (ent.id == 0xFFFFu || (ent.id & 0xC000u) == 0x4000u)
        return -1;

    uint8_t out_pan = pan;
    if ((ent.panning & 0x80u) == 0) {
        const uint8_t kp = (key < count) ? km[key].panning : ent.panning;
        const int32_t p = (static_cast<int32_t>(kp) - 0x40) + static_cast<int32_t>(pan);
        out_pan = static_cast<uint8_t>(clamp_i32(p, 0, 0x7F));
    } else {
        out_pan = 0x80;
    }

    const int32_t k = clamp_i32(static_cast<int32_t>(o) + ent.transpose, 0, 127);
    const auto out_key = static_cast<uint8_t>(static_cast<uint32_t>(k) | (key & 0x80u));
    const auto out_prio = static_cast<uint8_t>(clamp_i32(prio + ent.prio_offset, 0, 255));

    if ((ent.id & 0xC000u) == 0) {
        return macro_start(e, ent.id, out_prio, max_voices, alloc_id, out_key, vol, out_pan, midi, midi_set, section,
                           step, track_id, new_vid, vgroup, studio, itd);
    }
    return start_layer(e, ent.id, out_prio, max_voices, alloc_id, out_key, vol, out_pan, midi, midi_set, section, step,
                       track_id, new_vid, vgroup, studio, itd, depth + 1);
}

int32_t start_layer(Engine& e, uint16_t layer_id, int32_t prio, uint8_t max_voices, uint16_t alloc_id, uint8_t key,
                    uint8_t vol, uint8_t pan, uint8_t midi, uint8_t midi_set, uint8_t section, uint16_t step,
                    uint16_t track_id, bool new_vid, uint8_t vgroup, uint8_t studio, bool itd, int depth) {
    if (depth > 8)
        return -1;
    uint32_t count = 0;
    const LayerEntry* layers = bank_find_layer(e, layer_id, &count);
    if (!layers || count == 0)
        return -1;

    const uint8_t mkey = key & 0x7Fu;
    int32_t root_idx = -1;
    int32_t tail_idx = -1;

    for (uint32_t i = 0; i < count; ++i) {
        const LayerEntry& l = layers[i];
        if (l.id == 0xFFFFu || l.key_low > mkey || l.key_high < mkey)
            continue;
        const int32_t k = clamp_i32(static_cast<int32_t>(mkey) + l.transpose, 0, 127);
        const auto out_key = static_cast<uint8_t>(static_cast<uint32_t>(k) | (key & 0x80u));
        uint8_t out_pan;
        if ((l.panning & 0x80u) == 0) {
            out_pan = static_cast<uint8_t>(clamp_i32((static_cast<int32_t>(l.panning) - 0x40) + pan, 0, 0x7F));
        } else {
            out_pan = 0x80;
        }
        const auto out_vol = static_cast<uint8_t>((static_cast<uint32_t>(vol) * l.volume) / 0x7Fu);
        const auto out_prio = static_cast<uint8_t>(clamp_i32(prio + l.prio_offset, 0, 255));

        int32_t child_idx = -1;
        switch (l.id & 0xC000u) {
        case 0:
            child_idx = macro_start(e, l.id, out_prio, max_voices, alloc_id, out_key, out_vol, out_pan, midi, midi_set,
                                    section, step, track_id, false, vgroup, studio, itd);
            break;
        case 0x4000u:
            child_idx = start_keymap(e, l.id, out_prio, max_voices, alloc_id, out_key, out_vol, out_pan, midi, midi_set,
                                     section, step, track_id, false, vgroup, studio, itd, depth + 1);
            break;
        case 0x8000u:
            child_idx = start_layer(e, l.id, out_prio, max_voices, alloc_id, out_key, out_vol, out_pan, midi, midi_set,
                                    section, step, track_id, false, vgroup, studio, itd, depth + 1);
            break;
        default: break;
        }

        if (child_idx >= 0) {
            if (root_idx < 0) {
                root_idx = child_idx;
                if (new_vid) {
                    uint32_t vid = e.next_vid++;
                    if (vid == kInvalidId)
                        vid = e.next_vid++;
                    e.voices[root_idx].public_vid = vid;
                }
            } else {
                e.voices[tail_idx].child = static_cast<int8_t>(child_idx);
                e.voices[child_idx].parent = static_cast<int8_t>(tail_idx);
                e.voices[child_idx].public_vid = e.voices[root_idx].public_vid;
            }
            tail_idx = child_idx;
            while (e.voices[tail_idx].child >= 0) {
                e.voices[tail_idx].block = true;
                tail_idx = e.voices[tail_idx].child;
                e.voices[tail_idx].public_vid = e.voices[root_idx].public_vid;
            }
            e.voices[tail_idx].block = true;
        }
    }
    return root_idx;
}

int32_t find_voice_by_vid(const Engine& e, uint32_t vid) {
    if (vid == kInvalidId)
        return -1;
    uint64_t mask = e.active_voice_mask;
    while (mask) {
        const uint32_t i = ctz64(mask);
        mask &= mask - 1;
        if (e.voices[i].public_vid == vid && e.voices[i].parent < 0)
            return static_cast<int32_t>(i);
    }
    // Fallback: any voice in chain carrying this public_vid if root ended early.
    mask = e.active_voice_mask;
    while (mask) {
        const uint32_t i = ctz64(mask);
        mask &= mask - 1;
        if (e.voices[i].public_vid == vid)
            return static_cast<int32_t>(i);
    }
    return -1;
}

void setup_fader(Engine& e, uint32_t idx, uint8_t volume, uint32_t ltime, uint8_t seq_mode, uint32_t seq_id) {
    if (idx >= kMaxFaders)
        return;
    MasterFader& mf = e.faders[idx];
    mf.seq_mode = seq_mode;
    mf.seq_id = seq_id;
    const float tgt = static_cast<float>(volume) * (1.0f / 127.0f);
    if (ltime != 0) {
        mf.start = mf.volume;
        mf.target = tgt;
        mf.time = 1.0f;
        mf.delta_time = 1280.0f / static_cast<float>(ltime);
        e.active_fader_mask |= 1u << idx;
    } else {
        mf.volume = mf.target = tgt;
        e.active_fader_mask &= ~(1u << idx);
        if (seq_id != kInvalidId) {
            if (seq_mode == 1)
                seq_stop(e, seq_id);
            else if (seq_mode == 2)
                seq_pause(e, seq_id);
            else if (seq_mode == 3)
                seq_mute(e, seq_id, 0, 0);
        }
    }
}

} // namespace

// ---- Math & Helpers ---------------------------------------------------------------------------------------------

uint16_t next_rand(Engine& e) {
    e.rng_state = e.rng_state * 0xA8351D63u;
    return static_cast<uint16_t>(e.rng_state >> 6);
}

uint32_t frq_to_pitch(uint32_t frq) { return static_cast<uint32_t>(4096.0f * static_cast<float>(frq) / kMixRate); }

int32_t pitch_up_one(int32_t current) {
    return static_cast<int32_t>(1.0594631f * static_cast<float>(static_cast<uint16_t>(current)));
}

uint32_t get_note_pitch(const Engine& e, uint8_t note, uint32_t smp_info) {
    if (smp_info == 0xFFFFFFFFu)
        smp_info = 0x40005622u; // default base note 64, 22050 Hz
    const uint8_t base = static_cast<uint8_t>(smp_info >> 24);
    float v = static_cast<float>(smp_info & 0x00FFFFFFu);
    if (note != base) {
        const uint8_t diff = static_cast<uint8_t>(note > base ? (note - base) : (base - note));
        const uint8_t clamped = diff < 128u ? diff : 127u;
        v *= (note > base) ? e.tables.tone_up[clamped] : e.tables.tone_down[clamped];
    }
    return static_cast<uint32_t>(4096.0f * v / static_cast<float>(kMixRate));
}

void note_voice_error(Engine& e, sl_result r, const char* what) {
    ++e.stats.voice_errors;
    if (!e.voice_err_logged) {
        e.voice_err_logged = true;
        SL_ERROR(kLogModule, "core audio refused voice %s (%s); logged once", what, sl_result_string(r));
    }
}

void synth_calc_sends(const Engine& e, uint8_t vol_table, float vol, uint32_t pan, uint32_t span, float auxa,
                      float auxb, bool itd, bool dpl2, sl_voice_ramp out_sends[SL_VOICE_SEND_COUNT]) {
    std::memset(out_sends, 0, sizeof(sl_voice_ramp) * SL_VOICE_SEND_COUNT);
    const float* tab = vol_table == 0 ? e.tables.vol_musyx : e.tables.vol_dls;

    if (pan == 0x800000u) {
        pan = 0;
        span = 0x7F0000u;
    }
    pan = pan <= 0x10000u ? 0u : (pan - 0x10000u);
    span = span <= 0x10000u ? 0u : (span - 0x10000u);

    float p = static_cast<float>(pan) * 2.4220301e-07f;
    float sp = static_cast<float>(span) * 2.4220301e-07f;

    PanInfo pi{};
    if (dpl2) {
        split_0_2(p, pi.rpan_i, pi.rpan_f);
        split_0_2(2.0f - p, pi.rpan_im, pi.rpan_fm);
    }
    if (itd)
        p = (p - 1.0f) * 0.76604f + 1.0f;

    split_0_2(p, pi.pan_i, pi.pan_f);
    split_0_2(sp, pi.span_i, pi.span_f);
    split_0_2(2.0f - p, pi.pan_im, pi.pan_fm);
    split_0_2(2.0f - sp, pi.span_im, pi.span_fm);

    if (!dpl2) {
        calc_bus_std(tab, vol, pi, out_sends[SL_VOICE_SEND_MAIN_L].value, out_sends[SL_VOICE_SEND_MAIN_R].value,
                     out_sends[SL_VOICE_SEND_MAIN_S].value);
        calc_bus_std(tab, auxa, pi, out_sends[SL_VOICE_SEND_AUX_A_L].value, out_sends[SL_VOICE_SEND_AUX_A_R].value,
                     out_sends[SL_VOICE_SEND_AUX_A_S].value);
        calc_bus_std(tab, auxb, pi, out_sends[SL_VOICE_SEND_AUX_B_L].value, out_sends[SL_VOICE_SEND_AUX_B_R].value,
                     out_sends[SL_VOICE_SEND_AUX_B_S].value);
    } else {
        calc_bus_dpl2(tab, vol, pi, out_sends[SL_VOICE_SEND_MAIN_L].value, out_sends[SL_VOICE_SEND_MAIN_R].value,
                      out_sends[SL_VOICE_SEND_AUX_B_L].value, out_sends[SL_VOICE_SEND_AUX_B_R].value);
        calc_bus_std(tab, auxa, pi, out_sends[SL_VOICE_SEND_AUX_A_L].value, out_sends[SL_VOICE_SEND_AUX_A_R].value,
                     out_sends[SL_VOICE_SEND_AUX_A_S].value);
    }
}

// ---- MIDI Controller Routing ------------------------------------------------------------------------------------

void synth_reset_midi_ctrl(Engine& e, uint8_t midi, uint8_t midi_set, bool cold) {
    uint8_t* dst = nullptr;
    if (midi_set != 0xFF) {
        if (midi_set >= kMaxMidiSets || midi >= kMaxMidiChannels)
            return;
        dst = e.midi_ctrl[midi_set][midi];
        e.midi_last_note[midi_set][midi] = 0xFF;
        if (cold)
            e.midi_pb_range[midi_set][midi] = 2;
    } else {
        if (midi >= kMaxVoices)
            return;
        dst = e.fx_ctrl[midi];
        e.fx_last_note[midi] = 0xFF;
        if (cold)
            e.fx_pb_range[midi] = 2;
    }
    if (cold) {
        for (uint32_t i = 0; i < kMaxMidiCtrls; ++i)
            dst[i] = kColdReset(i);
    } else {
        dst[1] = 0;
        dst[11] = 127;
        dst[33] = 0;
        dst[43] = 127;
        dst[64] = dst[65] = dst[66] = dst[67] = dst[69] = 0;
        dst[128] = 64;
    }
}

void synth_set_midi_ctrl(Engine& e, uint8_t ctrl, uint8_t channel, uint8_t set, uint8_t value) {
    if (channel == 0xFF || ctrl >= kMaxMidiCtrls)
        return;
    const uint8_t v7 = value & 0x7Fu;
    if (set != 0xFF) {
        if (set >= kMaxMidiSets || channel >= kMaxMidiChannels)
            return;
        if (ctrl == 6) {
            const uint16_t rpn =
                static_cast<uint16_t>(e.midi_ctrl[set][channel][100] | (e.midi_ctrl[set][channel][101] << 8));
            if (rpn == 0) {
                const uint8_t range = value > 24 ? 24 : value;
                e.midi_pb_range[set][channel] = range;
                uint64_t mask = e.active_voice_mask;
                while (mask) {
                    const uint32_t i = ctz64(mask);
                    mask &= mask - 1;
                    if (e.voices[i].midi_set == set && e.voices[i].midi == channel) {
                        e.voices[i].pb_lower_range = range;
                        e.voices[i].pb_upper_range = range;
                        e.voices[i].flags |= VF_PITCH_DIRTY;
                    }
                }
            }
        }
        e.midi_ctrl[set][channel][ctrl] = v7;
        e.global_midi_dirty[set][channel] = 0xFFu;
        uint64_t mask = e.active_voice_mask;
        while (mask) {
            const uint32_t i = ctz64(mask);
            mask &= mask - 1;
            if (e.voices[i].midi_set == set && e.voices[i].midi == channel) {
                e.voices[i].midi_dirty_flags = 0x1FFFu;
                e.voices[i].flags |= VF_VOL_DIRTY | VF_PITCH_DIRTY | VF_PAN_DIRTY;
            }
        }
    } else {
        if (channel >= kMaxVoices)
            return;
        e.fx_ctrl[channel][ctrl] = v7;
        if (e.voices[channel].active && e.voices[channel].midi_set == 0xFF && e.voices[channel].midi == channel) {
            e.voices[channel].midi_dirty_flags = 0x1FFFu;
            e.voices[channel].flags |= VF_VOL_DIRTY | VF_PITCH_DIRTY | VF_PAN_DIRTY;
        }
    }
}

void synth_set_midi_ctrl14(Engine& e, uint8_t ctrl, uint8_t channel, uint8_t set, uint16_t value) {
    if (channel == 0xFF)
        return;
    if (ctrl < 64) {
        synth_set_midi_ctrl(e, ctrl & 31, channel, set, static_cast<uint8_t>(value >> 7));
        synth_set_midi_ctrl(e, static_cast<uint8_t>((ctrl & 31) + 32), channel, set,
                            static_cast<uint8_t>(value & 0x7F));
    } else if (ctrl == 128 || ctrl == 129 || ctrl == 132 || ctrl == 133) {
        synth_set_midi_ctrl(e, ctrl & 254, channel, set, static_cast<uint8_t>(value >> 7));
        synth_set_midi_ctrl(e, static_cast<uint8_t>((ctrl & 254) + 1), channel, set,
                            static_cast<uint8_t>(value & 0x7F));
    } else {
        synth_set_midi_ctrl(e, ctrl, channel, set, static_cast<uint8_t>(value >> 7));
    }
}

uint16_t synth_get_midi_ctrl(const Engine& e, uint8_t ctrl, uint8_t channel, uint8_t set) {
    if (channel == 0xFF || ctrl >= kMaxMidiCtrls)
        return 0;
    const uint8_t* tab = nullptr;
    if (set != 0xFF) {
        if (set >= kMaxMidiSets || channel >= kMaxMidiChannels)
            return 0;
        tab = e.midi_ctrl[set][channel];
    } else {
        if (channel >= kMaxVoices)
            return 0;
        tab = e.fx_ctrl[channel];
    }
    if (ctrl < 0x40)
        return static_cast<uint16_t>((tab[ctrl & 0x1F] << 7) | tab[(ctrl & 0x1F) + 0x20]);
    if (ctrl < 0x46)
        return tab[ctrl] < 0x40 ? 0u : 0x3FFFu;
    if (ctrl >= 0x60 && ctrl < 0x66)
        return 0;
    if (ctrl == 0x80 || ctrl == 0x81 || ctrl == 0x84 || ctrl == 0x85)
        return static_cast<uint16_t>((tab[ctrl & 0xFE] << 7) | tab[(ctrl & 0xFE) + 1]);
    return static_cast<uint16_t>(tab[ctrl] << 7);
}

uint8_t synth_translate_ex_ctrl(uint8_t ctrl) {
    switch (ctrl) {
    case 0x80: return 0x80;
    case 0x81: return 0x82;
    case 0x82: return 0xA0;
    case 0x83: return 0xA1;
    case 0x84: return 0x83;
    case 0x85: return 0x84;
    case 0x86: return 0xA2;
    case 0x87: return 0xA3;
    case 0x88: return 0xA4;
    default: return ctrl;
    }
}

uint16_t synth_get_ex_ctrl(const Engine& e, const Voice& v, uint8_t ctrl) {
    switch (synth_translate_ex_ctrl(ctrl)) {
    case 0xA0: return static_cast<uint16_t>(v.lfo[0].value * 2 + 0x2000);
    case 0xA1: return static_cast<uint16_t>(v.lfo[1].value * 2 + 0x2000);
    default: return v.midi != 0xFF ? synth_get_midi_ctrl(e, ctrl, v.midi, v.midi_set) : 0u;
    }
}

void synth_set_ex_ctrl(Engine& e, Voice& v, uint8_t ctrl, int16_t val) {
    const int32_t c = clamp_i32(val, 0, 0x3FFF);
    const uint8_t t = synth_translate_ex_ctrl(ctrl);
    if (t == 0xA0 || t == 0xA1)
        return;
    if (v.midi != 0xFF)
        synth_set_midi_ctrl14(e, ctrl, v.midi, v.midi_set, static_cast<uint16_t>(c));
}

void synth_init_voice_ctrls(Voice& v) {
    auto set1 = [](CtrlDest& d, uint8_t cc) {
        d.num_source = 1;
        d.source[0] = {cc, 0, 0x10000};
        d.cached_value = 0;
    };
    v.inp_volume.num_source = 2;
    v.inp_volume.source[0] = {7, 0, 0x10000};
    v.inp_volume.source[1] = {11, 2, 0x10000};
    v.inp_volume.cached_value = 0;

    set1(v.inp_panning, 10);
    set1(v.inp_sur_panning, 0x83);
    set1(v.inp_pitch_bend, 0x80);
    set1(v.inp_modulation, 1);
    set1(v.inp_pedal, 0x40);
    set1(v.inp_portamento, 0x41);
    v.inp_pre_aux_a.num_source = 0;
    set1(v.inp_reverb, 0x5B);
    v.inp_pre_aux_b.num_source = 0;
    set1(v.inp_post_aux_b, 0x5D);
    set1(v.inp_doppler, 0x84);
    v.inp_tremolo.num_source = 0;

    v.midi_dirty_flags = 0x1FFFu;
    v.lfo_used[0] = v.lfo_used[1] = 0;
    v.time_used = 0;
}

void synth_add_ctrl_source(CtrlDest& dest, uint8_t ctrl, int32_t scale, uint8_t comb, bool is_var) {
    if (comb == 0)
        dest.num_source = 0;
    if (dest.num_source >= 4)
        return;
    const uint8_t idx = dest.num_source++;
    if (!is_var)
        ctrl = synth_translate_ex_ctrl(ctrl);
    else
        comb |= 0x10;
    dest.source[idx].midi_ctrl = ctrl;
    dest.source[idx].combine = comb;
    dest.source[idx].scale = scale;
}

uint16_t synth_eval_ctrl(const Engine& e, Voice* v, CtrlDest& dest, uint8_t midi, uint8_t midi_set) {
    uint32_t value = 0;
    bool sign = false;
    for (uint8_t i = 0; i < dest.num_source; ++i) {
        const CtrlSource& s = dest.source[i];
        int32_t tmp = 0;
        bool is_signed_src = false;
        if (s.combine & 0x10) {
            const uint8_t vi = s.midi_ctrl & 0x1Fu;
            tmp = (v != nullptr) ? (vi < 16 ? v->local_vars[vi] : e.global_vars[vi - 16]) : 0;
            tmp = static_cast<int16_t>(tmp);
            is_signed_src = true;
        } else {
            const uint8_t ctrl = s.midi_ctrl;
            if (ctrl == 128 || ctrl == 1 || ctrl == 10 || ctrl == 160 || ctrl == 161 || ctrl == 131) {
                is_signed_src = true;
                if (ctrl == 160 || ctrl == 161) {
                    if (v) {
                        tmp = static_cast<int32_t>(v->lfo[ctrl - 160].value) << 1;
                        v->lfo_used[ctrl - 160] = 1;
                    }
                } else {
                    tmp = static_cast<int32_t>(synth_get_midi_ctrl(e, ctrl, midi, midi_set)) - 0x2000;
                }
            } else {
                switch (ctrl) {
                case 162: tmp = v ? static_cast<int32_t>(v->org_note) << 7 : 0; break;
                case 163: tmp = v ? static_cast<int32_t>(v->org_volume >> 9) : 0; break;
                case 164:
                    if (v) {
                        const uint64_t dt = (e.clock_time - v->mac_start_time) >> 8;
                        tmp = dt > 0x3FFFu ? 0x3FFF : static_cast<int32_t>(dt);
                        v->time_used = 1;
                    }
                    break;
                default: tmp = static_cast<int32_t>(synth_get_midi_ctrl(e, ctrl, midi, midi_set)); break;
                }
            }
        }

        if (is_signed_src) {
            tmp = static_cast<int32_t>((static_cast<int64_t>(tmp) * (s.scale >> 1)) >> 15);
            tmp = clamp_i32(tmp, -0x2000, 0x1FFF);
            switch (s.combine & 0xFu) {
            case 0:
                value = static_cast<uint32_t>(tmp + 0x2000);
                sign = true;
                break;
            case 1:
                if (sign)
                    value = static_cast<uint32_t>(
                        clamp_i32(static_cast<int32_t>(value) + tmp - 0x2000, -0x2000, 0x1FFF) + 0x2000);
                else
                    value = static_cast<uint32_t>(clamp_i32(static_cast<int32_t>(value) + tmp, 0, 0x3FFF));
                break;
            case 2: {
                const int32_t prod = sign ? ((static_cast<int32_t>(value) - 0x2000) * tmp) >> 13
                                          : (tmp * static_cast<int32_t>(value)) >> 13;
                sign = true;
                value = static_cast<uint32_t>(clamp_i32(prod, -0x2000, 0x1FFF) + 0x2000);
                break;
            }
            case 3:
                if (sign)
                    value = static_cast<uint32_t>(
                        clamp_i32((static_cast<int32_t>(value) - 0x2000) - tmp, -0x2000, 0x1FFF) + 0x2000);
                else
                    value = static_cast<uint32_t>(clamp_i32(static_cast<int32_t>(value) - tmp, 0, 0x3FFF));
                break;
            }
        } else {
            tmp = static_cast<int32_t>((static_cast<int64_t>(tmp) * (s.scale >> 1)) >> 15);
            if (tmp > 0x3FFF)
                tmp = 0x3FFF;
            if (tmp < 0)
                tmp = 0;
            switch (s.combine & 0xFu) {
            case 0:
                value = static_cast<uint32_t>(tmp);
                sign = false;
                break;
            case 1:
                if (sign)
                    value = static_cast<uint32_t>(
                        clamp_i32(static_cast<int32_t>(value) + tmp - 0x2000, -0x2000, 0x1FFF) + 0x2000);
                else
                    value = std::min<uint32_t>(value + static_cast<uint32_t>(tmp), 0x3FFFu);
                break;
            case 2:
                if (sign) {
                    const int32_t prod = (tmp * (static_cast<int32_t>(value) - 0x2000)) >> 14;
                    value = static_cast<uint32_t>(clamp_i32(prod, -0x2000, 0x1FFF) + 0x2000);
                } else {
                    value = std::min<uint32_t>((value * static_cast<uint32_t>(tmp)) >> 14, 0x3FFFu);
                }
                break;
            case 3:
                if (sign)
                    value = static_cast<uint32_t>(
                        clamp_i32((static_cast<int32_t>(value) - 0x2000) - tmp, -0x2000, 0x1FFF) + 0x2000);
                else
                    value = static_cast<uint32_t>(clamp_i32(static_cast<int32_t>(value) - tmp, 0, 0x3FFF));
                break;
            }
        }
    }
    dest.cached_value = static_cast<uint16_t>(value);
    return dest.cached_value;
}

// ---- Voice Pool Allocation & Lifecycle --------------------------------------------------------------------------

static void unlink_voice_chain(Engine& e, int32_t idx) {
    Voice& v = e.voices[idx];
    if (v.parent >= 0)
        e.voices[v.parent].child = v.child;
    if (v.child >= 0)
        e.voices[v.child].parent = v.parent;
    v.parent = -1;
    v.child = -1;
}

static void update_active_stats(Engine& e) {
    const uint32_t act = popcnt64(e.active_voice_mask) + popcnt64(e.stream_slot_mask);
    e.stats.active_voices = act;
    if (act > e.stats.peak_voices)
        e.stats.peak_voices = act;
}

int32_t synth_allocate_voice(Engine& e, uint8_t prio, uint8_t max_voices, uint16_t alloc_id, bool is_fx) {
    (void)is_fx;
    // 1. Enforce per-allocId maxVoices limit by stealing the lowest-priority/oldest voice of the same allocId.
    if (max_voices > 0) {
        uint32_t same_count = 0;
        int32_t oldest_same = -1;
        uint64_t oldest_score = UINT64_MAX;
        uint64_t mask = e.active_voice_mask;
        while (mask) {
            const uint32_t i = ctz64(mask);
            mask &= mask - 1;
            const Voice& v = e.voices[i];
            if (v.alloc_id == alloc_id) {
                ++same_count;
                if (!v.block) {
                    const uint64_t score = (static_cast<uint64_t>(v.priority) << 32) | v.age;
                    if (score < oldest_score) {
                        oldest_score = score;
                        oldest_same = static_cast<int32_t>(i);
                    }
                }
            }
        }
        if (same_count >= max_voices) {
            if (oldest_same >= 0) {
                ++e.stats.voice_steals;
                synth_kill_voice(e, oldest_same);
                return oldest_same;
            }
            return -1;
        }
    }

    // 2. Find a free voice slot.
    for (uint32_t i = 0; i < e.num_voices; ++i) {
        if (!e.voices[i].active && !e.voices[i].is_stream)
            return static_cast<int32_t>(i);
    }

    // 3. Steal lowest-priority/oldest unblocked synth voice whose priority <= requested prio.
    int32_t victim = -1;
    uint64_t victim_score = UINT64_MAX;
    uint64_t mask = e.active_voice_mask;
    while (mask) {
        const uint32_t i = ctz64(mask);
        mask &= mask - 1;
        const Voice& v = e.voices[i];
        if (v.block || v.priority > prio)
            continue;
        const uint64_t score = (static_cast<uint64_t>(v.priority) << 32) | v.age;
        if (score < victim_score) {
            victim_score = score;
            victim = static_cast<int32_t>(i);
        }
    }
    if (victim >= 0) {
        ++e.stats.voice_steals;
        synth_kill_voice(e, victim);
        return victim;
    }
    return -1;
}

int32_t synth_reserve_stream_voice(Engine& e, uint8_t prio) {
    // Prefer a free voice slot.
    for (uint32_t i = 0; i < e.num_voices; ++i) {
        if (!e.voices[i].active && !e.voices[i].is_stream) {
            e.voices[i].is_stream = true;
            e.voices[i].priority = prio;
            update_active_stats(e);
            return static_cast<int32_t>(i);
        }
    }
    // Otherwise steal a lower-or-equal priority synth voice.
    const int32_t v = synth_allocate_voice(e, prio, 0, 0xFFFFu, false);
    if (v >= 0) {
        e.voices[v].is_stream = true;
        e.voices[v].priority = prio;
        update_active_stats(e);
    }
    return v;
}

void synth_release_stream_voice(Engine& e, int32_t voice_idx) {
    if (voice_idx < 0 || static_cast<uint32_t>(voice_idx) >= e.num_voices)
        return;
    Voice& v = e.voices[voice_idx];
    if (v.core_voice.id != 0)
        (void)sl_voice_stop(v.core_voice);
    v.is_stream = false;
    v.active = false;
    v.flags = 0;
    update_active_stats(e);
}

void synth_free_voice(Engine& e, int32_t voice_idx) {
    if (voice_idx < 0 || static_cast<uint32_t>(voice_idx) >= e.num_voices)
        return;
    Voice& v = e.voices[voice_idx];
    unlink_voice_chain(e, voice_idx);
    if (v.core_voice.id != 0 && (v.flags & VF_SAMPLE_RUNNING))
        (void)sl_voice_stop(v.core_voice);
    v.active = false;
    v.block = false;
    v.mac_state = MacroState::stopped;
    v.mac_base = nullptr;
    v.mac_count = 0;
    v.public_vid = kInvalidId;
    v.internal_id = kInvalidId;
    v.flags = 0;
    e.active_voice_mask &= ~(1ull << voice_idx);
    update_active_stats(e);
}

void synth_kill_voice(Engine& e, int32_t voice_idx) { synth_free_voice(e, voice_idx); }

void synth_kill_voices_for_group(Engine& e, const GroupRecord& g) {
    if (g.macro_step_count == 0 || e.active_voice_mask == 0)
        return;
    const MacroStep* const begin = g.macro_steps;
    const MacroStep* const end = g.macro_steps + g.macro_step_count;
    uint64_t mask = e.active_voice_mask;
    while (mask) {
        const uint32_t i = ctz64(mask);
        mask &= mask - 1;
        const Voice& v = e.voices[i];
        bool uses = (v.mac_base >= begin && v.mac_base < end);
        for (uint32_t t = 0; !uses && t < 3; ++t) {
            if (v.trap_base[t] >= begin && v.trap_base[t] < end)
                uses = true;
        }
        if (uses)
            synth_kill_voice(e, static_cast<int32_t>(i));
    }
}

// ---- Synth Lifecycle & Frame Step -------------------------------------------------------------------------------

void synth_init(Engine& e) {
    e.active_voice_mask = 0;
    e.active_fader_mask = 0;
    e.pause_fader_mask = 0;
    e.clock_time = 0;
    e.rng_state = 1;
    e.next_vid = 1;
    e.output_flags = 0; // Stereo by default

    for (uint32_t i = 0; i < kMaxFaders; ++i) {
        e.faders[i] = MasterFader{};
        e.faders[i].volume = 1.0f;
        e.faders[i].target = 1.0f;
        e.faders[i].pause_vol = 1.0f;
        e.faders[i].pause_target = 1.0f;
        // MusyX vGroup types: 0..20 = music/sfx groups, 21 = master music (type 0), 22 = master sfx (type 1)
        if (i == 21)
            e.faders[i].type = 0;
        else if (i == 22)
            e.faders[i].type = 1;
        else
            e.faders[i].type = (i < 16) ? 0 : 1;
    }
    std::memset(e.track_volume, 127, sizeof e.track_volume);
    std::memset(e.global_vars, 0, sizeof e.global_vars);
    for (uint32_t s = 0; s < 9; ++s) {
        for (uint32_t sec = 0; sec < 16; ++sec)
            e.ticks_per_second[s][sec] = (120u << 3) * 0x600u / 240u; // 120 BPM default
    }
    for (uint32_t s = 0; s < kMaxMidiSets; ++s) {
        for (uint32_t ch = 0; ch < kMaxMidiChannels; ++ch) {
            synth_reset_midi_ctrl(e, static_cast<uint8_t>(ch), static_cast<uint8_t>(s), true);
            e.seq_midi_prio[s][ch] = 0xFF;
            e.global_midi_dirty[s][ch] = 0xFF;
        }
    }
    for (uint32_t i = 0; i < kMaxVoices; ++i) {
        synth_reset_midi_ctrl(e, static_cast<uint8_t>(i), 0xFF, true);
        const sl_voice existing = e.voices[i].core_voice;
        e.voices[i] = Voice{};
        e.voices[i].core_voice = existing;
    }
    for (uint32_t s = 0; s < kMaxStudios; ++s) {
        for (uint32_t k = 0; k < 4; ++k) {
            e.inp_aux_a[s][k] = CtrlDest{};
            e.inp_aux_b[s][k] = CtrlDest{};
        }
    }
}

void synth_shutdown(Engine& e) {
    for (uint32_t i = 0; i < kMaxVoices; ++i) {
        if (e.voices[i].core_voice.id != 0) {
            sl_voice_destroy(e.voices[i].core_voice);
            e.voices[i].core_voice = {};
        }
        e.voices[i].active = false;
        e.voices[i].is_stream = false;
    }
    e.active_voice_mask = 0;
    e.active_fader_mask = 0;
    e.pause_fader_mask = 0;
    e.stats.active_voices = 0;
}

void synth_step_frame(Engine& e) {
    const uint64_t frame_end = e.clock_time + kFrameTimeUnits;

    // 1. Step active master volume faders (O(popcount), skipped when 0).
    uint32_t fmask = e.active_fader_mask | e.pause_fader_mask;
    while (fmask) {
        const uint32_t i = ctz64(fmask);
        const uint32_t bit = 1u << i;
        fmask &= ~bit;
        MasterFader& mf = e.faders[i];
        if (e.active_fader_mask & bit) {
            mf.volume = mf.target - mf.time * (mf.target - mf.start);
            mf.time -= mf.delta_time;
            if (mf.time <= 0.0f) {
                mf.volume = mf.target;
                e.active_fader_mask &= ~bit;
                if (mf.seq_id != kInvalidId) {
                    if (mf.seq_mode == 1)
                        seq_stop(e, mf.seq_id);
                    else if (mf.seq_mode == 2)
                        seq_pause(e, mf.seq_id);
                    else if (mf.seq_mode == 3)
                        seq_mute(e, mf.seq_id, 0, 0);
                }
            }
        }
        if (e.pause_fader_mask & bit) {
            mf.pause_vol = mf.pause_target - mf.pause_time * (mf.pause_target - mf.pause_start);
            mf.pause_time -= mf.pause_delta_time;
            if (mf.pause_time <= 0.0f) {
                mf.pause_vol = mf.pause_target;
                e.pause_fader_mask &= ~bit;
            }
        }
    }

    // 2. Step ONLY active synth voices (O(active_voices), zero work when idle!).
    uint64_t vmask = e.active_voice_mask;
    while (vmask) {
        const uint32_t i = ctz64(vmask);
        vmask &= vmask - 1;
        Voice& v = e.voices[i];
        if (!v.active)
            continue;

        // 2a. Detect natural sample end from core audio (only when actually playing!).
        if (v.flags & VF_SAMPLE_RUNNING) {
            sl_voice_state st{};
            st.struct_size = sizeof st;
            if (sl_voice_get_state(v.core_voice, &st) == SL_OK && st.running == 0) {
                v.flags &= ~VF_SAMPLE_RUNNING;
                macro_notify_sample_end(e, static_cast<int32_t>(i));
                if (!v.active)
                    continue;
            }
        }

        // 2b. Step macro VM if runnable or its timed wait expires in this 5 ms frame.
        if (v.mac_state == MacroState::runnable || (v.mac_state == MacroState::yielded && v.wait_until <= frame_end)) {
            macro_step_voice(e, static_cast<int32_t>(i), frame_end);
            if (!v.active)
                continue;
        }

        // 2c. Apply pending sample stop (hwBreak).
        if (v.flags & VF_STOP_SAMPLE_PENDING) {
            v.flags &= ~VF_STOP_SAMPLE_PENDING;
            if (v.flags & VF_SAMPLE_RUNNING) {
                (void)sl_voice_stop(v.core_voice);
                v.flags &= ~VF_SAMPLE_RUNNING;
            }
        }

        // 2d. Apply pending pedal state & keyoff.
        if (v.inp_pedal.num_source > 0 && (v.midi_dirty_flags & 0x40u)) {
            const bool hold = get_dest_cached(e, v, v.inp_pedal, 0x40u) > 0x1F80u;
            macro_set_pedal(e, static_cast<int32_t>(i), hold);
            if (!v.active)
                continue;
        }

        // 2e. Apply pending sample start.
        bool just_started = false;
        if (v.flags & VF_PENDING_START) {
            v.flags &= ~VF_PENDING_START;
            if (!bind_voice_sample(e, v)) {
                macro_notify_sample_end(e, static_cast<int32_t>(i));
                if (!v.active)
                    continue;
            } else {
                if (adsr_setup(v.adsr, e.tables)) {
                    // Instant-zero ADSR: sample finishes immediately.
                    macro_notify_sample_end(e, static_cast<int32_t>(i));
                    if (!v.active)
                        continue;
                } else {
                    v.flags |= VF_SAMPLE_RUNNING | VF_VOL_DIRTY | VF_PITCH_DIRTY | VF_PAN_DIRTY | VF_NEEDS_CORE_PUSH;
                    v.core_params.struct_size = sizeof v.core_params;
                    switch (v.src_type) {
                    case 0:
                        v.core_params.interpolation = SL_VOICE_INTERPOLATION_POLYPHASE;
                        v.core_params.polyphase_bank = v.poly_bank <= 3 ? v.poly_bank : 1;
                        break;
                    case 1: v.core_params.interpolation = SL_VOICE_INTERPOLATION_LINEAR; break;
                    default: v.core_params.interpolation = SL_VOICE_INTERPOLATION_NONE; break;
                    }
                    just_started = true;
                }
            }
        }

        // 2f. Apply pending key-off to ADSR (when pedal is not held).
        if ((v.flags & VF_MACRO_KEYOFF_PENDING) && (v.flags & VF_PEDAL_HOLD) == 0) {
            v.flags &= ~VF_MACRO_KEYOFF_PENDING;
            if (v.flags & VF_SAMPLE_RUNNING) {
                if (adsr_release(v.adsr, e.tables)) {
                    (void)sl_voice_stop(v.core_voice);
                    v.flags &= ~VF_SAMPLE_RUNNING;
                    macro_notify_sample_end(e, static_cast<int32_t>(i));
                    if (!v.active)
                        continue;
                }
            }
            if ((v.flags & VF_PITCH_ADSR) && adsr_release(v.pitch_adsr, e.tables))
                v.flags &= ~VF_PITCH_ADSR;
        }

        // 2g. Update pitch/modulation (at 15 ms low-precision cadence or immediately when dirty).
        const bool has_continuous_mod = (v.lfo[0].period | v.lfo[1].period | v.sweep_num[0] | v.sweep_num[1]) != 0 ||
                                        v.panning[0] != v.pan_target[0] || v.panning[1] != v.pan_target[1] ||
                                        (v.flags & (VF_VIBRATO_ACTIVE | VF_PORTAMENTO | VF_PITCH_ADSR)) != 0;
        if (just_started || (v.flags & VF_PITCH_DIRTY) || (v.midi_dirty_flags & 0x38u) != 0 ||
            (has_continuous_mod && v.low_prec_countdown == 0)) {
            const uint32_t dt = static_cast<uint32_t>(frame_end - v.last_low_time);
            v.last_low_time = frame_end;
            update_voice_pitch(e, v, dt);
            v.low_prec_countdown = 2; // next low-precision update in 3 frames (15 ms)
        } else if (v.low_prec_countdown > 0) {
            --v.low_prec_countdown;
        }

        // 2h. Update volume, panning, sends, and ADSR ramp -> push to core ONLY when dirty!
        if (v.flags & VF_SAMPLE_RUNNING) {
            update_voice_volume_and_sends(e, v);

            float adsr_start = 0.0f;
            float adsr_end = 0.0f;
            const bool adsr_done = adsr_step_ms(v.adsr, kFrameMs, e.tables, adsr_start, adsr_end);
            const float adsr_delta = (adsr_end - adsr_start) * (1.0f / static_cast<float>(kFrameSamples));
            if (v.core_params.volume.value != adsr_start || v.core_params.volume.delta != adsr_delta) {
                v.core_params.volume.value = adsr_start;
                v.core_params.volume.delta = adsr_delta;
                v.flags |= VF_NEEDS_CORE_PUSH;
            }

            if (v.flags & VF_NEEDS_CORE_PUSH) {
                v.flags &= ~VF_NEEDS_CORE_PUSH;
                const sl_result r = sl_voice_set_params(v.core_voice, &v.core_params);
                if (r != SL_OK)
                    note_voice_error(e, r, "set_params");
            }
            if (just_started) {
                const sl_result r = sl_voice_start(v.core_voice);
                if (r != SL_OK) {
                    note_voice_error(e, r, "start");
                    v.flags &= ~VF_SAMPLE_RUNNING;
                }
            }
            if (adsr_done) {
                // Let the final release ramp finish on this frame; mark to stop after or stop immediately if silent.
                if (adsr_start <= 0.0f) {
                    (void)sl_voice_stop(v.core_voice);
                    v.flags &= ~VF_SAMPLE_RUNNING;
                    macro_notify_sample_end(e, static_cast<int32_t>(i));
                    if (!v.active)
                        continue;
                }
            }
        }

        // 2i. Time-used MIDI input invalidation & age decay.
        if (v.time_used) {
            v.time_used = 0;
            v.midi_dirty_flags = 0x1FFFu;
        }
        if (v.age > 0 && v.age_speed > 0) {
            const uint32_t dec = static_cast<uint32_t>(v.age_speed) * kFrameTimeUnits;
            v.age = (v.age > dec) ? (v.age - dec) : 0u;
        }

        // 2j. Auto-free voice when both macro and sample have finished.
        if (v.mac_state == MacroState::stopped && (v.flags & (VF_SAMPLE_RUNNING | VF_PENDING_START)) == 0)
            synth_free_voice(e, static_cast<int32_t>(i));
    }

    e.clock_time = frame_end;
}

// ---- Public Synth Operations ------------------------------------------------------------------------------------

uint32_t synth_fx_start(Engine& e, uint16_t fx_id, uint8_t vol, uint8_t pan, uint8_t studio,
                        const sl_newsyx_parameter_info* para) {
    if (!e.initialized)
        return kInvalidId;
    const FxEntry* fx = bank_find_fx(e, fx_id);
    if (!fx)
        return kInvalidId;
    if (vol == 0xFF)
        vol = fx->volume;
    if (pan == 0xFF)
        pan = fx->panning;
    if (studio >= e.num_studios)
        studio = 0;

    const uint8_t key = static_cast<uint8_t>(fx->key | 0x80u);
    int32_t root = -1;
    switch (fx->macro & 0xC000u) {
    case 0:
        root = macro_start(e, fx->macro, fx->priority, fx->max_voices, fx->macro, key, vol, pan, 0xFF, 0xFF, 0, 0, 0xFF,
                           true, fx->vgroup, studio, false);
        break;
    case 0x4000u:
        root = start_keymap(e, fx->macro, fx->priority, fx->max_voices, fx->macro, key, vol, pan, 0xFF, 0xFF, 0, 0,
                            0xFF, true, fx->vgroup, studio, false, 0);
        break;
    case 0x8000u:
        root = start_layer(e, fx->macro, fx->priority, fx->max_voices, fx->macro, key, vol, pan, 0xFF, 0xFF, 0, 0, 0xFF,
                           true, fx->vgroup, studio, false, 0);
        break;
    default: break;
    }

    if (root < 0)
        return kInvalidId;

    // Unblock all voices allocated in a layer chain.
    for (int32_t idx = root; idx >= 0; idx = e.voices[idx].child)
        e.voices[idx].block = false;

    const uint32_t vid = e.voices[root].public_vid;
    if (para && para->para_array) {
        for (uint8_t i = 0; i < para->num_para; ++i) {
            const uint8_t c = para->para_array[i].ctrl;
            if (c < 0x40 || c == 0x80 || c == 0x84)
                synth_fx_ctrl14(e, vid, c, para->para_array[i].para_data.value14);
            else
                synth_fx_ctrl(e, vid, c, para->para_array[i].para_data.value7);
        }
    }
    return vid;
}

uint32_t synth_fx_check(const Engine& e, uint32_t vid) {
    if (!e.initialized || vid == kInvalidId)
        return kInvalidId;
    return find_voice_by_vid(e, vid) >= 0 ? vid : kInvalidId;
}

int32_t synth_fx_ctrl(Engine& e, uint32_t vid, uint8_t ctrl, uint8_t value) {
    if (!e.initialized || vid == kInvalidId)
        return 0;
    int32_t idx = find_voice_by_vid(e, vid);
    if (idx < 0)
        return 0;
    int32_t found = 0;
    while (idx >= 0) {
        Voice& v = e.voices[idx];
        synth_set_midi_ctrl(e, ctrl, static_cast<uint8_t>(idx), v.midi_set, value);
        found = 1;
        idx = v.child;
    }
    return found;
}

int32_t synth_fx_ctrl14(Engine& e, uint32_t vid, uint8_t ctrl, uint16_t value) {
    if (!e.initialized || vid == kInvalidId)
        return 0;
    int32_t idx = find_voice_by_vid(e, vid);
    if (idx < 0)
        return 0;
    int32_t found = 0;
    while (idx >= 0) {
        Voice& v = e.voices[idx];
        synth_set_midi_ctrl14(e, ctrl, static_cast<uint8_t>(idx), v.midi_set, value);
        found = 1;
        idx = v.child;
    }
    return found;
}

int32_t synth_fx_key_off(Engine& e, uint32_t vid) {
    if (!e.initialized || vid == kInvalidId)
        return 0;
    int32_t idx = find_voice_by_vid(e, vid);
    if (idx < 0)
        return 0;
    int32_t found = 0;
    while (idx >= 0) {
        const int32_t next = e.voices[idx].child;
        macro_notify_keyoff(e, idx);
        found = 1;
        idx = next;
    }
    return found;
}

void synth_set_volume(Engine& e, uint8_t volume, uint16_t time_ms, uint8_t vgroup, uint8_t seq_mode, uint32_t seq_id) {
    if (!e.initialized)
        return;
    const uint32_t ltime = static_cast<uint32_t>(time_ms) << 8;
    switch (vgroup) {
    case 0xFF:
        for (uint32_t i = 0; i < kMaxFaders; ++i)
            if (e.faders[i].type == 0 || e.faders[i].type == 1)
                setup_fader(e, i, volume, ltime, seq_mode, kInvalidId);
        return;
    case 0xFC:
        for (uint32_t i = 0; i < kMaxFaders; ++i)
            if (e.faders[i].type == 2 || e.faders[i].type == 3)
                setup_fader(e, i, volume, ltime, seq_mode, kInvalidId);
        return;
    case 0xFA:
    case 0xFB:
    case 0xFD:
    case 0xFE: {
        const uint8_t target_type = (vgroup == 0xFA) ? 2u : (vgroup == 0xFB) ? 3u : (vgroup == 0xFD) ? 0u : 1u;
        for (uint32_t i = 0; i < kMaxFaders; ++i)
            if (e.faders[i].type == target_type)
                setup_fader(e, i, volume, ltime, seq_mode, kInvalidId);
        return;
    }
    default: setup_fader(e, vgroup, volume, ltime, seq_mode, seq_id); return;
    }
}

void synth_set_output_mode(Engine& e, int32_t mode) {
    const uint32_t old = e.output_flags;
    switch (mode) {
    case 0: e.output_flags = (old | 1u) & ~2u; break;  // Mono
    case 1: e.output_flags = (old & ~1u) & ~2u; break; // Stereo
    case 2: e.output_flags = (old & ~1u) | 2u; break;  // Surround
    default: break;
    }
    if (e.output_flags != old) {
        uint64_t mask = e.active_voice_mask;
        while (mask) {
            const uint32_t i = ctz64(mask);
            mask &= mask - 1;
            e.voices[i].flags |= VF_PAN_DIRTY | VF_VOL_DIRTY;
        }
        stream_output_mode_changed(e);
    }
}

} // namespace sonar::newsyx
