// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/sized.h>
#include <sonar/endian.h>
#include <sonar/kit.h>
#include <sonar/kit/jaudio/jaudio2.h>
#include <sonar/log.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

constexpr size_t kFrameSamples = SL_JAUDIO_DSP_FRAME_SAMPLES;
using FrameBuf = std::array<int32_t, kFrameSamples>;

// JAudio2 / Twilight Princess SEND_TABLE bus IDs:
// 0x0D00 = Main L, 0x0D60 = Main R, 0x0DC8 = Aux0 L, 0x0E28 = Aux0 R, 0x0E88 = Aux1 L, 0x0EE8 = Aux1 R,
// 0x0F40 = Surround L, 0x0FA0 = Surround R, 0x0B00 = Center, 0x0CA0 = LFE/Mod.
constexpr uint16_t kBusMainL = 0x0D00u;
constexpr uint16_t kBusMainR = 0x0D60u;
constexpr uint16_t kBusFx0L = 0x0DC8u;
constexpr uint16_t kBusFx0R = 0x0E28u;
constexpr uint16_t kBusFx1L = 0x0E88u;
constexpr uint16_t kBusFx1R = 0x0EE8u;
constexpr uint16_t kBusSurrL = 0x0F40u;
constexpr uint16_t kBusSurrR = 0x0FA0u;
constexpr uint16_t kBusCenter = 0x0B00u;

struct FxLineState {
    bool enabled = false;
    std::vector<int16_t> delay_l;
    std::vector<int16_t> delay_r;
    size_t cursor = 0;
    int16_t feedback = 0;
    int16_t wet = 0;
};

struct JAudio2State {
    bool started = false;
    bool registered = false;
    const uint8_t* aram = nullptr;
    uint32_t aram_size = 0;
    sl_jaudio_dsp_voice* voices = nullptr;
    uint32_t voice_count = 0;
    uint16_t mixer_level = 0x4000u; // 4.0 in 4.12 (JAudio2 default)
    std::array<int16_t, 256> resample_coeffs{};
    std::array<int16_t, 32> afc_coeffs{};
    std::array<int16_t, 256> patterns{};
    std::array<FxLineState, SL_JAUDIO2_MAX_FX_LINES> fx{};
};

JAudio2State g_ja2;

int16_t sat16(int64_t v) { return static_cast<int16_t>(std::clamp<int64_t>(v, INT16_MIN, INT16_MAX)); }

uint8_t read_aram(uint32_t addr) { return (addr < g_ja2.aram_size) ? g_ja2.aram[addr] : 0u; }

void decode_afc_block(const sl_jaudio_dsp_voice& v, int16_t out[16], int16_t& yn1, int16_t& yn2, uint32_t aram_addr,
                      bool hq) {
    const uint8_t hdr = read_aram(aram_addr);
    const int32_t scale = 1 << (11 + (hdr >> 4));
    const uint32_t idx = hdr & 0x0Fu;
    const int32_t c1 = g_ja2.afc_coeffs[idx * 2];
    const int32_t c2 = g_ja2.afc_coeffs[idx * 2 + 1];

    int16_t nibbles[16]{};
    if (hq) {
        // 9 bytes: 1 header + 8 data bytes (4-bit signed samples)
        for (int i = 0; i < 8; ++i) {
            const uint8_t b = read_aram(aram_addr + 1u + static_cast<uint32_t>(i));
            int8_t hi = static_cast<int8_t>(b & 0xF0u) >> 4;
            int8_t lo = static_cast<int8_t>(b << 4) >> 4;
            nibbles[i * 2] = static_cast<int16_t>(hi * 2048);
            nibbles[i * 2 + 1] = static_cast<int16_t>(lo * 2048);
        }
    } else {
        // 5 bytes: 1 header + 4 data bytes (2-bit signed samples)
        for (int i = 0; i < 4; ++i) {
            const uint8_t b = read_aram(aram_addr + 1u + static_cast<uint32_t>(i));
            for (int k = 0; k < 4; ++k) {
                int8_t s = static_cast<int8_t>(b << (k * 2)) >> 6;
                nibbles[i * 4 + k] = static_cast<int16_t>(s * 8192);
            }
        }
    }

    (void)v;
    for (int i = 0; i < 16; ++i) {
        int64_t sample = (static_cast<int64_t>(scale) * nibbles[i] + static_cast<int64_t>(c1) * yn1 +
                          static_cast<int64_t>(c2) * yn2) >>
                         11;
        int16_t clamped = sat16(sample);
        yn2 = yn1;
        yn1 = clamped;
        out[i] = clamped;
    }
}

void render_voice_samples(sl_jaudio_dsp_voice& v, std::array<int16_t, kFrameSamples>& out) {
    if (v.use_constant_sample) {
        out.fill(v.constant_sample);
        return;
    }

    if (v.reset) {
        v.position = 0;
        v.position_frac = 0;
        v.aram_address = v.base_address;
        v.remaining = v.end_position;
        v.afc_decoded_left = 0;
        v.end_reached = 0;
        std::memset(v.resample_history, 0, sizeof(v.resample_history));
        std::memset(v.afc_samples, 0, sizeof(v.afc_samples));
        std::memset(v.biquad_history, 0, sizeof(v.biquad_history));
        std::memset(v.low_pass_history, 0, sizeof(v.low_pass_history));
        v.reset = 0;
    }

    // Oscillator sources (0, 1, 3, 4, 7, 11, 12).
    if (v.source == SL_JAUDIO_DSP_SOURCE_SQUARE || v.source == SL_JAUDIO_DSP_SOURCE_SAW ||
        v.source == SL_JAUDIO_DSP_SOURCE_SQUARE_25) {
        uint32_t phase = static_cast<uint32_t>(v.position_frac) << 4;
        const uint32_t step = static_cast<uint32_t>(v.resampling_ratio) << 4;
        for (size_t i = 0; i < kFrameSamples; ++i) {
            if (v.source == SL_JAUDIO_DSP_SOURCE_SQUARE)
                out[i] = (phase & 0x8000u) ? 16384 : -16384;
            else if (v.source == SL_JAUDIO_DSP_SOURCE_SQUARE_25)
                out[i] = ((phase & 0xFFFFu) < 0x4000u) ? 16384 : -16384;
            else
                out[i] = static_cast<int16_t>((phase & 0xFFFFu) - 32768);
            phase = (phase + step) & 0xFFFFu;
        }
        v.position_frac = static_cast<uint16_t>(phase >> 4);
        v.constant_sample = out.back();
        return;
    }

    const bool is_afc_hq = (v.source == SL_JAUDIO_DSP_SOURCE_AFC_HQ);
    const bool is_afc_lq = (v.source == SL_JAUDIO_DSP_SOURCE_AFC_LQ);
    const bool is_pcm8 = (v.source == SL_JAUDIO_DSP_SOURCE_PCM8);
    const bool is_pcm16 = (v.source == SL_JAUDIO_DSP_SOURCE_PCM16);

    if (!is_afc_hq && !is_afc_lq && !is_pcm8 && !is_pcm16) {
        out.fill(0);
        return;
    }

    const uint32_t needed = (static_cast<uint32_t>(v.position_frac) +
                             static_cast<uint32_t>(v.resampling_ratio) * static_cast<uint32_t>(kFrameSamples)) >>
                            12;
    std::vector<int16_t> raw(4 + needed + 16, 0);
    std::memcpy(raw.data(), v.resample_history, 4 * sizeof(int16_t));

    uint32_t produced = 0;
    while (produced < needed) {
        if (v.remaining == 0) {
            if (v.looping && v.end_position > v.loop_position) {
                v.remaining = v.end_position - v.loop_position;
                v.position = v.loop_position;
                v.afc_decoded_left = 0;
                if (is_afc_hq || is_afc_lq) {
                    const uint32_t bpb = is_afc_hq ? 9u : 5u;
                    v.aram_address = v.base_address + (v.loop_position / 16u) * bpb;
                    v.afc_samples[15] = v.loop_yn1;
                    v.afc_samples[14] = v.loop_yn2;
                } else {
                    const uint32_t bps = is_pcm16 ? 2u : 1u;
                    v.aram_address = v.base_address + v.loop_position * bps;
                }
            } else {
                v.end_reached = 1;
                v.done = 1;
                break;
            }
        }

        if (is_afc_hq || is_afc_lq) {
            if (v.afc_decoded_left == 0) {
                int16_t yn1 = v.afc_samples[15];
                int16_t yn2 = v.afc_samples[14];
                decode_afc_block(v, v.afc_samples, yn1, yn2, v.aram_address, is_afc_hq);
                v.aram_address += is_afc_hq ? 9u : 5u;
                v.afc_decoded_left = 16;
            }
            const uint32_t take =
                std::min<uint32_t>({static_cast<uint32_t>(v.afc_decoded_left), v.remaining, needed - produced});
            const uint32_t start_idx = 16u - v.afc_decoded_left;
            for (uint32_t k = 0; k < take; ++k)
                raw[4 + produced + k] = v.afc_samples[start_idx + k];
            v.afc_decoded_left = static_cast<uint16_t>(v.afc_decoded_left - take);
            v.remaining -= take;
            v.position += take;
            produced += take;
        } else if (is_pcm16) {
            const uint8_t hi = read_aram(v.aram_address);
            const uint8_t lo = read_aram(v.aram_address + 1u);
            raw[4 + produced] = static_cast<int16_t>((static_cast<uint16_t>(hi) << 8) | lo);
            v.aram_address += 2u;
            --v.remaining;
            ++v.position;
            ++produced;
        } else {
            const int8_t s8 = static_cast<int8_t>(read_aram(v.aram_address));
            raw[4 + produced] = static_cast<int16_t>(static_cast<int16_t>(s8) << 8);
            ++v.aram_address;
            --v.remaining;
            ++v.position;
            ++produced;
        }
    }

    // 4-tap polyphase resampling using g_ja2.resample_coeffs (64 phases x 4 taps).
    uint32_t pos = v.position_frac;
    for (size_t i = 0; i < kFrameSamples; ++i) {
        const uint32_t whole = pos >> 12;
        const uint32_t phase = (pos >> 6) & 63u;
        const int16_t* c = &g_ja2.resample_coeffs[phase * 4u];
        int64_t acc = static_cast<int64_t>(raw[whole + 0]) * c[0] + static_cast<int64_t>(raw[whole + 1]) * c[1] +
                      static_cast<int64_t>(raw[whole + 2]) * c[2] + static_cast<int64_t>(raw[whole + 3]) * c[3];
        out[i] = sat16(acc >> 15);
        pos += v.resampling_ratio;
    }
    v.position_frac = static_cast<uint16_t>(pos & 0x0FFFu);
    const uint32_t consumed = pos >> 12;
    for (int i = 0; i < 4; ++i)
        v.resample_history[i] = raw[consumed + static_cast<uint32_t>(i)];

    // Optional IIR biquad filter (bit 5 of filter_mode).
    if ((v.filter_mode & 0x20u) != 0 && (v.biquad_coeffs[0] != 0x7FFF || v.biquad_coeffs[1] != 0 ||
                                         v.biquad_coeffs[2] != 0 || v.biquad_coeffs[3] != 0)) {
        int16_t x1 = v.biquad_history[0];
        int16_t x2 = v.biquad_history[1];
        int16_t y1 = v.biquad_history[2];
        int16_t y2 = v.biquad_history[3];
        const int32_t b0 = v.biquad_coeffs[0];
        const int32_t b1 = v.biquad_coeffs[1];
        const int32_t b2 = v.biquad_coeffs[2];
        const int32_t a1 = v.biquad_coeffs[3];
        for (size_t i = 0; i < kFrameSamples; ++i) {
            const int16_t x0 = out[i];
            int64_t y0 = (static_cast<int64_t>(b0) * x0 + static_cast<int64_t>(b1) * x1 +
                          static_cast<int64_t>(b2) * x2 + static_cast<int64_t>(a1) * y1) >>
                         14;
            int16_t s = sat16(y0);
            x2 = x1;
            x1 = x0;
            y2 = y1;
            y1 = s;
            out[i] = s;
        }
        v.biquad_history[0] = x1;
        v.biquad_history[1] = x2;
        v.biquad_history[2] = y1;
        v.biquad_history[3] = y2;
    }

    v.constant_sample = out.back();
}

void mix_with_ramp(FrameBuf& dst, const std::array<int16_t, kFrameSamples>& src, int16_t cur_vol, int16_t tgt_vol) {
    if (cur_vol == 0 && tgt_vol == 0)
        return;
    const int32_t delta = static_cast<int32_t>(tgt_vol) - static_cast<int32_t>(cur_vol);
    int32_t vol = static_cast<int32_t>(cur_vol) << 16;
    const int32_t step = (delta << 16) / static_cast<int32_t>(kFrameSamples);
    for (size_t i = 0; i < kFrameSamples; ++i) {
        dst[i] += ((vol >> 16) * static_cast<int32_t>(src[i])) >> 15;
        vol += step;
    }
}

void ja2_shutdown_cb(void*) { sl_jaudio2_shutdown(); }

} // namespace

extern "C" {

sl_result sl_jaudio2_init(const sl_jaudio2_desc* desc) {
    if (g_ja2.started)
        return SL_ERROR_ALREADY_INITIALIZED;
    sl_jaudio2_desc scratch{};
    if (!desc || !(desc = SL_SIZED_READ(sl_jaudio2_desc, desc, &scratch)) || !desc->aram || desc->aram_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;

    g_ja2 = JAudio2State{};
    g_ja2.aram = desc->aram;
    g_ja2.aram_size = desc->aram_size;
    g_ja2.started = true;

    // Default linear interpolation resample table until sl_jaudio2_set_up supplies DSPRES_FILTER.
    for (int p = 0; p < 64; ++p) {
        const float f = static_cast<float>(p) / 64.0f;
        g_ja2.resample_coeffs[static_cast<size_t>(p * 4 + 0)] = 0;
        g_ja2.resample_coeffs[static_cast<size_t>(p * 4 + 1)] = static_cast<int16_t>((1.0f - f) * 32767.0f);
        g_ja2.resample_coeffs[static_cast<size_t>(p * 4 + 2)] = static_cast<int16_t>(f * 32767.0f);
        g_ja2.resample_coeffs[static_cast<size_t>(p * 4 + 3)] = 0;
    }

    if (desc->register_kit) {
        sl_kit_desc kd{};
        kd.name = "jaudio2";
        kd.version = SL_VERSION_STRING;
        kd.description = "JAudio2 64-voice DSP microcode renderer";
        kd.flags = SL_KIT_FLAG_AUDIO;
        kd.on_shutdown = ja2_shutdown_cb;
        if (sl_kit_register(&kd) == SL_OK)
            g_ja2.registered = true;
    }
    return SL_OK;
}

void sl_jaudio2_shutdown(void) {
    if (!g_ja2.started)
        return;
    if (g_ja2.registered) {
        g_ja2.registered = false;
        (void)sl_kit_unregister("jaudio2");
    }
    g_ja2 = JAudio2State{};
}

sl_result sl_jaudio2_set_up(const sl_jaudio2_setup* setup) {
    if (!g_ja2.started)
        return SL_ERROR_NOT_INITIALIZED;
    sl_jaudio2_setup scratch{};
    if (!setup || !(setup = SL_SIZED_READ(sl_jaudio2_setup, setup, &scratch)) || !setup->resample_coeffs ||
        !setup->afc_coeffs || (setup->voice_count > 0 && !setup->voices)) {
        return SL_ERROR_INVALID_ARGUMENT;
    }
    g_ja2.voices = setup->voices;
    g_ja2.voice_count = setup->voice_count;
    std::copy_n(setup->resample_coeffs, g_ja2.resample_coeffs.size(), g_ja2.resample_coeffs.begin());
    std::copy_n(setup->afc_coeffs, g_ja2.afc_coeffs.size(), g_ja2.afc_coeffs.begin());
    if (setup->patterns)
        std::copy_n(setup->patterns, g_ja2.patterns.size(), g_ja2.patterns.begin());
    return SL_OK;
}

void sl_jaudio2_set_mixer_level(uint16_t level_4_12) { g_ja2.mixer_level = level_4_12; }

sl_result sl_jaudio2_set_fx_line(uint32_t index, const sl_jaudio2_fx_config* config) {
    if (!g_ja2.started)
        return SL_ERROR_NOT_INITIALIZED;
    if (index >= SL_JAUDIO2_MAX_FX_LINES || !config)
        return SL_ERROR_INVALID_ARGUMENT;
    auto& line = g_ja2.fx[index];
    line.enabled = config->enabled != 0 && config->delay_samples > 0;
    if (line.enabled) {
        line.delay_l.assign(config->delay_samples, 0);
        line.delay_r.assign(config->delay_samples, 0);
        line.cursor = 0;
        line.feedback = config->send_gain;
        line.wet = config->wet_gain;
    } else {
        line.delay_l.clear();
        line.delay_r.clear();
        line.cursor = 0;
    }
    return SL_OK;
}

void sl_jaudio2_render_frame(int16_t left[SL_JAUDIO_DSP_FRAME_SAMPLES], int16_t right[SL_JAUDIO_DSP_FRAME_SAMPLES]) {
    if (!left || !right)
        return;
    if (!g_ja2.started || !g_ja2.voices || g_ja2.voice_count == 0) {
        std::fill_n(left, kFrameSamples, int16_t{0});
        std::fill_n(right, kFrameSamples, int16_t{0});
        return;
    }

    FrameBuf main_l{};
    FrameBuf main_r{};
    FrameBuf fx0_l{};
    FrameBuf fx0_r{};
    FrameBuf fx1_l{};
    FrameBuf fx1_r{};

    for (uint32_t vi = 0; vi < g_ja2.voice_count; ++vi) {
        sl_jaudio_dsp_voice v{};
        std::memcpy(&v, &g_ja2.voices[vi], sizeof(v));
        if (!v.enabled || v.done)
            continue;

        std::array<int16_t, kFrameSamples> samples{};
        render_voice_samples(v, samples);

        if (v.use_dolby_volume) {
            // JAudio2 AutoMixer: pan is upper 8 bits [0..127] (64 = center).
            if (v.end_requested) {
                v.dolby_volume_target = static_cast<int16_t>(v.dolby_volume_current / 2);
                if (v.dolby_volume_target == 0)
                    v.done = 1;
            }
            const uint32_t pan = std::min<uint32_t>((v.dolby_position >> 8) & 0xFFu, 127u);
            const float r_ratio = static_cast<float>(pan) / 127.0f;
            const float l_ratio = 1.0f - r_ratio;
            const int16_t cur_l = static_cast<int16_t>(static_cast<float>(v.dolby_volume_current) * l_ratio);
            const int16_t tgt_l = static_cast<int16_t>(static_cast<float>(v.dolby_volume_target) * l_ratio);
            const int16_t cur_r = static_cast<int16_t>(static_cast<float>(v.dolby_volume_current) * r_ratio);
            const int16_t tgt_r = static_cast<int16_t>(static_cast<float>(v.dolby_volume_target) * r_ratio);
            mix_with_ramp(main_l, samples, cur_l, tgt_l);
            mix_with_ramp(main_r, samples, cur_r, tgt_r);
            if (v.dolby_reverb != 0) {
                const int16_t fx_vol = static_cast<int16_t>(
                    (static_cast<int32_t>(v.dolby_volume_target) * static_cast<int32_t>(v.dolby_reverb)) >> 15);
                mix_with_ramp(fx0_l, samples, fx_vol, fx_vol);
                mix_with_ramp(fx0_r, samples, fx_vol, fx_vol);
            }
            v.dolby_volume_current = v.dolby_volume_target;
        } else {
            if (v.end_requested) {
                bool all_mute = true;
                for (auto& m : v.mix) {
                    m.target_volume = static_cast<int16_t>(m.current_volume / 2);
                    all_mute &= (m.target_volume == 0);
                }
                if (all_mute)
                    v.done = 1;
            }
            for (auto& m : v.mix) {
                if (!m.bus)
                    continue;
                switch (m.bus) {
                case kBusMainL: mix_with_ramp(main_l, samples, m.current_volume, m.target_volume); break;
                case kBusMainR: mix_with_ramp(main_r, samples, m.current_volume, m.target_volume); break;
                case kBusSurrL:
                    mix_with_ramp(main_l, samples, static_cast<int16_t>(m.current_volume / 2),
                                  static_cast<int16_t>(m.target_volume / 2));
                    break;
                case kBusSurrR:
                    mix_with_ramp(main_r, samples, static_cast<int16_t>(m.current_volume / 2),
                                  static_cast<int16_t>(m.target_volume / 2));
                    break;
                case kBusCenter:
                    mix_with_ramp(main_l, samples, static_cast<int16_t>(m.current_volume / 2),
                                  static_cast<int16_t>(m.target_volume / 2));
                    mix_with_ramp(main_r, samples, static_cast<int16_t>(m.current_volume / 2),
                                  static_cast<int16_t>(m.target_volume / 2));
                    break;
                case kBusFx0L: mix_with_ramp(fx0_l, samples, m.current_volume, m.target_volume); break;
                case kBusFx0R: mix_with_ramp(fx0_r, samples, m.current_volume, m.target_volume); break;
                case kBusFx1L: mix_with_ramp(fx1_l, samples, m.current_volume, m.target_volume); break;
                case kBusFx1R: mix_with_ramp(fx1_r, samples, m.current_volume, m.target_volume); break;
                default: break;
                }
                m.current_volume = m.target_volume;
            }
        }

        // Write back the DSP's 0x100-byte status section to the game's TChannel block.
        std::memcpy(&g_ja2.voices[vi], &v, 0x100u);
    }

    // Apply simple FX delay lines 0 and 1 back into master L/R.
    auto apply_fx = [&](FxLineState& line, const FrameBuf& in_l, const FrameBuf& in_r) {
        if (!line.enabled || line.delay_l.empty())
            return;
        const size_t n = line.delay_l.size();
        for (size_t i = 0; i < kFrameSamples; ++i) {
            const int16_t dl = line.delay_l[line.cursor];
            const int16_t dr = line.delay_r[line.cursor];
            main_l[i] += (static_cast<int32_t>(dl) * line.wet) >> 15;
            main_r[i] += (static_cast<int32_t>(dr) * line.wet) >> 15;
            line.delay_l[line.cursor] = sat16(in_l[i] + ((static_cast<int64_t>(dl) * line.feedback) >> 15));
            line.delay_r[line.cursor] = sat16(in_r[i] + ((static_cast<int64_t>(dr) * line.feedback) >> 15));
            line.cursor = (line.cursor + 1u) % n;
        }
    };
    apply_fx(g_ja2.fx[0], fx0_l, fx0_r);
    apply_fx(g_ja2.fx[1], fx1_l, fx1_r);

    // Apply master 4.12 mixer level and saturate to int16.
    const int64_t gain = g_ja2.mixer_level;
    for (size_t i = 0; i < kFrameSamples; ++i) {
        left[i] = sat16((static_cast<int64_t>(main_l[i]) * gain) >> 12);
        right[i] = sat16((static_cast<int64_t>(main_r[i]) * gain) >> 12);
    }
}

void sl_jaudio2_render_interleaved(int16_t* out_interleaved, uint32_t subframes, int big_endian_out) {
    if (!out_interleaved || subframes == 0)
        return;
    int16_t l[kFrameSamples];
    int16_t r[kFrameSamples];
    for (uint32_t f = 0; f < subframes; ++f) {
        sl_jaudio2_render_frame(l, r);
        int16_t* dst = out_interleaved + static_cast<size_t>(f) * kFrameSamples * 2u;
        for (size_t i = 0; i < kFrameSamples; ++i) {
            if (big_endian_out) {
                sl_store_be16(&dst[i * 2 + 0], static_cast<uint16_t>(l[i]));
                sl_store_be16(&dst[i * 2 + 1], static_cast<uint16_t>(r[i]));
            } else {
                dst[i * 2 + 0] = l[i];
                dst[i * 2 + 1] = r[i];
            }
        }
    }
}

} // extern "C"
