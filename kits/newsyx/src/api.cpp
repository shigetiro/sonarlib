// SPDX-License-Identifier: GPL-3.0-or-later
// Public sl_newsyx_* C11 API and C-linkage MusyX 2.0 symbol definitions.
#include "internal.hpp"

#include <sonar/base/sized.h>
#include <sonar/log.h>
#include <sonar/os.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace sonar::newsyx {
namespace {

constexpr const char* kLogModule = "newsyx";

Engine g_engine;

void core_frame_trampoline(void* user, uint64_t frame_num) {
    (void)user;
    (void)frame_num;
    sl_newsyx_frame();
}

sl_result start_core_audio(Engine& e) {
    sl_audio_desc d{};
    d.struct_size = sizeof d;
    d.tier = SL_AUDIO_TIER_EXACT;
    d.pacing = sl_os_is_started() ? SL_AUDIO_PACE_ALARM : SL_AUDIO_PACE_MANUAL;
    d.console_rate = kConsoleRate;
    d.frame_samples = kFrameSamples;
    d.max_voices = e.num_voices != 0 ? e.num_voices : kMaxVoices;
    d.frame_fn = core_frame_trampoline;
    d.frame_user = nullptr;
    d.sink = (sl_os_is_started() && sl_os_is_deterministic()) ? SL_AUDIO_SINK_NULL : SL_AUDIO_SINK_DEVICE;
    sl_result r = sl_audio_init(&d);
    if (r != SL_OK && d.sink == SL_AUDIO_SINK_DEVICE) {
        d.sink = SL_AUDIO_SINK_NULL;
        r = sl_audio_init(&d);
    }
    return r;
}

bool ensure_core_voices(Engine& e) {
    bool started_now = false;
    if (!sl_audio_is_initialized()) {
        const sl_result r = start_core_audio(e);
        if (r != SL_OK) {
            SL_ERROR(kLogModule, "sndInit: could not start core audio (%s)", sl_result_string(r));
            return false;
        }
        e.started_core_audio = true;
        started_now = true;
    }

    for (uint32_t i = 0; i < kMaxVoices; ++i) {
        if (i >= e.num_voices) {
            if (e.voices[i].core_voice.id != 0) {
                sl_voice_destroy(e.voices[i].core_voice);
                e.voices[i].core_voice = {};
            }
            continue;
        }
        sl_voice_state st{};
        st.struct_size = sizeof st;
        if (e.voices[i].core_voice.id == 0 || sl_voice_get_state(e.voices[i].core_voice, &st) == SL_ERROR_NOT_FOUND) {
            e.voices[i].core_voice = sl_voice_create();
            if (e.voices[i].core_voice.id == 0) {
                SL_ERROR(kLogModule, "sndInit: core audio out of voices at %u/%u", i,
                         static_cast<unsigned>(e.num_voices));
                for (uint32_t k = 0; k < i; ++k) {
                    sl_voice_destroy(e.voices[k].core_voice);
                    e.voices[k].core_voice = {};
                }
                if (started_now) {
                    sl_audio_shutdown();
                    e.started_core_audio = false;
                }
                return false;
            }
        } else {
            (void)sl_voice_stop(e.voices[i].core_voice);
        }
    }
    return true;
}

} // namespace

Engine& engine() { return g_engine; }

} // namespace sonar::newsyx

using namespace sonar::newsyx;

// ---- Public sl_newsyx_* C11 API ---------------------------------------------------------------------------------

extern "C" {

sl_result sl_newsyx_init(const sl_newsyx_desc* desc) {
    sl_newsyx_desc scratch{};
    if (desc && !(desc = SL_SIZED_READ(sl_newsyx_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;

    Engine& e = engine();
    if (e.configured)
        return SL_ERROR_ALREADY_INITIALIZED;
    if (desc) {
        if ((desc->flags & ~SL_NEWSYX_VALID_FLAGS) != 0)
            return SL_ERROR_INVALID_ARGUMENT;
        if (desc->max_voices > kMaxVoices || desc->max_studios > kMaxStudios)
            return SL_ERROR_INVALID_ARGUMENT;
    }

    e.tables.init();
    e.flags = desc ? desc->flags : 0u;
    e.max_voices_cap = desc ? desc->max_voices : 0u;
    e.max_studios_cap = desc ? desc->max_studios : 0u;
    e.aux_ram_max_bytes = desc ? desc->aux_ram_max_bytes : 0u;
    e.aux_ram_reserve_bytes = desc ? desc->aux_ram_reserve_bytes : 0u;
    e.vfs_cache_bytes = desc ? desc->vfs_cache_bytes : 0u;
    e.stats = sl_newsyx_stats{};
    e.voice_err_logged = false;
    e.aux_err_logged = false;
    bank_acquire_aux_ram(e);
    e.configured = true;
    return SL_OK;
}

void sl_newsyx_frame(void) {
    Engine& e = engine();
    if (!e.initialized)
        return;
    ++e.stats.frames;

    if (!e.studio_synced)
        aux_sync_studio(e);

    // O(1) idle fast path: when zero voices, zero streams, and zero faders are active, do literally nothing!
    if (e.active_voice_mask == 0 && e.stream_slot_mask == 0 && e.active_fader_mask == 0 && e.pause_fader_mask == 0) {
        e.clock_time += kFrameTimeUnits;
        ++e.stats.idle_frames;
        return;
    }

    synth_step_frame(e);
    stream_step_frame(e);
}

void sl_newsyx_shutdown(void) {
    Engine& e = engine();
    const int irq = sl_os_irq_disable();
    e.initialized = false;
    sl_os_irq_restore(irq);

    stream_shutdown(e);
    aux_shutdown(e);
    synth_shutdown(e);
    bank_shutdown(e);
    seq_shutdown(e);

    if (e.started_core_audio) {
        sl_audio_shutdown();
        e.started_core_audio = false;
    }

    e.configured = false;
    e.flags = 0;
    e.max_voices_cap = 0;
    e.max_studios_cap = 0;
    e.aux_ram_max_bytes = 0;
    e.aux_ram_reserve_bytes = 0;
    e.vfs_cache_bytes = 0;
    e.num_voices = 0;
    e.num_studios = 0;
    e.hooks = {};
    e.stats = {};
    e.voice_err_logged = false;
    e.aux_err_logged = false;
}

sl_result sl_newsyx_get_stats(sl_newsyx_stats* stats) {
    if (!stats)
        return SL_ERROR_INVALID_ARGUMENT;
    Engine& e = engine();
    const int irq = sl_os_irq_disable();
    sl_newsyx_stats copy = e.stats;
    sl_os_irq_restore(irq);
    copy.struct_size = static_cast<uint32_t>(sizeof(sl_newsyx_stats));
    return SL_SIZED_WRITE(sl_newsyx_stats, stats, copy) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

const void* sl_newsyx_bind_samp_vfs(const char* vfs_path, uint64_t file_offset, uint32_t file_size) {
    Engine& e = engine();
    if (!vfs_path || !vfs_path[0] || file_size == 0) {
        e.bound_vfs_active = false;
        e.bound_vfs_path[0] = '\0';
        e.bound_vfs_offset = 0;
        e.bound_vfs_size = 0;
        return nullptr;
    }
    std::snprintf(e.bound_vfs_path, sizeof e.bound_vfs_path, "%s", vfs_path);
    e.bound_vfs_offset = file_offset;
    e.bound_vfs_size = file_size;
    e.bound_vfs_active = true;
    return reinterpret_cast<const void*>(kSampVfsToken);
}

uint32_t sl_newsyx_push_group(const void* project, size_t project_size, uint16_t group_id, const void* samples,
                              size_t samples_size, const void* sdir, size_t sdir_size, const void* pool,
                              size_t pool_size) {
    const int irq = sl_os_irq_disable();
    const uint32_t ok = bank_push_group(engine(), project, project_size, group_id, samples, samples_size, nullptr, 0, 0,
                                        sdir, sdir_size, pool, pool_size);
    sl_os_irq_restore(irq);
    return ok;
}

uint32_t sl_newsyx_push_group_vfs(const void* project, size_t project_size, uint16_t group_id,
                                  const char* samp_vfs_path, uint64_t samp_offset, uint32_t samp_size, const void* sdir,
                                  size_t sdir_size, const void* pool, size_t pool_size) {
    const int irq = sl_os_irq_disable();
    const uint32_t ok = bank_push_group(engine(), project, project_size, group_id, nullptr, 0, samp_vfs_path,
                                        samp_offset, samp_size, sdir, sdir_size, pool, pool_size);
    sl_os_irq_restore(irq);
    return ok;
}

uint32_t sl_newsyx_pop_group(void) {
    const int irq = sl_os_irq_disable();
    const uint32_t ok = bank_pop_group(engine());
    sl_os_irq_restore(irq);
    return ok;
}

uint32_t sl_newsyx_fx_start(uint16_t fx_id, uint8_t vol, uint8_t pan, uint8_t studio,
                            const sl_newsyx_parameter_info* para_info) {
    const int irq = sl_os_irq_disable();
    const uint32_t vid = synth_fx_start(engine(), fx_id, vol, pan, studio, para_info);
    sl_os_irq_restore(irq);
    return vid;
}

uint32_t sl_newsyx_fx_check(uint32_t vid) {
    const int irq = sl_os_irq_disable();
    const uint32_t r = synth_fx_check(engine(), vid);
    sl_os_irq_restore(irq);
    return r;
}

int32_t sl_newsyx_fx_ctrl(uint32_t vid, uint8_t ctrl, uint8_t value) {
    const int irq = sl_os_irq_disable();
    const int32_t r = synth_fx_ctrl(engine(), vid, ctrl, value);
    sl_os_irq_restore(irq);
    return r;
}

int32_t sl_newsyx_fx_ctrl14(uint32_t vid, uint8_t ctrl, uint16_t value) {
    const int irq = sl_os_irq_disable();
    const int32_t r = synth_fx_ctrl14(engine(), vid, ctrl, value);
    sl_os_irq_restore(irq);
    return r;
}

int32_t sl_newsyx_fx_key_off(uint32_t vid) {
    const int irq = sl_os_irq_disable();
    const int32_t r = synth_fx_key_off(engine(), vid);
    sl_os_irq_restore(irq);
    return r;
}

void sl_newsyx_volume(uint8_t volume, uint16_t time_ms, uint8_t vgroup) {
    const int irq = sl_os_irq_disable();
    synth_set_volume(engine(), volume, time_ms, vgroup, 0, kInvalidId);
    sl_os_irq_restore(irq);
}

void sl_newsyx_output_mode(int32_t mode) {
    const int irq = sl_os_irq_disable();
    synth_set_output_mode(engine(), mode);
    sl_os_irq_restore(irq);
}

// ---- MusyX 2.0 C-Linkage Symbols --------------------------------------------------------------------------------

void sndSetHooks(sl_newsyx_hooks* hooks) {
    if (hooks)
        engine().hooks = *hooks;
}

int32_t sndInit(uint8_t voices, uint8_t music, uint8_t sfx, uint8_t studios, uint32_t flags, uint32_t aram_size) {
    (void)aram_size;
    Engine& e = engine();
    if (!e.configured) {
        if (sl_newsyx_init(nullptr) != SL_OK)
            return -1;
    }

    const int irq = sl_os_irq_disable();
    e.initialized = false;
    sl_os_irq_restore(irq);

    uint32_t nv = voices == 0 ? 1u : (voices > kMaxVoices ? kMaxVoices : voices);
    if (e.max_voices_cap != 0 && nv > e.max_voices_cap)
        nv = e.max_voices_cap;
    uint32_t ns = studios == 0 ? 1u : (studios > kMaxStudios ? kMaxStudios : studios);
    if (e.max_studios_cap != 0 && ns > e.max_studios_cap)
        ns = e.max_studios_cap;

    e.num_voices = static_cast<uint8_t>(nv);
    e.num_studios = static_cast<uint8_t>(ns);
    e.max_music = music;
    e.max_sfx = sfx;

    if (!ensure_core_voices(e))
        return -1;

    const int irq2 = sl_os_irq_disable();
    bank_init(e);
    synth_init(e);
    stream_init(e);
    aux_init(e);
    seq_init(e);
    aux_activate_studio(e, 0, true, (flags & 1u) ? 1u : 0u);
    e.initialized = true;
    sl_os_irq_restore(irq2);

    aux_sync_studio(e);
    return 0;
}

void sndQuit(void) {
    Engine& e = engine();
    const int irq = sl_os_irq_disable();
    e.initialized = false;
    stream_shutdown(e);
    aux_shutdown(e);
    synth_shutdown(e);
    bank_shutdown(e);
    sl_os_irq_restore(irq);
}

uint32_t sndPushGroup(void* prj_data, uint16_t gid, void* samples, void* sdir, void* pool) {
    return sl_newsyx_push_group(prj_data, 0, gid, samples, 0, sdir, 0, pool, 0);
}

uint32_t sndPopGroup(void) { return sl_newsyx_pop_group(); }

uint32_t sndFXStart(uint16_t fid, uint8_t vol, uint8_t pan) { return sl_newsyx_fx_start(fid, vol, pan, 0, nullptr); }

uint32_t sndFXStartParaInfo(uint16_t fid, uint8_t vol, uint8_t pan, uint8_t studio,
                            sl_newsyx_parameter_info* para_info) {
    return sl_newsyx_fx_start(fid, vol, pan, studio, para_info);
}

uint32_t sndFXCheck(uint32_t vid) { return sl_newsyx_fx_check(vid); }

int32_t sndFXCtrl(uint32_t vid, uint8_t ctrl, uint8_t value) { return sl_newsyx_fx_ctrl(vid, ctrl, value); }

int32_t sndFXCtrl14(uint32_t vid, uint8_t ctrl, uint16_t value) { return sl_newsyx_fx_ctrl14(vid, ctrl, value); }

int32_t sndFXKeyOff(int32_t vid) { return sl_newsyx_fx_key_off(static_cast<uint32_t>(vid)); }

void sndVolume(uint8_t volume, uint16_t time, uint8_t vgroup) { sl_newsyx_volume(volume, time, vgroup); }

void sndOutputMode(int32_t mode) { sl_newsyx_output_mode(mode); }

void sndSetAuxProcessingCallbacks(uint8_t studio, sl_newsyx_aux_callback aux_a, void* user_a, uint8_t midi_a,
                                  uint32_t seq_id_a, sl_newsyx_aux_callback aux_b, void* user_b, uint8_t midi_b,
                                  uint32_t seq_id_b) {
    const int irq = sl_os_irq_disable();
    aux_set_callbacks(engine(), studio, aux_a, user_a, midi_a, seq_id_a, aux_b, user_b, midi_b, seq_id_b);
    sl_os_irq_restore(irq);
}

void sndAuxCallbackPrepareReverbHI(sl_newsyx_reverb_hi* rev) { aux_prepare_reverb_hi(engine(), rev); }

void sndAuxCallbackReverbHI(uint8_t reason, sl_newsyx_aux_info* info, void* user) {
    aux_callback_reverb_hi(engine(), reason, info, user);
}

int32_t ReverbHICreate(sl_newsyx_reverb_hi* rev, float coloration, float time, float mix, float damping,
                       float pre_delay, float cross_talk) {
    if (!rev)
        return 0;
    rev->parameter_coloration = coloration;
    rev->parameter_time = time;
    rev->parameter_mix = mix;
    rev->parameter_damping = damping;
    rev->parameter_pre_delay = pre_delay;
    rev->parameter_cross_talk = cross_talk;
    aux_prepare_reverb_hi(engine(), rev);
    return 1;
}

uint32_t sndAuxCallbackPrepareChorus(sl_newsyx_aux_chorus* chorus) { return aux_prepare_chorus(engine(), chorus); }

void sndAuxCallbackChorus(uint8_t reason, sl_newsyx_aux_info* info, void* user) {
    aux_callback_chorus(engine(), reason, info, user);
}

uint32_t sndStreamAllocLength(uint32_t samples, uint32_t flags) { return stream_alloc_length(samples, flags); }

uint32_t sndStreamAllocEx(uint8_t prio, void* buffer, uint32_t samples, uint32_t frq, uint8_t vol, uint8_t pan,
                          uint8_t span, uint8_t auxa, uint8_t auxb, uint8_t studio, uint32_t flags,
                          sl_newsyx_stream_update_callback update_fn, uint32_t user,
                          sl_newsyx_adpcm_stream_info* adpcm_info) {
    const int irq = sl_os_irq_disable();
    const uint32_t stid = stream_alloc_ex(engine(), prio, buffer, samples, frq, vol, pan, span, auxa, auxb, studio,
                                          flags, update_fn, user, adpcm_info);
    sl_os_irq_restore(irq);
    return stid;
}

void sndStreamARAMUpdate(uint32_t stid, uint32_t off1, uint32_t len1, uint32_t off2, uint32_t len2) {
    const int irq = sl_os_irq_disable();
    stream_aram_update(engine(), stid, off1, len1, off2, len2);
    sl_os_irq_restore(irq);
}

void sndStreamMixParameter(uint32_t stid, uint8_t vol, uint8_t pan, uint8_t span, uint8_t fxvol) {
    const int irq = sl_os_irq_disable();
    stream_mix_param(engine(), stid, vol, pan, span, fxvol, 0);
    sl_os_irq_restore(irq);
}

void sndStreamMixParameterEx(uint32_t stid, uint8_t vol, uint8_t pan, uint8_t span, uint8_t auxa, uint8_t auxb) {
    const int irq = sl_os_irq_disable();
    stream_mix_param(engine(), stid, vol, pan, span, auxa, auxb);
    sl_os_irq_restore(irq);
}

void sndStreamFrq(uint32_t stid, uint32_t frq) {
    const int irq = sl_os_irq_disable();
    stream_set_frq(engine(), stid, frq);
    sl_os_irq_restore(irq);
}

void sndStreamFree(uint32_t stid) {
    const int irq = sl_os_irq_disable();
    stream_free(engine(), stid);
    sl_os_irq_restore(irq);
}

uint32_t sndStreamActivate(uint32_t stid) {
    const int irq = sl_os_irq_disable();
    const uint32_t ok = stream_activate(engine(), stid);
    sl_os_irq_restore(irq);
    return ok;
}

void sndStreamDeactivate(uint32_t stid) {
    const int irq = sl_os_irq_disable();
    stream_deactivate(engine(), stid);
    sl_os_irq_restore(irq);
}

uint32_t sndSeqPlayEx(uint16_t sgid, uint16_t sid, void* arrfile, void* play_para, uint8_t studio) {
    const int irq = sl_os_irq_disable();
    const uint32_t id = seq_play_ex(engine(), sgid, sid, arrfile, play_para, studio);
    sl_os_irq_restore(irq);
    return id;
}

void sndSeqSpeed(uint32_t seq_id, uint16_t speed) {
    const int irq = sl_os_irq_disable();
    seq_speed(engine(), seq_id, speed);
    sl_os_irq_restore(irq);
}

void sndSeqContinue(int32_t seq_id) {
    const int irq = sl_os_irq_disable();
    seq_continue(engine(), static_cast<uint32_t>(seq_id));
    sl_os_irq_restore(irq);
}

void sndSeqMute(int32_t seq_id, int32_t mask1, int32_t mask2) {
    const int irq = sl_os_irq_disable();
    seq_mute(engine(), static_cast<uint32_t>(seq_id), static_cast<uint32_t>(mask1), static_cast<uint32_t>(mask2));
    sl_os_irq_restore(irq);
}

void sndSeqVolume(uint8_t volume, uint16_t time, uint32_t seq_id, uint8_t mode) {
    const int irq = sl_os_irq_disable();
    seq_volume(engine(), volume, time, seq_id, mode);
    sl_os_irq_restore(irq);
}

void sndSeqStop(uint32_t seq_id) {
    const int irq = sl_os_irq_disable();
    seq_stop(engine(), seq_id);
    sl_os_irq_restore(irq);
}

void sndSeqPause(uint32_t seq_id) {
    const int irq = sl_os_irq_disable();
    seq_pause(engine(), seq_id);
    sl_os_irq_restore(irq);
}

void synthActivateStudio(uint8_t studio, uint32_t is_master, int32_t type) {
    const int irq = sl_os_irq_disable();
    aux_activate_studio(engine(), studio, is_master != 0, static_cast<uint8_t>(type));
    sl_os_irq_restore(irq);
}

void synthDeactivateStudio(uint8_t studio) {
    const int irq = sl_os_irq_disable();
    aux_deactivate_studio(engine(), studio);
    sl_os_irq_restore(irq);
}

void synthAddStudioInput(uint8_t studio, sl_newsyx_studio_input* in_desc) {
    (void)studio;
    (void)in_desc;
}

void synthRemoveStudioInput(uint8_t studio, sl_newsyx_studio_input* in_desc) {
    (void)studio;
    (void)in_desc;
}

uint16_t sndRand(void) { return next_rand(engine()); }

int16_t sndSin(uint16_t angle) {
    Engine& e = engine();
    e.tables.init();
    return e.tables.sin12(angle);
}

void* sndBSearch(void* key, void* base, int32_t num, int32_t len, int32_t (*cmp)(void*, void*)) {
    if (!base || !cmp || num <= 0 || len <= 0)
        return nullptr;
    int32_t lo = 0;
    int32_t hi = num - 1;
    auto* bytes = static_cast<uint8_t*>(base);
    while (lo <= hi) {
        const int32_t mid = lo + ((hi - lo) >> 1);
        void* elem = bytes + static_cast<size_t>(mid) * static_cast<size_t>(len);
        const int32_t c = cmp(key, elem);
        if (c == 0)
            return elem;
        if (c < 0)
            hi = mid - 1;
        else
            lo = mid + 1;
    }
    return nullptr;
}

void sndConvertMs(uint32_t* time) {
    if (time)
        *time <<= 8;
}

void sndConvertTicks(uint32_t* out, int32_t seq_id) {
    if (!out)
        return;
    Engine& e = engine();
    const uint32_t idx = seq_get_private_id(e, static_cast<uint32_t>(seq_id));
    const uint32_t set = idx < kMaxMidiSets ? idx : 8u;
    const uint32_t tps = e.ticks_per_second[set][0];
    if (tps == 0) {
        *out = 0;
        return;
    }
    *out = static_cast<uint32_t>(((static_cast<uint64_t>(*out) << 16) / tps * 1000u) >> 5);
}

uint32_t sndConvert2Ms(uint32_t time) { return time >> 8; }

int32_t sndPitchUpOne(int32_t current) { return pitch_up_one(current); }

uint32_t sndGetPitch(uint8_t note, uint32_t smp_info) {
    Engine& e = engine();
    e.tables.init();
    return get_note_pitch(e, note, smp_info);
}

} // extern "C"
