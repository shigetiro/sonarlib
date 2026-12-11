// SPDX-License-Identifier: GPL-3.0-or-later
// A voice's frame, after the console's DSP as Dolphin models it (https://github.com/dolphin-emu/dolphin, commit
// 613db73a, GPL-2.0-or-later, copyright 2008 Dolphin Emulator Project): the accelerator's reads and loop from
// Source/Core/Core/DSP/DSPAccelerator.cpp and Source/Core/Core/HW/DSPHLE/UCodes/AXVoice.h, and the resampling,
// envelope, low-pass and sends from AXVoice.h, and the polyphase resampler and the Wii's biquad from AXVoice.h at
// commit 86d55480; JAudio's distortion and IIR from Source/Core/Core/HW/DSPHLE/UCodes/Zelda.cpp at 86d55480, which
// has no FIR. The console worked in 16-bit integers; this works in floats with the same clamps.
#include "audio/voice.hpp"
#include "audio/polyphase.hpp"

#include <sonar/base/config.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

namespace sonar::audio {
namespace {

// The Liberty kernel's window shape: its sidelobes about 70 dB down.
constexpr double sinc_beta = 7.0;
// Its cutoff at a step of one, as a fraction of the lower rate's Nyquist frequency: the transition band of eight
// crossings a side ends about at Nyquist.
constexpr double sinc_cutoff = 0.9;

// Units in the source's data: nibbles, samples or bytes.
uint64_t source_units(const sl_voice_source& source) {
    switch (raw(source.format)) {
    case SL_VOICE_FORMAT_DSP_ADPCM: return uint64_t{source.size} * 2;
    case SL_VOICE_FORMAT_PCM16_BE:
    case SL_VOICE_FORMAT_PCM16_LE: return source.size / 2;
    case SL_VOICE_FORMAT_PCM8: return source.size;
    default: return 0;
    }
}

// Flat host-memory byte view for voice sources with source.data != nullptr.
struct FlatBytes {
    const uint8_t* data;
    size_t size;

    uint8_t at(uint32_t off) const { return data[off]; }
    const uint8_t* span(uint32_t off, uint32_t& avail) const {
        avail = static_cast<uint32_t>(std::min<size_t>(size - off, UINT32_MAX));
        return data + off;
    }
};

// 8-byte-aligned burst cache over sl_voice_source.read for paged / hardware sound-RAM / VFS sources.
// Starting each burst at (off & ~7u) and sizing it to the caller's remaining byte budget avoids reading unused
// leading/trailing bytes over slow sound-RAM buses (such as Dreamcast AICA G2) while preserving 8-byte ADPCM frame
// alignment and 4-byte DMA/SPU read alignment.
struct PagedBytes {
    static constexpr uint32_t capacity = 512u;

    PagedBytes(const sl_voice_source& s, uint32_t hint_bytes) : source(s), hint(hint_bytes) {}
    const sl_voice_source& source;
    alignas(4) uint8_t chunk[capacity];
    uint32_t base = UINT32_MAX;
    uint32_t len = 0;
    uint32_t hint = capacity;

    void load(uint32_t off) {
        if (base != UINT32_MAX && off >= base && off < base + len)
            return;
        const uint32_t want = off & ~7u;
        const uint32_t ask = std::clamp<uint32_t>((hint + 7u) & ~7u, 64u, capacity);
        const size_t rem = source.size > want ? (source.size - want) : 0u;
        const auto n = static_cast<uint32_t>(std::min<size_t>(ask, rem));
        if (n > 0)
            source.read(source.read_user, want, chunk, n);
        if (n < ask)
            std::memset(chunk + n, 0, ask - n);
        base = want;
        len = n;
    }

    uint8_t at(uint32_t off) {
        load(off);
        return (off >= base && off < base + len) ? chunk[off - base] : 0u;
    }

    const uint8_t* span(uint32_t off, uint32_t& avail) {
        load(off);
        const uint32_t in = off - base;
        avail = in < len ? (len - in) : 0u;
        return chunk + in;
    }
};

// Stops the voice and its reads until the frame ends.
void stop_reads(VoiceMix& voice, Reads& reads) {
    voice.running = false;
    reads.stopped = true;
}

template <class Bytes>
void decode_adpcm_run(VoiceMix& voice, Reads& reads, Bytes& bytes, float* dst, uint32_t want) {
    const sl_voice_source& source = voice.source;
    const size_t size = source.size;
    const uint64_t nibbles = uint64_t{size} * 2;
    const int16_t* const coefs = source.coefs;
    uint32_t at = voice.current;
    sl_adpcm_dsp_context c = voice.adpcm;
    int32_t predictor = (c.pred_scale >> 4) & 7;
    int32_t c1 = coefs[predictor * 2];
    int32_t c2 = coefs[predictor * 2 + 1];
    int32_t scale = 1 << (c.pred_scale & 0xf);
    const auto reload_header = [&](uint16_t ps) {
        c.pred_scale = ps;
        predictor = (ps >> 4) & 7;
        c1 = coefs[predictor * 2];
        c2 = coefs[predictor * 2 + 1];
        scale = 1 << (ps & 0xf);
    };
    uint32_t done = 0;
    while (done < want) {
        if ((at & 15u) < 2u) {
            if (at / 2 >= size) {
                voice.current = at;
                voice.adpcm = c;
                stop_reads(voice, reads);
                std::memset(dst + done, 0, size_t{want - done} * sizeof(float));
                return;
            }
            reload_header(bytes.at((at >> 1) & ~7u));
            at = (at & ~15u) + 2u;
        }
        if (at >= nibbles) {
            voice.current = at;
            voice.adpcm = c;
            stop_reads(voice, reads);
            std::memset(dst + done, 0, size_t{want - done} * sizeof(float));
            return;
        }
        // Fast inner run within the current 16-nibble (8-byte aligned) ADPCM frame.
        const uint32_t frame_byte = (at >> 4) << 3;
        uint32_t frame_avail = 0;
        const uint8_t* frame = bytes.span(frame_byte, frame_avail);
        const uint32_t frame_end = (at & ~15u) + 16u;
        uint32_t limit = frame_end;
        if (limit > nibbles)
            limit = static_cast<uint32_t>(nibbles);
        if (at <= source.end && source.end + 1u < limit)
            limit = source.end + 1u;
        uint32_t run = limit - at;
        if (run > want - done)
            run = want - done;
        int32_t yn1 = c.yn1;
        int32_t yn2 = c.yn2;
        for (uint32_t k = 0; k < run; ++k) {
            const uint32_t local = at & 15u;
            const uint8_t byte = frame[local >> 1];
            int32_t value = (local & 1u) ? (byte & 0xf) : (byte >> 4);
            if (value >= 8)
                value -= 16;
            const int32_t raw_sample = value * scale + ((0x400 + c1 * yn1 + c2 * yn2) >> 11);
            const int16_t sample = static_cast<int16_t>(std::clamp<int32_t>(raw_sample, INT16_MIN, INT16_MAX));
            yn2 = yn1;
            yn1 = sample;
            dst[done++] = static_cast<float>(sample) * (1.0f / 32768.0f);
            ++at;
        }
        c.yn1 = static_cast<int16_t>(yn1);
        c.yn2 = static_cast<int16_t>(yn2);
        const uint32_t read = at - 1u;
        if ((at & 15u) == 0 && (at >> 1) < size) {
            reload_header(bytes.at(at >> 1));
            at += 2u;
        }
        if (read == source.end) {
            at = source.loop;
            if (source.looping) {
                reload_header(source.loop_adpcm.pred_scale);
                if (source.stream) {
                    ++voice.loops;
                } else {
                    c.yn1 = source.loop_adpcm.yn1;
                    c.yn2 = source.loop_adpcm.yn2;
                }
            } else {
                voice.current = at;
                voice.adpcm = c;
                stop_reads(voice, reads);
                if (done < want)
                    std::memset(dst + done, 0, size_t{want - done} * sizeof(float));
                return;
            }
        }
    }
    voice.current = at;
    voice.adpcm = c;
}

template <class Bytes>
void decode_pcm_run(VoiceMix& voice, Reads& reads, Bytes& bytes, uint32_t fmt, float* dst, uint32_t want) {
    const sl_voice_source& source = voice.source;
    const uint32_t sample_bytes = fmt == SL_VOICE_FORMAT_PCM8 ? 1u : 2u;
    const size_t max_samples = source.size / sample_bytes;
    uint32_t at = voice.current;
    uint32_t done = 0;
    while (done < want) {
        if (at >= max_samples) {
            voice.current = at;
            stop_reads(voice, reads);
            std::memset(dst + done, 0, size_t{want - done} * sizeof(float));
            return;
        }
        const uint32_t byte_off = at * sample_bytes;
        uint32_t avail_bytes = 0;
        const uint8_t* p = bytes.span(byte_off, avail_bytes);
        size_t limit = std::min<size_t>(max_samples, size_t{at} + avail_bytes / sample_bytes);
        if (at <= source.end && size_t{source.end} + 1u < limit)
            limit = size_t{source.end} + 1u;
        const uint32_t run = static_cast<uint32_t>(std::min<size_t>(limit - at, want - done));
        if (fmt == SL_VOICE_FORMAT_PCM16_BE) {
            for (uint32_t k = 0; k < run; ++k, p += 2) {
                const int16_t s = static_cast<int16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
                dst[done++] = static_cast<float>(s) * (1.0f / 32768.0f);
            }
        } else if (fmt == SL_VOICE_FORMAT_PCM16_LE) {
            for (uint32_t k = 0; k < run; ++k, p += 2) {
                const int16_t s = static_cast<int16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
                dst[done++] = static_cast<float>(s) * (1.0f / 32768.0f);
            }
        } else {
            for (uint32_t k = 0; k < run; ++k)
                dst[done++] = static_cast<float>(static_cast<int8_t>(p[k])) * (1.0f / 128.0f);
        }
        at += run;
        const uint32_t read = at - 1u;
        if (read == source.end) {
            at = source.loop;
            if (source.looping) {
                voice.adpcm.pred_scale = source.loop_adpcm.pred_scale;
                if (source.stream) {
                    ++voice.loops;
                } else {
                    voice.adpcm.yn1 = source.loop_adpcm.yn1;
                    voice.adpcm.yn2 = source.loop_adpcm.yn2;
                }
            } else {
                voice.current = at;
                stop_reads(voice, reads);
                if (done < want)
                    std::memset(dst + done, 0, size_t{want - done} * sizeof(float));
                return;
            }
        }
    }
    voice.current = at;
}

void push_history(VoiceMix& voice, float sample) {
    voice.history[0] = voice.history[1];
    voice.history[1] = voice.history[2];
    voice.history[2] = voice.history[3];
    voice.history[3] = sample;
}

// The console's 16.16 step for the voice's pitch.
uint32_t exact_ratio(const sl_voice_params& params) {
    return static_cast<uint32_t>(std::lround(static_cast<double>(params.pitch) * 65536.0));
}

// Decodes `want` source samples into `dst`, moving past each as the accelerator did: past a frame's last nibble it
// loads the next header, and past `end` it loops or, without a loop, stops the voice and its reads until the frame
// ends. A loop after the end reads on to the data's end, where the voice stops.
void read_samples(VoiceMix& voice, const MixSetup& setup, Reads& reads, float* dst, uint32_t want) {
    if (want == 0)
        return;
    if (reads.stopped) {
        std::memset(dst, 0, size_t{want} * sizeof(float));
        return;
    }
    const sl_voice_source& source = voice.source;
    const uint32_t fmt = raw(source.format);
    if (fmt == SL_VOICE_FORMAT_DSP_ADPCM) {
        if (source.data) {
            FlatBytes bytes{static_cast<const uint8_t*>(source.data), source.size};
            decode_adpcm_run(voice, reads, bytes, dst, want);
        } else {
            const uint32_t hint = ((want + 13u) / 14u + 2u) * 8u;
            PagedBytes bytes{source, hint};
            decode_adpcm_run(voice, reads, bytes, dst, want);
        }
        return;
    }
    if (fmt == SL_VOICE_FORMAT_PCM16_BE || fmt == SL_VOICE_FORMAT_PCM16_LE || fmt == SL_VOICE_FORMAT_PCM8) {
        if (source.data) {
            FlatBytes bytes{static_cast<const uint8_t*>(source.data), source.size};
            decode_pcm_run(voice, reads, bytes, fmt, dst, want);
        } else {
            const uint32_t sample_bytes = fmt == SL_VOICE_FORMAT_PCM8 ? 1u : 2u;
            const uint32_t hint = want * sample_bytes + 8u;
            PagedBytes bytes{source, hint};
            decode_pcm_run(voice, reads, bytes, fmt, dst, want);
        }
        return;
    }
    if (fmt == SL_VOICE_FORMAT_FILL) {
        uint32_t done = 0;
        while (done < want) {
            if (reads.left == 0) {
                const auto ask = static_cast<uint32_t>(std::clamp<uint64_t>(reads.want, 1, setup.fill_capacity));
                const uint32_t got = std::min(source.fill(source.fill_user, setup.fill, ask), ask);
                if (got == 0) {
                    stop_reads(voice, reads);
                    std::memset(dst + done, 0, size_t{want - done} * sizeof(float));
                    return;
                }
                reads.filled = setup.fill;
                reads.left = got;
                reads.want -= std::min<uint64_t>(reads.want, got);
            }
            const uint32_t take = std::min<uint32_t>(reads.left, want - done);
            const float* src = reads.filled;
            for (uint32_t k = 0; k < take; ++k)
                dst[done + k] = clamp_sample(src[k]);
            reads.filled += take;
            reads.left -= take;
            voice.current += take;
            done += take;
        }
        return;
    }
    std::memset(dst, 0, size_t{want} * sizeof(float));
}

float read_sample(VoiceMix& voice, const MixSetup& setup, Reads& reads) {
    float sample = 0.0f;
    read_samples(voice, setup, reads, &sample, 1);
    return sample;
}

// Resamples `count` console samples as the console did: the position is its 16.16, whole samples push into the
// history, and the output lies `phase` of the way past its oldest.
void resample_exact(VoiceMix& voice, const MixSetup& setup, uint32_t count, float* out, Reads& reads) {
    const sl_voice_params& params = voice.params;
    const uint32_t interpolation = raw(params.interpolation);
    if (interpolation == SL_VOICE_INTERPOLATION_NONE) {
        read_samples(voice, setup, reads, out, count);
        if (count >= 4) {
            std::memcpy(voice.history, out + count - 4, 4 * sizeof(float));
        } else {
            for (uint32_t i = 0; i < count; ++i)
                push_history(voice, out[i]);
        }
        return;
    }
    const uint32_t ratio = exact_ratio(params);
    const float* bank = setup.polyphase + size_t{params.polyphase_bank} * polyphase_phases * 4;
    uint32_t position = voice.phase;
    const uint64_t total_reads = (uint64_t{position} + uint64_t{ratio} * count) >> 16;
    constexpr uint32_t batch_cap = 512;
    if (total_reads <= batch_cap) {
        float buf[4 + batch_cap];
        std::memcpy(buf, voice.history, 4 * sizeof(float));
        read_samples(voice, setup, reads, buf + 4, static_cast<uint32_t>(total_reads));
        uint32_t idx = 0;
#if defined(SL_PLATFORM_DREAMCAST)
        (void)bank;
        // On 200 MHz SH-4, 4-tap polyphase + clamp on every voice burns 5-15% CPU; use direct copy at 1:1 pitch and
        // linear interpolation otherwise to cut core_mix CPU by ~2x with clean audio quality.
        if (ratio == 0x10000u && position == 0) {
            std::memcpy(out, buf + 1, size_t{count} * sizeof(float));
        } else {
            for (uint32_t i = 0; i < count; ++i) {
                position += ratio;
                idx += position >> 16;
                position &= 0xFFFFu;
                const float* h = buf + idx;
                const float t = static_cast<float>(position) * (1.0f / 65536.0f);
                out[i] = position ? h[0] + (h[1] - h[0]) * t : h[0];
            }
        }
#else
        if (interpolation == SL_VOICE_INTERPOLATION_POLYPHASE) {
            if (ratio == 0x10000u && position == 0) {
                const float c0 = bank[0], c1 = bank[1], c2 = bank[2], c3 = bank[3];
                for (uint32_t i = 0; i < count; ++i) {
                    const float* h = buf + i + 1;
                    out[i] = clamp_sample(h[0] * c0 + h[1] * c1 + h[2] * c2 + h[3] * c3);
                }
            } else {
                for (uint32_t i = 0; i < count; ++i) {
                    position += ratio;
                    idx += position >> 16;
                    position &= 0xFFFFu;
                    const float* h = buf + idx;
                    const float* c = bank + (position >> 9) * 4;
                    out[i] = clamp_sample(h[0] * c[0] + h[1] * c[1] + h[2] * c[2] + h[3] * c[3]);
                }
            }
        } else {
            if (ratio == 0x10000u && position == 0) {
                std::memcpy(out, buf + 1, size_t{count} * sizeof(float));
            } else {
                for (uint32_t i = 0; i < count; ++i) {
                    position += ratio;
                    idx += position >> 16;
                    position &= 0xFFFFu;
                    const float* h = buf + idx;
                    const float t = static_cast<float>(position) * (1.0f / 65536.0f);
                    out[i] = position ? h[0] + (h[1] - h[0]) * t : h[0];
                }
            }
        }
#endif
        std::memcpy(voice.history, buf + total_reads, 4 * sizeof(float));
        voice.phase = position;
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        position += ratio;
        while (position >= 0x10000) {
            push_history(voice, read_sample(voice, setup, reads));
            position -= 0x10000;
        }
        const float* h = voice.history;
        if (interpolation == SL_VOICE_INTERPOLATION_POLYPHASE) {
            // Four taps over the whole history, one of 128 phases, clamped to 16 bits.
            const float* c = bank + (position >> 9) * 4;
            out[i] = clamp_sample(h[0] * c[0] + h[1] * c[1] + h[2] * c[2] + h[3] * c[3]);
        } else {
            const float t = static_cast<float>(position) / 65536.0f;
            out[i] = position ? h[0] + (h[1] - h[0]) * t : h[0];
        }
    }
    voice.phase = position;
}

// The sinc's step through the source for the voice's pitch, in 2^-32 of a source sample, its cutoff as a fraction
// of the source's Nyquist frequency, and the taps d from the position's whole sample, -reach < d <= reach, where
// its kernel is nonzero.
struct SincStep {
    uint64_t step;
    double cutoff;
    int64_t reach;
};

SincStep sinc_step(const sl_voice_params& params, const MixSetup& setup) {
    // Without interpolation the console read one source sample per console sample, whatever the pitch.
    const double pitch = raw(params.interpolation) == SL_VOICE_INTERPOLATION_NONE ? 1.0 : params.pitch;
    const double step = pitch * setup.console_per_output;
    const double cutoff = sinc_cutoff / std::clamp(step, 1.0, static_cast<double>(sinc_max_stretch));
    return {static_cast<uint64_t>(std::llround(step * 4294967296.0)), cutoff,
            static_cast<int64_t>(std::ceil(sinc_reach / cutoff))};
}

// Resamples `count` output samples by the windowed sinc. Output n lies at the source's n * step, with no lag: the
// reads run ahead of it by the taps a side.
void resample_liberty(VoiceMix& voice, const MixSetup& setup, uint32_t count, float* out, Reads& reads) {
    if (count == 0)
        return;
    const SincStep sinc = sinc_step(voice.params, setup);
    const uint64_t step_fixed = sinc.step;
    const int64_t reach = sinc.reach;
    const auto scale = static_cast<float>(sinc.cutoff * sinc_resolution);
    constexpr uint64_t mask = sinc_history - 1;
    constexpr float last = static_cast<float>(sinc_reach * sinc_resolution);
    const uint64_t final_at = voice.at + ((uint64_t{voice.at_fraction} + step_fixed * (count - 1)) >> 32);
    const uint64_t final_needed = final_at + static_cast<uint64_t>(reach) + 1;
    const uint64_t ring_room = sinc_history - static_cast<uint64_t>(reach);
    for (uint32_t i = 0; i < count; ++i) {
        if (voice.pushed <= voice.at + static_cast<uint64_t>(reach)) {
            const uint64_t safe_end = std::min(final_needed, voice.at + 1 + ring_room);
            uint64_t to_read = safe_end > voice.pushed ? safe_end - voice.pushed : 0;
            float tmp[256];
            while (to_read > 0) {
                const auto chunk = static_cast<uint32_t>(std::min<uint64_t>(to_read, 256));
                read_samples(voice, setup, reads, tmp, chunk);
                const uint32_t start = static_cast<uint32_t>(voice.pushed & mask);
                const uint32_t first = std::min<uint32_t>(chunk, sinc_history - start);
                std::memcpy(voice.ring + start, tmp, first * sizeof(float));
                if (chunk > first)
                    std::memcpy(voice.ring, tmp + first, (chunk - first) * sizeof(float));
                voice.pushed += chunk;
                to_read -= chunk;
            }
        }
        const float fraction = static_cast<float>(voice.at_fraction) / 4294967296.0f;
        float sum = 0.0f;
        float weights = 0.0f;
        for (int64_t d = 1 - reach; d <= reach; ++d) {
            const float x = std::fabs(static_cast<float>(d) - fraction) * scale;
            if (x >= last)
                continue;
            const auto index = static_cast<uint32_t>(x);
            const float t = x - static_cast<float>(index);
            const float w = setup.sinc[index] + (setup.sinc[index + 1] - setup.sinc[index]) * t;
            sum += w * voice.ring[(voice.at + static_cast<uint64_t>(d)) & mask];
            weights += w;
        }
        // The weights sum to 1, so a constant passes unchanged.
        out[i] = weights > 0.0f ? sum / weights : 0.0f;
        const uint64_t moved = uint64_t{voice.at_fraction} + step_fixed;
        voice.at += moved >> 32;
        voice.at_fraction = static_cast<uint32_t>(moved);
    }
}

// The source samples a frame of `count` samples reads: in Liberty, to the last output's furthest tap.
uint64_t frame_reads(const VoiceMix& voice, const MixSetup& setup, uint32_t count) {
    if (count == 0)
        return 0;
    if (setup.liberty) {
        const SincStep sinc = sinc_step(voice.params, setup);
        const uint64_t last = voice.at + ((uint64_t{voice.at_fraction} + sinc.step * (count - 1)) >> 32);
        const uint64_t needed = last + static_cast<uint64_t>(sinc.reach) + 1;
        return needed > voice.pushed ? needed - voice.pushed : 0;
    }
    if (raw(voice.params.interpolation) == SL_VOICE_INTERPOLATION_NONE)
        return count;
    return (uint64_t{voice.phase} + uint64_t{exact_ratio(voice.params)} * count) >> 16;
}

double bessel_i0(double x) {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 64; ++k) {
        const double half = x / (2.0 * k);
        term *= half * half;
        sum += term;
        if (term < sum * 1e-17)
            break;
    }
    return sum;
}

// JAudio's distortion and FIR, and the biquad, on the envelope's output, each clamped to 16 bits. In Liberty their
// coefficients are as given, at the output rate.
void filter(VoiceMix& voice, const sl_voice_params& params, uint32_t count, float* scratch) {
    if (params.distortion != 0.0f) {
        float x1 = voice.distortion_x;
        float y = voice.distortion_y;
        for (uint32_t i = 0; i < count; ++i) {
            const float x = scratch[i];
            y = scratch[i] = clamp_sample(y + params.distortion * (x - x1));
            x1 = x;
        }
        voice.distortion_x = x1;
        voice.distortion_y = y;
    }
    if (params.fir_taps != 0) {
        const uint32_t taps = params.fir_taps;
        float* history = voice.fir; // newest first, all of it, so more taps later find their samples
        for (uint32_t i = 0; i < count; ++i) {
            std::memmove(history + 1, history, (SL_VOICE_FIR_TAPS - 1) * sizeof(float));
            history[0] = scratch[i];
            float y = 0.0f;
            for (uint32_t t = 0; t < taps; ++t)
                y += params.fir[t] * history[t];
            scratch[i] = clamp_sample(y);
        }
    }
    if (params.biquad) {
        float x1 = voice.biquad_x[0], x2 = voice.biquad_x[1];
        float y1 = voice.biquad_y[0], y2 = voice.biquad_y[1];
        for (uint32_t i = 0; i < count; ++i) {
            const float x = scratch[i];
            const float y = clamp_sample(params.biquad_b0 * x + params.biquad_b1 * x1 + params.biquad_b2 * x2 +
                                         params.biquad_a1 * y1 + params.biquad_a2 * y2);
            scratch[i] = y;
            x2 = x1;
            x1 = x;
            y2 = y1;
            y1 = y;
        }
        voice.biquad_x[0] = x1;
        voice.biquad_x[1] = x2;
        voice.biquad_y[0] = y1;
        voice.biquad_y[1] = y2;
    }
}

} // namespace

void reset_history(VoiceMix& voice) {
    std::memset(voice.history, 0, sizeof voice.history);
    voice.phase = 0;
    if (voice.ring)
        std::memset(voice.ring, 0, sinc_history * sizeof(float));
    voice.pushed = voice.at = sinc_history / 2;
    voice.at_fraction = 0;
    voice.lowpass = voice.distortion_x = voice.distortion_y = 0.0f;
    std::memset(voice.fir, 0, sizeof voice.fir);
    voice.biquad_x[0] = voice.biquad_x[1] = voice.biquad_y[0] = voice.biquad_y[1] = 0.0f;
}

void sinc_table(float* table) {
    constexpr uint32_t points = sinc_reach * sinc_resolution;
    const double norm = bessel_i0(sinc_beta);
    for (uint32_t n = 0; n <= points; ++n) {
        const double x = static_cast<double>(n) / sinc_resolution;
        const double u = x / sinc_reach;
        const double window = bessel_i0(sinc_beta * std::sqrt(std::max(0.0, 1.0 - u * u))) / norm;
        const double sinc = n == 0 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
        table[n] = static_cast<float>(sinc * window);
    }
    table[points + 1] = 0.0f;
}

sl_result check_source(const sl_voice_source& source) {
    if (raw(source.format) == SL_VOICE_FORMAT_FILL)
        return source.fill ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
    const uint64_t units = source_units(source);
    if ((!source.data && (!source.read || source.size > UINT32_MAX)) || units == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    if (source.end >= units || source.current > source.end || source.loop >= units)
        return SL_ERROR_INVALID_ARGUMENT;
    // The accelerator treats an end on a frame header as a special case of its own, which no encoder writes.
    if (raw(source.format) == SL_VOICE_FORMAT_DSP_ADPCM && source.end % 16 < 2)
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

sl_result check_loop(const sl_voice_source& source, uint32_t current, const sl_voice_loop& loop) {
    if (raw(source.format) == SL_VOICE_FORMAT_FILL)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint64_t units = source_units(source);
    if (loop.end >= units || loop.loop >= units || current > loop.end)
        return SL_ERROR_INVALID_ARGUMENT;
    if (raw(source.format) == SL_VOICE_FORMAT_DSP_ADPCM && loop.end % 16 < 2)
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

sl_result check_params(const sl_voice_params& params) {
    // NaN fails every comparison, so it fails this one too.
    if (!(params.pitch >= 0.0f && params.pitch <= 64.0f) ||
        raw(params.interpolation) > SL_VOICE_INTERPOLATION_POLYPHASE || params.polyphase_bank >= polyphase_banks ||
        params.fir_taps > SL_VOICE_FIR_TAPS)
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

void mix_voice(VoiceMix& voice, const MixSetup& setup, uint32_t count, uint32_t frame, float* const* buses,
               float* scratch, Reads& reads) {
    if (raw(voice.source.format) == SL_VOICE_FORMAT_FILL)
        reads.want = frame_reads(voice, setup, count);
    sl_voice_params& params = voice.params;
    if (setup.liberty)
        resample_liberty(voice, setup, count, scratch, reads);
    else
        resample_exact(voice, setup, count, scratch, reads);

    // In Liberty a ramp covers the frame's console samples in its output samples, each from the frame's start, so it
    // ends each frame where the console's did; and the low-pass keeps its response at the output rate.
    const float ramp_scale = setup.liberty && count != 0 ? static_cast<float>(frame) / static_cast<float>(count) : 1.0f;
    float lowpass_a0 = params.lowpass_a0;
    float lowpass_b0 = params.lowpass_b0;
    if (setup.liberty && lowpass_b0 > 0.0f && lowpass_b0 < 1.0f) {
        const auto b0 = static_cast<float>(std::pow(static_cast<double>(lowpass_b0), setup.console_per_output));
        lowpass_a0 *= (1.0f - b0) / (1.0f - lowpass_b0);
        lowpass_b0 = b0;
    }

    // The envelope, then the filters, each clamped to 16 bits.
    if (setup.liberty) {
        const float start = params.volume.value;
        const float step = params.volume.delta * ramp_scale;
        for (uint32_t i = 0; i < count; ++i)
            scratch[i] = clamp_sample(scratch[i] * (start + step * static_cast<float>(i)));
        params.volume.value = start + params.volume.delta * static_cast<float>(frame);
    } else {
        // The ramp held apart from the samples, which the compiler cannot otherwise tell from it.
        float value = params.volume.value;
        const float delta = params.volume.delta;
        if (delta == 0.0f) {
            if (value == 0.0f) {
                std::memset(scratch, 0, size_t{count} * sizeof(float));
            } else if (value != 1.0f) {
#if defined(SL_PLATFORM_DREAMCAST)
                for (uint32_t i = 0; i < count; ++i)
                    scratch[i] *= value;
#else
                for (uint32_t i = 0; i < count; ++i)
                    scratch[i] = clamp_sample(scratch[i] * value);
#endif
            } else {
#if !defined(SL_PLATFORM_DREAMCAST)
                for (uint32_t i = 0; i < count; ++i)
                    scratch[i] = clamp_sample(scratch[i]);
#endif
            }
        } else {
#if defined(SL_PLATFORM_DREAMCAST)
            for (uint32_t i = 0; i < count; ++i) {
                scratch[i] *= value;
                value += delta;
            }
#else
            for (uint32_t i = 0; i < count; ++i) {
                scratch[i] = clamp_sample(scratch[i] * value);
                value += delta;
            }
#endif
            params.volume.value = value;
        }
    }
    if (params.lowpass) {
        float y = voice.lowpass;
        for (uint32_t i = 0; i < count; ++i)
            y = scratch[i] = clamp_sample(lowpass_a0 * scratch[i] + lowpass_b0 * y);
        voice.lowpass = y;
    }
    filter(voice, params, count, scratch);

    // The sends, each clamped to 16 bits before it is added.
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send) {
        sl_voice_ramp& ramp = params.sends[send];
        if (ramp.value == 0.0f && ramp.delta == 0.0f) {
            if (count != 0)
                voice.last[send] = 0.0f;
            continue;
        }
        float* bus = buses[send];
        if (setup.liberty) {
            const float start = ramp.value;
            const float step = ramp.delta * ramp_scale;
            for (uint32_t i = 0; i < count; ++i)
                bus[i] += clamp_sample(scratch[i] * (start + step * static_cast<float>(i)));
            if (count != 0)
                voice.last[send] = clamp_sample(scratch[count - 1] * (start + step * static_cast<float>(count - 1)));
            ramp.value = start + ramp.delta * static_cast<float>(frame);
        } else {
            float value = ramp.value;
            const float delta = ramp.delta;
            float added = voice.last[send];
            if (delta == 0.0f) {
#if defined(SL_PLATFORM_DREAMCAST)
                for (uint32_t i = 0; i < count; ++i) {
                    added = scratch[i] * value;
                    bus[i] += added;
                }
#else
                for (uint32_t i = 0; i < count; ++i) {
                    added = clamp_sample(scratch[i] * value);
                    bus[i] += added;
                }
#endif
            } else {
#if defined(SL_PLATFORM_DREAMCAST)
                for (uint32_t i = 0; i < count; ++i) {
                    added = scratch[i] * value;
                    bus[i] += added;
                    value += delta;
                }
#else
                for (uint32_t i = 0; i < count; ++i) {
                    added = clamp_sample(scratch[i] * value);
                    bus[i] += added;
                    value += delta;
                }
#endif
                ramp.value = value;
            }
            voice.last[send] = added;
        }
    }
}

} // namespace sonar::audio
