// SPDX-License-Identifier: GPL-3.0-or-later
// Zero-copy MusyX 2.0 streams directly on sonar::core voices.
// Reads PCM16 and DSP-ADPCM streams directly from the game's ring buffer without ARAM stream allocation or
// hwFlushStream copies, while preserving MusyX's exact 20 ms update callback cadence and ADPCM loop header refresh.
#include "internal.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace sonar::newsyx {
namespace {

int32_t find_stream_by_id(const Engine& e, uint32_t stid) {
    uint64_t mask = e.stream_slot_mask;
    while (mask) {
        const uint32_t i = static_cast<uint32_t>(std::countr_zero(mask));
        mask &= mask - 1;
        if (e.streams[i].allocated && e.streams[i].stid == stid)
            return static_cast<int32_t>(i);
    }
    return -1;
}

void apply_output_mode_to_pan(const Engine& e, uint8_t& pan, uint8_t& span) {
    if (e.output_flags & 1u) {
        pan = 64;
        span = 0;
    } else if ((e.output_flags & 2u) == 0) {
        span = 0;
    }
}

void push_stream_params(Engine& e, StreamSlot& s) {
    if (s.voice_idx < 0 || s.state != 2)
        return;
    Voice& v = e.voices[s.voice_idx];
    sl_voice_params p{};
    p.struct_size = sizeof p;
    const float pitch = static_cast<float>(s.frq) / static_cast<float>(kMixRate);
    p.pitch = pitch > 64.0f ? 64.0f : (pitch < 0.0f ? 0.0f : pitch);
    p.interpolation = SL_VOICE_INTERPOLATION_POLYPHASE;
    p.polyphase_bank = 1;
    p.volume.value = 32767.0f / 32768.0f;
    p.volume.delta = 0.0f;

    bool heard = false;
    for (uint8_t st = 0; st < e.num_studios; ++st) {
        if (e.studios[st].active && e.studios[st].is_master) {
            heard = (st == s.studio);
            break;
        }
    }
    if (heard) {
        const bool dpl2 = s.studio < kMaxStudios && e.studios[s.studio].type == 1;
        synth_calc_sends(e, 0, static_cast<float>(s.vol) * (1.0f / 127.0f), static_cast<uint32_t>(s.pan) << 16,
                         static_cast<uint32_t>(s.span) << 16, static_cast<float>(s.auxa) * (1.0f / 127.0f),
                         static_cast<float>(s.auxb) * (1.0f / 127.0f), false, dpl2, p.sends);
    }
    const sl_result r = sl_voice_set_params(v.core_voice, &p);
    if (r != SL_OK)
        note_voice_error(e, r, "stream set_params");
    s.mix_dirty = false;
}

uint32_t adpcm_end_nibble(uint32_t samples, uint32_t byte_size) {
    const uint32_t end_smp = samples > 0 ? samples - 1u : 0u;
    const uint32_t bn = end_smp / 14u;
    const uint32_t bo = end_smp - bn * 14u;
    uint32_t end = bn * 16u + 2u + bo;
    const uint32_t max_nibble = byte_size > 0 ? (byte_size * 2u - 1u) : 2u;
    if (end > max_nibble)
        end = max_nibble;
    if ((end & 15u) < 2u && end >= 2u)
        end = (end & ~15u) - 1u;
    return end;
}

void refresh_adpcm_loop_ps(Engine& e, StreamSlot& s) {
    if (s.type != 1 || s.state != 2 || s.voice_idx < 0 || !s.buffer)
        return;
    const uint8_t ps = static_cast<const uint8_t*>(s.buffer)[0];
    if (ps == s.loop_ps)
        return;
    s.loop_ps = ps;
    sl_voice_loop loop{};
    loop.struct_size = sizeof loop;
    loop.loop = 2u;
    loop.end = adpcm_end_nibble(s.samples, s.bytes);
    loop.looping = 1;
    loop.loop_adpcm.pred_scale = ps;
    loop.loop_adpcm.yn1 = 0;
    loop.loop_adpcm.yn2 = 0;
    const sl_result r = sl_voice_set_loop(e.voices[s.voice_idx].core_voice, &loop);
    if (r != SL_OK)
        note_voice_error(e, r, "stream set_loop");
}

void start_stream_voice(Engine& e, StreamSlot& s) {
    if (s.voice_idx < 0 || !s.buffer || s.samples == 0)
        return;
    Voice& v = e.voices[s.voice_idx];
    sl_voice_source src{};
    src.struct_size = sizeof src;
    src.data = s.buffer;
    src.size = s.bytes;
    src.looping = 1;
    src.stream = 1;

    if (s.type == 0) {
        src.format = (e.flags & SL_NEWSYX_STREAMS_CONSOLE_ORDER) ? SL_VOICE_FORMAT_PCM16_BE : SL_VOICE_FORMAT_PCM16_LE;
        src.current = 0;
        src.loop = 0;
        src.end = s.samples - 1u;
    } else {
        src.format = SL_VOICE_FORMAT_DSP_ADPCM;
        std::memcpy(src.coefs, s.adpcm_coefs, sizeof src.coefs);
        s.loop_ps = static_cast<const uint8_t*>(s.buffer)[0];
        src.adpcm.pred_scale = s.loop_ps;
        src.adpcm.yn1 = 0;
        src.adpcm.yn2 = 0;
        src.loop_adpcm.pred_scale = s.loop_ps;
        src.loop_adpcm.yn1 = 0;
        src.loop_adpcm.yn2 = 0;
        src.current = 2u;
        src.loop = 2u;
        src.end = adpcm_end_nibble(s.samples, s.bytes);
    }

    sl_result r = sl_voice_set_source(v.core_voice, &src);
    if (r != SL_OK) {
        note_voice_error(e, r, "stream set_source");
        return;
    }
    s.state = 2;
    push_stream_params(e, s);
    r = sl_voice_start(v.core_voice);
    if (r != SL_OK)
        note_voice_error(e, r, "stream start");
}

uint32_t stream_current_sample(const Engine& e, const StreamSlot& s) {
    if (s.voice_idx < 0)
        return 0;
    sl_voice_state st{};
    st.struct_size = sizeof st;
    if (sl_voice_get_state(e.voices[s.voice_idx].core_voice, &st) != SL_OK || st.running == 0)
        return 0;
    if (s.type == 0)
        return st.current < s.samples ? st.current : 0u;
    // DSP-ADPCM nibble address -> sample index, rounded down to 14-sample ADPCM frame.
    uint32_t pos = (st.current >> 4) * 14u;
    const uint32_t off = st.current & 0xFu;
    if (off >= 2u)
        pos += off - 2u;
    pos = (pos / 14u) * 14u;
    return pos < s.samples ? pos : 0u;
}

} // namespace

void stream_init(Engine& e) {
    e.stream_slot_mask = 0;
    e.stream_poll_countdown = 0;
    e.next_stream_id = 0;
    for (auto& s : e.streams)
        s = StreamSlot{};
}

void stream_shutdown(Engine& e) {
    uint64_t mask = e.stream_slot_mask;
    while (mask) {
        const uint32_t i = static_cast<uint32_t>(std::countr_zero(mask));
        mask &= mask - 1;
        if (e.streams[i].voice_idx >= 0)
            synth_release_stream_voice(e, e.streams[i].voice_idx);
        e.streams[i] = StreamSlot{};
    }
    e.stream_slot_mask = 0;
}

void stream_step_frame(Engine& e) {
    if (e.stream_slot_mask == 0)
        return;

    const bool poll_callbacks = (e.stream_poll_countdown == 0);
    if (poll_callbacks)
        e.stream_poll_countdown = 3; // every 4 frames = 20 ms (MusyX streamCallDelay = 3)
    else
        --e.stream_poll_countdown;

    uint64_t mask = e.stream_slot_mask;
    while (mask) {
        const uint32_t i = static_cast<uint32_t>(std::countr_zero(mask));
        mask &= mask - 1;
        StreamSlot& s = e.streams[i];
        if (!s.allocated)
            continue;

        if (s.state == 1) {
            start_stream_voice(e, s);
            continue;
        }
        if (s.state != 2)
            continue;
        if (s.mix_dirty)
            push_stream_params(e, s);
        if (!poll_callbacks || !s.update_fn)
            continue;

        const uint32_t cpos = stream_current_sample(e, s);
        if (s.last_pos == cpos)
            continue;

        uint32_t filled = 0;
        auto* buf8 = static_cast<uint8_t*>(s.buffer);
        auto* buf16 = static_cast<int16_t*>(s.buffer);

        if (s.last_pos < cpos) {
            if (s.type == 0) {
                filled = s.update_fn(buf16 + s.last_pos, cpos - s.last_pos, nullptr, 0, s.user);
            } else {
                const uint32_t off = (s.last_pos / 14u) * 8u;
                filled = s.update_fn(buf8 + off, cpos - s.last_pos, nullptr, 0, s.user);
            }
        } else if (cpos == 0) {
            if (s.type == 0) {
                filled = s.update_fn(buf16 + s.last_pos, s.samples - s.last_pos, nullptr, 0, s.user);
            } else {
                const uint32_t off = (s.last_pos / 14u) * 8u;
                filled = s.update_fn(buf8 + off, s.samples - s.last_pos, nullptr, 0, s.user);
            }
        } else {
            if (s.type == 0) {
                filled = s.update_fn(buf16 + s.last_pos, s.samples - s.last_pos, buf16, cpos, s.user);
            } else {
                const uint32_t off = (s.last_pos / 14u) * 8u;
                filled = s.update_fn(buf8 + off, s.samples - s.last_pos, buf8, cpos, s.user);
            }
        }

        if (s.state == 2) {
            if (filled != 0 && s.samples != 0)
                s.last_pos = (s.last_pos + filled) % s.samples;
            if (s.type == 1 && (s.flags & 0x20000u) == 0)
                refresh_adpcm_loop_ps(e, s);
        }
    }
}

void stream_output_mode_changed(Engine& e) {
    uint64_t mask = e.stream_slot_mask;
    while (mask) {
        const uint32_t i = static_cast<uint32_t>(std::countr_zero(mask));
        mask &= mask - 1;
        StreamSlot& s = e.streams[i];
        s.pan = s.org_pan;
        s.span = s.org_span;
        apply_output_mode_to_pan(e, s.pan, s.span);
        if (s.state == 2)
            push_stream_params(e, s);
    }
}

uint32_t stream_alloc_length(uint32_t samples, uint32_t flags) {
    if (flags & 1u)
        return ((((samples + 13u) / 7u * 4u) & ~7u) + 31u) & ~31u;
    return ((samples * 2u) + 31u) & ~31u;
}

uint32_t stream_alloc_ex(Engine& e, uint8_t prio, void* buffer, uint32_t samples, uint32_t frq, uint8_t vol,
                         uint8_t pan, uint8_t span, uint8_t auxa, uint8_t auxb, uint8_t studio, uint32_t flags,
                         sl_newsyx_stream_update_callback update_fn, uint32_t user,
                         const sl_newsyx_adpcm_stream_info* adpcm_info) {
    if (!e.initialized || !buffer || samples == 0)
        return kInvalidId;

    int32_t slot = -1;
    for (uint32_t i = 0; i < kMaxVoices; ++i) {
        if (!e.streams[i].allocated) {
            slot = static_cast<int32_t>(i);
            break;
        }
    }
    if (slot < 0)
        return kInvalidId;

    uint32_t stid;
    do {
        stid = e.next_stream_id++;
        if (stid == kInvalidId)
            stid = e.next_stream_id++;
    } while (find_stream_by_id(e, stid) >= 0);

    StreamSlot& s = e.streams[slot];
    s = StreamSlot{};
    s.allocated = true;
    s.state = 3; // inactive until activated
    s.stid = stid;
    s.flags = flags;
    s.buffer = buffer;
    s.samples = samples;
    s.bytes = stream_alloc_length(samples, flags);
    s.update_fn = update_fn;
    s.user = user;
    s.voice_idx = -1;
    s.type = (flags & 1u) ? 1u : 0u;
    if (s.type == 1 && adpcm_info) {
        for (uint32_t j = 0; j < 8; ++j) {
            s.adpcm_coefs[2 * j] = adpcm_info->coef_tab[j][0];
            s.adpcm_coefs[2 * j + 1] = adpcm_info->coef_tab[j][1];
        }
    }
    s.frq = frq;
    s.studio = studio < e.num_studios ? studio : 0u;
    s.prio = prio;
    s.org_pan = pan;
    s.org_span = span;
    s.pan = pan;
    s.span = span;
    apply_output_mode_to_pan(e, s.pan, s.span);
    s.vol = vol;
    s.auxa = auxa;
    s.auxb = auxb;
    s.next_stream = kInvalidId;
    e.stream_slot_mask |= 1ull << slot;

    if ((flags & 0x10000u) == 0) {
        if (stream_activate(e, stid) == 0) {
            s.allocated = false;
            s.state = 0;
            e.stream_slot_mask &= ~(1ull << slot);
            return kInvalidId;
        }
    }
    return stid;
}

void stream_aram_update(Engine& e, uint32_t stid, uint32_t off1, uint32_t len1, uint32_t off2, uint32_t len2) {
    (void)off1;
    (void)len1;
    (void)off2;
    (void)len2;
    // Zero-copy: core reads directly from stream->buffer! Only refresh ADPCM loop predictor header if ADPCM.
    const int32_t idx = find_stream_by_id(e, stid);
    if (idx < 0)
        return;
    StreamSlot& s = e.streams[idx];
    if (s.type == 1)
        refresh_adpcm_loop_ps(e, s);
}

void stream_mix_param(Engine& e, uint32_t stid, uint8_t vol, uint8_t pan, uint8_t span, uint8_t auxa, uint8_t auxb) {
    const int32_t idx = find_stream_by_id(e, stid);
    if (idx < 0)
        return;
    StreamSlot& s = e.streams[idx];
    s.org_pan = pan;
    s.org_span = span;
    s.pan = pan;
    s.span = span;
    apply_output_mode_to_pan(e, s.pan, s.span);
    s.vol = vol;
    s.auxa = auxa;
    s.auxb = auxb;
    if (s.state == 2)
        push_stream_params(e, s);
    else
        s.mix_dirty = true;
    if (s.next_stream != kInvalidId)
        stream_mix_param(e, s.next_stream, vol, pan, span, auxa, auxb);
}

void stream_set_frq(Engine& e, uint32_t stid, uint32_t frq) {
    const int32_t idx = find_stream_by_id(e, stid);
    if (idx < 0)
        return;
    StreamSlot& s = e.streams[idx];
    s.frq = frq;
    if (s.state == 2)
        push_stream_params(e, s);
    else
        s.mix_dirty = true;
}

uint32_t stream_activate(Engine& e, uint32_t stid) {
    const int32_t idx = find_stream_by_id(e, stid);
    if (idx < 0)
        return 0;
    StreamSlot& s = e.streams[idx];
    if (s.state == 3) {
        const int32_t v = synth_reserve_stream_voice(e, s.prio);
        if (v < 0)
            return 0;
        s.voice_idx = static_cast<int8_t>(v);
        s.last_pos = 0;
        s.state = 1;
        return 1;
    }
    return s.state != 0 ? 1u : 0u;
}

void stream_deactivate(Engine& e, uint32_t stid) {
    const int32_t idx = find_stream_by_id(e, stid);
    if (idx < 0)
        return;
    StreamSlot& s = e.streams[idx];
    if (s.state == 1 || s.state == 2) {
        if (s.voice_idx >= 0) {
            synth_release_stream_voice(e, s.voice_idx);
            s.voice_idx = -1;
        }
        s.state = 3;
    }
}

void stream_free(Engine& e, uint32_t stid) {
    const int32_t idx = find_stream_by_id(e, stid);
    if (idx < 0)
        return;
    StreamSlot& s = e.streams[idx];
    if (s.voice_idx >= 0) {
        synth_release_stream_voice(e, s.voice_idx);
        s.voice_idx = -1;
    }
    s = StreamSlot{};
    e.stream_slot_mask &= ~(1ull << idx);
}

} // namespace sonar::newsyx
