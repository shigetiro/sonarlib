// SPDX-License-Identifier: GPL-3.0-or-later
// The light JAudio DSP microcode's renderer (dsp.h). Adapted from Dolphin (https://github.com/dolphin-emu/dolphin,
// commit 833d8c05, GPL-2.0-or-later, copyright 2008 Dolphin Emulator Project): the Zelda microcode's audio renderer
// in Source/Core/Core/HW/DSPHLE/UCodes/Zelda.cpp, for the flags Dolphin gives CRC 0x4BE6A5CB. The arithmetic is
// Dolphin's, its 32-bit sums wrapping as Dolphin's do on the hosts it runs on. Where Dolphin would read past a table
// or ARAM, or spin on a loop with no samples, the kit reads silence instead.
#include <sonar/log.h>
#include <sonar/base/sized.h>
#include <sonar/kit/jaudio/dsp.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>

namespace {

constexpr const char* log_module = "jaudio";
constexpr size_t frame_samples = SL_JAUDIO_DSP_FRAME_SAMPLES;
using Buffer = std::array<int16_t, frame_samples>;

static_assert(sizeof(sl_jaudio_dsp_voice) == 0x180);
static_assert(offsetof(sl_jaudio_dsp_voice, mix) == 0x010);
static_assert(offsetof(sl_jaudio_dsp_voice, dolby_position) == 0x050);
static_assert(offsetof(sl_jaudio_dsp_voice, position_frac) == 0x060);
static_assert(offsetof(sl_jaudio_dsp_voice, position) == 0x068);
static_assert(offsetof(sl_jaudio_dsp_voice, aram_address) == 0x070);
static_assert(offsetof(sl_jaudio_dsp_voice, resample_history) == 0x078);
static_assert(offsetof(sl_jaudio_dsp_voice, biquad_history) == 0x0A8);
static_assert(offsetof(sl_jaudio_dsp_voice, afc_samples) == 0x0B0);
static_assert(offsetof(sl_jaudio_dsp_voice, low_pass_history) == 0x0D0);
static_assert(offsetof(sl_jaudio_dsp_voice, source) == 0x100);
static_assert(offsetof(sl_jaudio_dsp_voice, loop_position) == 0x110);
static_assert(offsetof(sl_jaudio_dsp_voice, fir_coeffs) == 0x120);
static_assert(offsetof(sl_jaudio_dsp_voice, low_pass_coeff) == 0x150);

// The part of a block the microcode writes back.
constexpr size_t written_bytes = 0x100;

// The microcode's mixing buffers, by their address in its memory. Only the first two are heard.
constexpr uint16_t bus_ids[] = {
    SL_JAUDIO_DSP_BUS_LEFT,
    SL_JAUDIO_DSP_BUS_RIGHT,
    0x0F40,
    0x0CA0,
    0x0E80,
    0x0EE0,
    0x0C00,
    0x0C50,
    0x0DC0,
    0x0E20,
    0x09A0,
    0x0FA0,
    0x0B00,
};
constexpr size_t bus_count = sizeof bus_ids / sizeof bus_ids[0];
constexpr size_t front_left = 0, front_right = 1, back_left = 2, back_right = 3;

// Source samples for one frame: four of history, then up to 0x500 for a ratio of 16, which AFC rounds up to whole
// blocks, and a fraction that may hold more than a fraction.
constexpr size_t raw_capacity = 4 + 0x500 + 0x20;

struct Kit {
    bool started = false;
    const uint8_t* aram = nullptr;
    uint32_t aram_size = 0;
    sl_jaudio_dsp_voice* voices = nullptr;
    uint32_t voice_count = 0;
    std::array<int16_t, 256> resample_coeffs{};
    std::array<int16_t, 256> patterns{};
    std::array<int16_t, 32> afc_coeffs{};
    std::array<Buffer, bus_count> buses{};
    uint32_t reported_sources = 0; // one warning per unrendered source
};

Kit kit;

int16_t saturate16(int64_t v) { return static_cast<int16_t>(std::clamp<int64_t>(v, INT16_MIN, INT16_MAX)); }
// A 32-bit sum as Dolphin's s32 arithmetic leaves it.
int32_t wrap32(int64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v)); }

uint8_t aram_byte(uint32_t address) { return address < kit.aram_size ? kit.aram[address] : 0; }

Buffer* bus(uint16_t id) {
    for (size_t i = 0; i < bus_count; ++i) {
        if (bus_ids[i] == id)
            return &kit.buses[i];
    }
    return nullptr;
}

// ApplyVolumeInPlace: B integer bits.
template <int B>
void apply_volume(Buffer* buf, uint16_t volume) {
    for (int16_t& s : *buf)
        s = saturate16(wrap32(int64_t{s} * volume) >> (16 - B));
}

// AddBuffersWithVolumeRamp: volume and step in 1.31.
int32_t add_with_ramp(Buffer* dst, const Buffer& src, int32_t volume, int32_t step) {
    if (volume == 0 && step == 0)
        return volume;
    for (size_t i = 0; i < frame_samples; ++i) {
        (*dst)[i] = static_cast<int16_t>((*dst)[i] + (((volume >> 16) * src[i]) >> 16));
        volume += step;
    }
    return volume;
}

void report_source(uint16_t source) {
    const uint32_t bit = 1u << (source & 31);
    if (kit.reported_sources & bit)
        return;
    kit.reported_sources |= bit;
    SL_WARN(log_module, "the DSP renders no samples for source type %u", static_cast<unsigned>(source));
}

// PrepareFrame, with the effect blocks left out.
void prepare_frame() {
    kit.buses[front_left].fill(0);
    kit.buses[front_right].fill(0);
    apply_volume<1>(&kit.buses[back_left], 0x6784);
    apply_volume<1>(&kit.buses[back_right], 0x6784);
    // The rest only feed effects, which are not rendered.
    for (size_t i = back_right + 1; i < bus_count; ++i)
        kit.buses[i].fill(0);

    // Patterns 2 and 3 change every frame.
    int16_t* pattern2 = kit.patterns.data() + 2 * 0x40;
    int32_t yn2 = pattern2[0x40 - 2], yn1 = pattern2[0x40 - 1], v;
    for (int i = 0; i < 0x40; i += 2) {
        v = wrap32(int64_t{yn2} * yn1 - int64_t{pattern2[i]} * 65536);
        yn2 = yn1;
        yn1 = pattern2[i];
        pattern2[i] = static_cast<int16_t>(v >> 16);

        v = wrap32(2 * (int64_t{yn2} * yn1 + int64_t{pattern2[i + 1]} * 65536));
        yn2 = yn1;
        yn1 = pattern2[i + 1];
        pattern2[i + 1] = static_cast<int16_t>(v >> 16);
    }
    int16_t* pattern3 = kit.patterns.data() + 3 * 0x40;
    yn2 = pattern3[0x40 - 2];
    yn1 = pattern3[0x40 - 1];
    const int16_t acc = static_cast<int16_t>(yn1);
    int16_t step =
        static_cast<int16_t>(pattern3[0] + (wrap32(int64_t{yn1} * yn2 + (int64_t{yn2} * 65536 + yn1)) >> 16));
    step = static_cast<int16_t>((step & 0x1FF) | 0x2000);
    for (int i = 0; i < 0x40; ++i)
        pattern3[i] = static_cast<int16_t>(acc + (i + 1) * step);
}

void low_pass(Buffer* buf, sl_jaudio_dsp_voice* v) {
    int32_t yn1 = v->reset ? 0 : v->low_pass_history[0];
    int32_t xn1 = v->reset ? 0 : v->low_pass_history[1];
    const int32_t coeff = v->low_pass_coeff;
    for (int16_t& s : *buf) {
        const int32_t xn0 = s;
        const int16_t yn0 = saturate16(((int64_t{xn0} - xn1) * coeff >> 7) + yn1);
        s = yn0;
        yn1 = yn0;
        xn1 = xn0;
    }
    v->low_pass_history[0] = static_cast<int16_t>(yn1);
    v->low_pass_history[1] = static_cast<int16_t>(xn1);
}

void biquad(Buffer* buf, sl_jaudio_dsp_voice* v) {
    int32_t xn1 = v->biquad_history[0], xn2 = v->biquad_history[1];
    int32_t yn1 = v->biquad_history[2], yn2 = v->biquad_history[3];
    for (int16_t& s : *buf) {
        const int32_t xn0 = s;
        const int64_t sum = int64_t{v->biquad_coeffs[0]} * xn1 + int64_t{v->biquad_coeffs[1]} * xn2 +
                            int64_t{v->biquad_coeffs[2]} * yn1 + int64_t{v->biquad_coeffs[3]} * yn2;
        const int16_t yn0 = saturate16(sum >> 15);
        s = yn0;
        xn2 = xn1;
        xn1 = xn0;
        yn2 = yn1;
        yn1 = yn0;
    }
    v->biquad_history[0] = static_cast<int16_t>(xn1);
    v->biquad_history[1] = static_cast<int16_t>(xn2);
    v->biquad_history[2] = static_cast<int16_t>(yn1);
    v->biquad_history[3] = static_cast<int16_t>(yn2);
}

uint16_t needed_raw_samples(const sl_jaudio_dsp_voice& v) {
    return static_cast<uint16_t>((v.position_frac + frame_samples * v.resampling_ratio) >> 12);
}

void resample(sl_jaudio_dsp_voice* v, const int16_t* src, Buffer* dst) {
    const uint32_t ratio = v->resampling_ratio;
    uint32_t pos = v->position_frac;
    if ((ratio >> 12) >= 4) {
        for (int16_t& s : *dst) {
            pos += ratio;
            s = src[pos >> 12];
        }
    } else {
        for (int16_t& s : *dst) {
            const int16_t* coeffs = &kit.resample_coeffs[((pos & 0xFFF) >> 6) * 4];
            const int16_t* input = &src[pos >> 12];
            int64_t sum = 0;
            for (int i = 0; i < 4; ++i)
                sum += int64_t{2} * coeffs[i] * input[i];
            s = saturate16(sum >> 16);
            pos += ratio;
        }
    }
    for (uint32_t i = 0; i < 4; ++i)
        v->resample_history[i] = src[(pos >> 12) + i];
    v->constant_sample = (*dst)[frame_samples - 1];
    v->position_frac = static_cast<uint16_t>(pos & 0xFFF);
}

// DownloadPCMSamplesFromARAM, for bytes of 1 (PCM8) or 2 (big-endian PCM16).
void load_pcm(int16_t* dst, sl_jaudio_dsp_voice* v, uint16_t count, uint32_t bytes) {
    if (v->done) {
        std::fill_n(dst, count, int16_t{0});
        return;
    }
    if (v->reset) {
        v->remaining = v->end_position - v->position;
        v->aram_address = v->base_address + v->position * bytes;
    }
    v->end_reached = 0;
    while (count) {
        if (v->end_reached) {
            v->end_reached = 0;
            if (!v->looping) {
                std::fill_n(dst, count, int16_t{0});
                v->done = 1;
                break;
            }
            v->position = v->loop_position;
            v->remaining = v->end_position - v->position;
            v->aram_address = v->base_address + v->position * bytes;
            if (v->remaining == 0) { // a loop with no samples
                std::fill_n(dst, count, int16_t{0});
                break;
            }
        }
        const uint16_t n = static_cast<uint16_t>(std::min<uint32_t>(v->remaining, count));
        for (uint16_t i = 0; i < n; ++i) {
            const uint32_t at = v->aram_address + i * bytes;
            *dst++ = bytes == 1 ? static_cast<int16_t>(aram_byte(at) << 8)
                                : static_cast<int16_t>((aram_byte(at) << 8) | aram_byte(at + 1));
        }
        v->remaining -= n;
        v->aram_address += n * bytes;
        count = static_cast<uint16_t>(count - n);
        if (!v->remaining)
            v->end_reached = 1;
    }
}

void decode_afc(sl_jaudio_dsp_voice* v, int16_t* dst, size_t blocks) {
    const uint32_t block_bytes = v->source; // the source's number is its block's size
    uint32_t at = v->aram_address;
    v->aram_address = at + static_cast<uint32_t>(blocks) * block_bytes;
    for (size_t b = 0; b < blocks; ++b) {
        int16_t nibbles[16];
        const uint8_t header = aram_byte(at++);
        const int16_t delta = static_cast<int16_t>(1 << ((header >> 4) & 0xF));
        const size_t idx = header & 0xFu;
        if (v->source == SL_JAUDIO_DSP_SOURCE_AFC_HQ) {
            for (int i = 0; i < 16; i += 2) {
                const uint8_t byte = aram_byte(at++);
                nibbles[i + 0] = static_cast<int16_t>(static_cast<int16_t>((byte >> 4) << 12) >> 1);
                nibbles[i + 1] = static_cast<int16_t>(static_cast<int16_t>((byte & 0xF) << 12) >> 1);
            }
        } else {
            for (int i = 0; i < 16; i += 4) {
                const uint8_t byte = aram_byte(at++);
                for (int j = 0; j < 4; ++j)
                    nibbles[i + j] = static_cast<int16_t>(static_cast<int16_t>(((byte >> (6 - 2 * j)) & 3) << 14) >> 1);
            }
        }
        int32_t yn1 = v->afc_samples[15], yn2 = v->afc_samples[14];
        for (int16_t nibble : nibbles) {
            int32_t sample = wrap32(int64_t{delta} * nibble + int64_t{yn1} * kit.afc_coeffs[idx * 2] +
                                    int64_t{yn2} * kit.afc_coeffs[idx * 2 + 1]);
            sample = std::clamp<int32_t>(sample >> 11, -0x8000, 0x7FFF);
            *dst++ = static_cast<int16_t>(sample);
            yn2 = yn1;
            yn1 = sample;
        }
        v->afc_samples[14] = static_cast<int16_t>(yn2);
        v->afc_samples[15] = static_cast<int16_t>(yn1);
    }
}

// DownloadAFCSamplesFromARAM.
void load_afc(int16_t* dst, sl_jaudio_dsp_voice* v, uint16_t count) {
    if (v->reset) {
        v->afc_samples[15] = 0;
        v->afc_samples[14] = 0;
        v->afc_decoded_left = 0;
        v->remaining = v->end_position;
        v->aram_address = v->base_address;
    }
    if (v->done) {
        std::fill_n(dst, count, int16_t{0});
        return;
    }
    if (v->afc_decoded_left > 0x10)
        v->afc_decoded_left = 0x10;

    for (;;) {
        // The samples decoded before.
        const uint16_t cached = std::min(v->afc_decoded_left, count);
        const int16_t* base = &v->afc_samples[0x10 - v->afc_decoded_left];
        for (uint16_t i = 0; i < cached; ++i)
            *dst++ = base[i];
        v->afc_decoded_left = static_cast<uint16_t>(v->afc_decoded_left - cached);
        count = static_cast<uint16_t>(count - cached);

        if (count == 0)
            return;
        if (count <= v->remaining) {
            const uint16_t blocks = static_cast<uint16_t>((count + 0xF) >> 4);
            const uint16_t decoded = static_cast<uint16_t>(blocks << 4);
            if (decoded < v->remaining) {
                v->afc_decoded_left = static_cast<uint16_t>(decoded - count);
                v->remaining -= decoded;
            } else {
                v->afc_decoded_left = static_cast<uint16_t>(v->remaining - count);
                v->remaining = 0;
            }
            decode_afc(v, dst, blocks);
            if (v->afc_decoded_left) {
                for (size_t i = 0; i < 0x10; ++i)
                    v->afc_samples[i] = dst[decoded - 0x10 + i];
                if (!v->remaining && v->end_position) {
                    // Line the samples left up with the loop's next pass.
                    int k = static_cast<int>((v->end_position + 0xF) & 0xF);
                    for (size_t i = 0; i < v->afc_decoded_left; ++i, --k)
                        v->afc_samples[0x10 - i - 1] = k >= 0 ? v->afc_samples[k] : int16_t{0};
                }
            }
            return;
        }
        // More asked for than is left: end the sound, or loop.
        if (v->remaining) {
            count = static_cast<uint16_t>(count - v->remaining);
            decode_afc(v, dst, (v->remaining + 0xF) >> 4);
            dst += v->remaining;
        }
        if (!v->looping) {
            v->done = 1;
            std::fill_n(dst, count, int16_t{0});
            return;
        }
        v->aram_address = v->base_address + (v->loop_position >> 4) * v->source;
        v->afc_samples[14] = v->loop_yn2;
        v->afc_samples[15] = v->loop_yn1;
        decode_afc(v, v->afc_samples, 1);
        v->afc_decoded_left = static_cast<uint16_t>(0x10 - (v->loop_position & 0xF));
        v->remaining = v->end_position - v->afc_decoded_left - v->loop_position;
    }
}

// LoadInputSamples.
void load_input(Buffer* buf, sl_jaudio_dsp_voice* v) {
    std::array<int16_t, raw_capacity> raw;
    for (size_t i = 0; i < 4; ++i)
        raw[i] = v->resample_history[i];

    if (v->use_constant_sample) {
        buf->fill(v->constant_sample);
        return;
    }
    switch (v->source) {
    case SL_JAUDIO_DSP_SOURCE_SQUARE:
    case SL_JAUDIO_DSP_SOURCE_SQUARE_25: {
        const uint32_t shift = v->source == SL_JAUDIO_DSP_SOURCE_SQUARE ? 1 : 2;
        const uint32_t mask = (1u << shift) - 1;
        const uint32_t ratio = uint32_t{v->resampling_ratio} << (shift - 1);
        uint32_t pos = uint32_t{v->position_frac} << shift;
        for (int16_t& s : *buf) {
            s = ((pos >> 16) & mask) ? int16_t{-0x4000} : int16_t{0x4000};
            pos += ratio;
        }
        v->position_frac = static_cast<uint16_t>((pos >> shift) & 0xFFFF);
        break;
    }
    case SL_JAUDIO_DSP_SOURCE_SAW: {
        uint32_t pos = v->position_frac;
        for (int16_t& s : *buf) {
            s = static_cast<int16_t>(pos & 0xFFFF);
            pos += v->resampling_ratio >> 1;
        }
        v->position_frac = static_cast<uint16_t>(pos & 0xFFFF);
        break;
    }
    case SL_JAUDIO_DSP_SOURCE_PATTERN_0:
    case SL_JAUDIO_DSP_SOURCE_PATTERN_0_STEP:
    case SL_JAUDIO_DSP_SOURCE_PATTERN_1:
    case SL_JAUDIO_DSP_SOURCE_PATTERN_2:
    case SL_JAUDIO_DSP_SOURCE_PATTERN_3: {
        constexpr uint32_t size = 0x40;
        uint32_t index = 0;
        if (v->source == SL_JAUDIO_DSP_SOURCE_PATTERN_1)
            index = 1;
        else if (v->source == SL_JAUDIO_DSP_SOURCE_PATTERN_2)
            index = 2;
        else if (v->source == SL_JAUDIO_DSP_SOURCE_PATTERN_3)
            index = 3;
        const bool variable_step = v->source == SL_JAUDIO_DSP_SOURCE_PATTERN_0_STEP;
        const int16_t* pattern = kit.patterns.data() + index * size;
        uint32_t pos = uint32_t{v->position_frac} << 6;
        const uint32_t step = uint32_t{v->resampling_ratio} << 5;
        for (size_t i = 0; i < frame_samples; ++i) {
            (*buf)[i] = pattern[(pos >> 16) & (size - 1)];
            pos = (pos + step) % (size << 16);
            if (variable_step)
                pos = ((pos << 10) + static_cast<uint32_t>(kit.buses[back_right][i] * v->resampling_ratio)) >> 10;
        }
        v->position_frac = static_cast<uint16_t>(pos >> 6);
        break;
    }
    case SL_JAUDIO_DSP_SOURCE_PCM8:
        load_pcm(raw.data() + 4, v, needed_raw_samples(*v), 1);
        resample(v, raw.data(), buf);
        break;
    case SL_JAUDIO_DSP_SOURCE_AFC_LQ:
    case SL_JAUDIO_DSP_SOURCE_AFC_HQ:
        load_afc(raw.data() + 4, v, needed_raw_samples(*v));
        resample(v, raw.data(), buf);
        break;
    case SL_JAUDIO_DSP_SOURCE_PCM16:
        load_pcm(raw.data() + 4, v, needed_raw_samples(*v), 2);
        resample(v, raw.data(), buf);
        break;
    default:
        report_source(v->source);
        buf->fill(0);
        break;
    }
}

// AddVoice.
void add_voice(sl_jaudio_dsp_voice* block) {
    sl_jaudio_dsp_voice v;
    std::memcpy(&v, block, sizeof v);
    if (!v.enabled || v.done)
        return;

    Buffer input;
    load_input(&input, &v);
    if (v.low_pass_coeff != 0)
        low_pass(&input, &v);
    if ((v.filter_mode & 0x20) &&
        (v.biquad_coeffs[3] != 0 || v.biquad_coeffs[2] != 0 || v.biquad_coeffs[1] != 0 || v.biquad_coeffs[0] != 0x7FFF))
        biquad(&input, &v);

    if (v.use_dolby_volume) {
        // The light microcode loads no table for these positions, so every volume is 0: only the ramp's end counts.
        if (v.end_requested) {
            v.dolby_volume_target = static_cast<int16_t>(v.dolby_volume_current / 2);
            if (v.dolby_volume_target == 0)
                v.done = 1;
        }
        v.dolby_volume_current = v.dolby_volume_target;
    } else {
        if (v.end_requested) {
            bool all_mute = true;
            for (sl_jaudio_dsp_mix& m : v.mix) {
                m.target_volume = static_cast<int16_t>(m.current_volume / 2);
                all_mute &= m.target_volume == 0;
            }
            if (all_mute)
                v.done = 1;
        }
        for (sl_jaudio_dsp_mix& m : v.mix) {
            if (!m.bus)
                continue;
            const int16_t delta = static_cast<int16_t>(m.target_volume - m.current_volume);
            const int32_t step = delta * 65536 / static_cast<int32_t>(frame_samples);
            if (!m.current_volume && !step)
                continue;
            Buffer* dst = bus(m.bus);
            if (!dst)
                continue;
            m.current_volume = static_cast<int16_t>(add_with_ramp(dst, input, m.current_volume * 65536, step) >> 16);
        }
    }
    if (!v.use_constant_sample)
        v.reset = 0;
    std::memcpy(block, &v, written_bytes);
}

} // namespace

sl_result sl_jaudio_dsp_init(const sl_jaudio_dsp_desc* desc) {
    if (kit.started)
        return SL_ERROR_ALREADY_INITIALIZED;
    sl_jaudio_dsp_desc scratch;
    if (desc == nullptr || !(desc = SL_SIZED_READ(sl_jaudio_dsp_desc, desc, &scratch)) || desc->aram == nullptr ||
        desc->aram_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    kit = Kit{};
    kit.aram = desc->aram;
    kit.aram_size = desc->aram_size;
    kit.started = true;
    return SL_OK;
}

void sl_jaudio_dsp_shutdown(void) { kit = Kit{}; }

sl_result sl_jaudio_dsp_set_up(const sl_jaudio_dsp_setup* setup) {
    if (!kit.started)
        return SL_ERROR_NOT_INITIALIZED;
    sl_jaudio_dsp_setup scratch;
    if (setup == nullptr || !(setup = SL_SIZED_READ(sl_jaudio_dsp_setup, setup, &scratch)) ||
        setup->resample_coeffs == nullptr || setup->patterns == nullptr || setup->afc_coeffs == nullptr ||
        (setup->voices == nullptr && setup->voice_count != 0))
        return SL_ERROR_INVALID_ARGUMENT;
    kit.voices = setup->voices;
    kit.voice_count = setup->voice_count;
    std::copy_n(setup->resample_coeffs, kit.resample_coeffs.size(), kit.resample_coeffs.begin());
    std::copy_n(setup->patterns, kit.patterns.size(), kit.patterns.begin());
    std::copy_n(setup->afc_coeffs, kit.afc_coeffs.size(), kit.afc_coeffs.begin());
    return SL_OK;
}

void sl_jaudio_dsp_render(int16_t* left, int16_t* right, uint16_t output_volume) {
    if (!kit.started || kit.voices == nullptr) {
        std::fill_n(left, frame_samples, int16_t{0});
        std::fill_n(right, frame_samples, int16_t{0});
        return;
    }
    prepare_frame();
    for (uint32_t i = 0; i < kit.voice_count; ++i)
        add_voice(&kit.voices[i]);
    apply_volume<4>(&kit.buses[front_left], output_volume);
    apply_volume<4>(&kit.buses[front_right], output_volume);
    std::copy(kit.buses[front_left].begin(), kit.buses[front_left].end(), left);
    std::copy(kit.buses[front_right].begin(), kit.buses[front_right].end(), right);
}
