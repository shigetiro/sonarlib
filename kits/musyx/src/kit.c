// SPDX-License-Identifier: GPL-3.0-or-later
/* The kit's own: its set-up and shutdown, core audio's start with the layer's core voices, and the heard studio on
   core's buses, its mode and its aux callbacks as core's aux effects.

   The aux callbacks. salHandleAuxProcessing ran after the frame's command list was built and called each active
   studio's callbacks on the third of the bus's three buffers, (salAuxFrame + 2) % 3, the one the DSP had filled
   with the frame before's sends, in the DSP's 32-bit units; the DSP added what a callback left to the main buses
   the frame after. Core runs an aux effect before the frame callback on the frame before's sends and adds what it
   leaves two frames after them, so the kit runs the heard studio's callback there, on the same buffer of the
   studio's, with core's floats converted to the 32-bit units, 32768 to 1.0 and rounded to the nearest, and back.
   salAuxFrame there has the value it had in salHandleAuxProcessing, since the frame advances it at its end.

   Adapted in part (run_aux, from salHandleAuxProcessing) from pso-decomp (https://github.com/zeroz41/pso-decomp,
   commit af26353e60, MIT, copyright 2026 zeroz41 and all pso-decomp contributors): src/musyx/runtime/
   hw_dspctrl.c. Its notice is in internal.h. */
#include "internal.h"

#include <sonar/base/sized.h>
#include <sonar/mem.h>
#include <sonar/os.h>

#include <string.h>

static const char* const log_module = "musyx";

u8* sl_mx_aram;
u32 sl_mx_aram_size;
u32 sl_mx_aram_base;
void (*sl_mx_aram_read_cb)(void* user, uint32_t ar_addr, void* dst, uint32_t size);
void (*sl_mx_aram_write_cb)(void* user, uint32_t ar_addr, const void* src, uint32_t size);
void (*sl_mx_aram_zero_cb)(void* user, uint32_t ar_addr, uint32_t size);
sl_result (*sl_mx_aram_map_cb)(void* user, uint32_t ar_addr, uint32_t size, const char* vfs_path, uint64_t file_offset);
void (*sl_mx_aram_unmap_cb)(void* user, uint32_t ar_addr, uint32_t size);
u32 sl_mx_aram_spu_size;
void* sl_mx_aram_user;
const char* sl_mx_samp_vfs_path;
sl_file sl_mx_samp_vfs_file;
uint64_t sl_mx_samp_vfs_offset;
u32 sl_mx_samp_vfs_size;
u32 sl_mx_flags;
int sl_mx_ready;
int sl_mx_running;
sl_musyx_stats sl_mx_stats;

/* The ARAM base the SDK lets a game allocate from first, ARGetBaseAddress's on the console. */
#define SL_MX_DEFAULT_BASE 0x4000u

/* The kit's own ARAM, when sl_musyx_init was given none. */
static sl_mem_arena own_aram;
/* Nonzero when hwInit started core audio, so sl_musyx_shutdown stops it. */
static int started_audio;
/* The layer's core voices by voice number, kept across hwInit calls. */
static sl_voice core_voices[SL_MX_VOICES_MAX];
/* What core was last given for the heard studio: nonzero once given, the mode, and which aux buses run the kit's
   effect. */
static int studio_given;
static sl_audio_mode given_mode;
static int given_aux[2];
static int aux_logged;
static int studio_logged;

/* Per-aux-bus activity tracking: once an aux effect has received silence and produced all-zero 32-bit DSP output for
   SL_MX_AUX_TAIL_FRAMES consecutive 5 ms frames (320 ms, exceeding MusyX's longest ReverbHI comb + predelay line),
   skip calling the effect on further all-zero frames until non-zero input arrives or the callback changes. */
#define SL_MX_AUX_TAIL_FRAMES 64u
static u32 aux_tail[2];
static SND_AUX_CALLBACK aux_last_fn[2];
static void* aux_last_user[2];

/* ---- Aux callbacks -------------------------------------------------------------------------------------------- */

/* A sample of core's in the DSP's 32-bit units: rounded to the nearest, halves away from zero, saturating. */
static s32 to_dsp(float x) {
    const f32 scaled = x * 32768.0f;
    if (scaled == 0.0f)
        return 0;
    /* In (-4194304.0f, 4194304.0f) (|x| < 128.0, covering all normal audio), single-precision ±0.5f is bit-exact
       and avoids 64-bit double mode switches on single-precision FPU targets. */
    if (scaled > -4194304.0f && scaled < 4194304.0f)
        return (s32)(scaled < 0.0f ? scaled - 0.5f : scaled + 0.5f);
    return sl_mx_f2i(scaled < 0.0f ? (f64)scaled - 0.5 : (f64)scaled + 0.5);
}

/* Core's aux effect on bus A or B (user): the heard studio's callback, as salHandleAuxProcessing called it. */
static void run_aux(void* user, float* const* channels, uint32_t channel_count, uint32_t frames, uint32_t rate) {
    const uintptr_t bus = (uintptr_t)user;
    DSPstudioinfo* const heard = sl_mx_heard_studio();
    SND_AUX_CALLBACK handler = NULL;
    void* handler_user = NULL;
    SND_AUX_INFO info;
    s32* work;
    s32* lines[3];
    uint32_t c;
    uint32_t i;
    int in_nonzero = 0;
    u32 out_or = 0;

    (void)rate;
    if (heard != NULL) {
        if (bus == SL_AUDIO_AUX_A) {
            handler = heard->auxAHandler;
            handler_user = heard->auxAUser;
        } else if (heard->type == SND_STUDIO_TYPE_STD) {
            handler = heard->auxBHandler;
            handler_user = heard->auxBUser;
        }
    }
    if (handler == NULL || !sl_mx_running || sndActive == 0 || frames != SL_MX_FRAME_SAMPLES || channel_count < 3) {
        if (handler != NULL) {
            ++sl_mx_stats.aux_skipped;
            if ((frames != SL_MX_FRAME_SAMPLES || channel_count < 3) && !aux_logged) {
                aux_logged = 1;
                SL_WARN(log_module,
                        "aux callbacks run on frames of 160 samples at the Exact tier; a frame of %u samples in %u "
                        "channels is not run, and the bus returns nothing",
                        (unsigned)frames, (unsigned)channel_count);
            }
        }
        for (c = 0; c < channel_count; ++c)
            memset(channels[c], 0, (size_t)frames * sizeof(float));
        return;
    }
    if (bus < 2u && (handler != aux_last_fn[bus] || handler_user != aux_last_user[bus])) {
        aux_last_fn[bus] = handler;
        aux_last_user[bus] = handler_user;
        /* Probe once on activation so generator callbacks stay alive while idle reverb/chorus go dormant at once. */
        aux_tail[bus] = 1u;
    }
    for (c = 0; c < 3 && !in_nonzero; ++c) {
        const float* const ch = channels[c];
        for (i = 0; i < SL_MX_FRAME_SAMPLES; ++i) {
            if (ch[i] != 0.0f) {
                in_nonzero = 1;
                break;
            }
        }
    }
    if (!in_nonzero && bus < 2u && aux_tail[bus] == 0u) {
        for (c = 3; c < channel_count; ++c)
            memset(channels[c], 0, (size_t)frames * sizeof(float));
        return;
    }
    work = (bus == SL_AUDIO_AUX_A ? heard->auxA : heard->auxB)[(salAuxFrame + 2) % 3];
    lines[0] = work;
    lines[1] = work + SL_MX_FRAME_SAMPLES;
    lines[2] = work + 2u * SL_MX_FRAME_SAMPLES;
    if (in_nonzero) {
        if (bus < 2u)
            aux_tail[bus] = SL_MX_AUX_TAIL_FRAMES;
        for (c = 0; c < 3; ++c) {
            for (i = 0; i < SL_MX_FRAME_SAMPLES; ++i)
                lines[c][i] = to_dsp(channels[c][i]);
        }
    } else {
        memset(work, 0, 3u * SL_MX_FRAME_SAMPLES * sizeof(s32));
    }
    memset(&info, 0, sizeof info);
    info.data.buffer_update.left = lines[0];
    info.data.buffer_update.right = lines[1];
    info.data.buffer_update.surround = lines[2];
    handler(0, &info, handler_user);
    for (c = 0; c < 3; ++c) {
        for (i = 0; i < SL_MX_FRAME_SAMPLES; ++i) {
            const s32 v = lines[c][i];
            out_or |= (u32)v;
            channels[c][i] = (f32)v * (1.0f / 32768.0f);
        }
    }
    if (bus < 2u) {
        if (out_or != 0u)
            aux_tail[bus] = SL_MX_AUX_TAIL_FRAMES;
        else if (!in_nonzero && aux_tail[bus] > 0u)
            --aux_tail[bus];
    }
    for (c = 3; c < channel_count; ++c)
        memset(channels[c], 0, (size_t)frames * sizeof(float));
}

void sl_mx_update_studio(void) {
    const DSPstudioinfo* const heard = sl_mx_heard_studio();
    sl_audio_mode mode = studio_given ? given_mode : SL_AUDIO_MODE_SURROUND;
    int aux[2] = {0, 0};
    sl_result result;
    u32 b;

    if (heard != NULL) {
        mode = heard->type == SND_STUDIO_TYPE_STD ? SL_AUDIO_MODE_SURROUND : SL_AUDIO_MODE_SURROUND_REARS;
        aux[0] = heard->auxAHandler != NULL;
        aux[1] = heard->type == SND_STUDIO_TYPE_STD && heard->auxBHandler != NULL;
    }
    result = SL_OK;
    if (!studio_given || mode != given_mode) {
        result = sl_audio_set_mode(mode);
        if (result == SL_OK)
            given_mode = mode;
    }
    for (b = 0; b < 2 && result == SL_OK; ++b) {
        if (!studio_given || aux[b] != given_aux[b]) {
            result = sl_audio_set_aux((sl_audio_aux)b, aux[b] ? run_aux : NULL, (void*)(uintptr_t)b);
            if (result == SL_OK)
                given_aux[b] = aux[b];
        }
    }
    if (result != SL_OK) {
        /* Tried again next frame. */
        if (!studio_logged) {
            studio_logged = 1;
            SL_ERROR(log_module, "the heard studio's mode or aux callbacks could not be given to core (%s)",
                     sl_result_string(result));
        }
        return;
    }
    studio_given = 1;
}

/* ---- Core audio and voices ------------------------------------------------------------------------------------ */

/* Core's frame callback, the audio interface's interrupt. */
static void frame(void* user, uint64_t number) {
    (void)user;
    (void)number;
    sl_musyx_frame();
}

static void destroy_voices(void) {
    u32 i;
    for (i = 0; i < SL_MX_VOICES_MAX; ++i) {
        if (core_voices[i].id != 0)
            sl_voice_destroy(core_voices[i]);
        core_voices[i].id = 0;
    }
}

static sl_result start_core_audio(void) {
    sl_audio_desc desc = {SL_SIZE(sl_audio_desc)};
    sl_result result;
    desc.tier = SL_AUDIO_TIER_EXACT;
    desc.pacing = sl_os_is_started() ? SL_AUDIO_PACE_ALARM : SL_AUDIO_PACE_MANUAL;
    desc.console_rate = SL_MX_CONSOLE_RATE;
    desc.frame_samples = SL_MX_FRAME_SAMPLES;
    desc.max_voices = salNumVoices != 0 ? salNumVoices : SL_MX_VOICES_MAX;
    desc.frame_fn = frame;
    desc.frame_user = NULL;
    desc.sink = SL_AUDIO_SINK_DEVICE;
    if (sl_os_is_started() && sl_os_is_deterministic())
        desc.sink = SL_AUDIO_SINK_NULL;
    result = sl_audio_init(&desc);
    if (result != SL_OK && desc.sink == SL_AUDIO_SINK_DEVICE) {
        desc.sink = SL_AUDIO_SINK_NULL;
        result = sl_audio_init(&desc);
    }
    return result;
}

int sl_mx_start_audio(void) {
    int started_now = 0;
    u32 i;

    if (!sl_audio_is_initialized()) {
        const sl_result result = start_core_audio();
        if (result != SL_OK) {
            SL_ERROR(log_module, "hwInit: audio did not start (%s)", sl_result_string(result));
            return 0;
        }
        started_audio = 1;
        started_now = 1;
    }
    studio_given = 0;
    for (i = 0; i < SL_MX_VOICES_MAX; ++i) {
        sl_voice_state state = {SL_SIZE(sl_voice_state)};
        if (i >= salNumVoices) {
            if (core_voices[i].id != 0)
                sl_voice_destroy(core_voices[i]);
            core_voices[i].id = 0;
            continue;
        }
        if (core_voices[i].id == 0 || sl_voice_get_state(core_voices[i], &state) == SL_ERROR_NOT_FOUND) {
            core_voices[i] = sl_voice_create();
            if (core_voices[i].id == 0) {
                SL_ERROR(log_module, "hwInit: core has no voice for the layer's voice %u of %u", (unsigned)i,
                         (unsigned)salNumVoices);
                destroy_voices();
                if (started_now) {
                    sl_audio_shutdown();
                    started_audio = 0;
                }
                return 0;
            }
        } else {
            sl_voice_stop(core_voices[i]);
        }
        dspVoice[i].voice = core_voices[i];
    }
    return 1;
}

/* ---- Set-up and shutdown -------------------------------------------------------------------------------------- */

sl_result sl_musyx_init(const sl_musyx_desc* desc) {
    sl_musyx_desc scratch;
    void* aram;
    u32 size;
    u32 base;

    if (desc && !(desc = SL_SIZED_READ(sl_musyx_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    if (sl_mx_ready)
        return SL_ERROR_ALREADY_INITIALIZED;
    aram = desc ? desc->aram : NULL;
    size = desc ? desc->aram_size : 0u;
    base = desc && desc->aram_base != 0 ? desc->aram_base : SL_MX_DEFAULT_BASE;
    if (desc && (desc->flags & ~SL_MUSYX_STREAMS_CONSOLE_ORDER) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const int has_cb = desc != NULL && desc->aram_read != NULL && desc->aram_write != NULL;
    if (size > SL_MUSYX_ARAM_MAX || ((aram != NULL || has_cb) && size == 0))
        return SL_ERROR_INVALID_ARGUMENT;
    if (aram == NULL && !has_cb && size == 0)
        size = SL_MUSYX_ARAM_MAX;
    if (base % 32u != 0 || base > size || size - base < SL_MX_ZERO_BYTES)
        return SL_ERROR_INVALID_ARGUMENT;
    if (aram == NULL && !has_cb) {
        sl_mem_arena_desc arena = {SL_SIZE(sl_mem_arena_desc)};
        sl_mem_arena_info info = {SL_SIZE(sl_mem_arena_info)};
        arena.size = size;
        arena.kind = SL_MEM_ARENA_ARAM;
        arena.name = "musyx aram";
        own_aram = sl_mem_arena_create(&arena);
        if (own_aram.id == 0 || sl_mem_arena_get_info(own_aram, &info) != SL_OK) {
            sl_mem_arena_destroy(own_aram);
            own_aram.id = 0;
            return SL_ERROR_OUT_OF_MEMORY;
        }
        aram = info.base;
        memset(aram, 0, size);
    }
    sl_mx_aram = (u8*)aram;
    sl_mx_aram_size = size;
    sl_mx_aram_base = base;
    sl_mx_aram_read_cb = has_cb ? desc->aram_read : NULL;
    sl_mx_aram_write_cb = has_cb ? desc->aram_write : NULL;
    sl_mx_aram_zero_cb = has_cb ? desc->aram_zero : NULL;
    sl_mx_aram_map_cb = has_cb ? desc->aram_map_file : NULL;
    sl_mx_aram_unmap_cb = has_cb ? desc->aram_unmap : NULL;
    sl_mx_aram_spu_size = has_cb ? desc->aram_spu_size : 0u;
    sl_mx_aram_user = has_cb ? desc->aram_user : NULL;
    sl_mx_samp_vfs_path = NULL;
    sl_mx_samp_vfs_file.id = 0;
    sl_mx_samp_vfs_offset = 0;
    sl_mx_samp_vfs_size = 0;
    sl_mx_flags = desc ? desc->flags : 0u;
    memset(&sl_mx_stats, 0, sizeof sl_mx_stats);
    sl_mx_ready = 1;
    return SL_OK;
}

void sl_musyx_bind_samp_file(const char* vfs_path, uint64_t file_offset, uint32_t file_size) {
    if (sl_mx_samp_vfs_file.id != 0) {
        (void)sl_fs_close(sl_mx_samp_vfs_file);
        sl_mx_samp_vfs_file.id = 0;
    }
    sl_mx_samp_vfs_path = vfs_path;
    sl_mx_samp_vfs_offset = file_offset;
    sl_mx_samp_vfs_size = file_size;
    if (vfs_path != NULL && sl_mx_aram_spu_size != 0 && sl_mx_aram_write_cb != NULL) {
        sl_file f = {0};
        if (sl_fs_open(vfs_path, 0, &f) == SL_OK)
            sl_mx_samp_vfs_file = f;
    }
}

sl_result sl_mx_setup_default(void) {
    const sl_result result = sl_musyx_init(NULL);
    if (result != SL_OK)
        SL_ERROR(log_module, "hwInit: the kit could not be set up (%s)", sl_result_string(result));
    return result;
}

void sl_musyx_shutdown(void) {
    const int disabled = sl_os_irq_disable();
    u32 b;

    sl_mx_running = 0;
    sl_os_irq_restore(disabled);
    if (sl_audio_is_initialized()) {
        /* Only the buses the kit gave its effect: a port that started audio may run its own on the others. */
        for (b = 0; b < 2; ++b) {
            if (given_aux[b])
                sl_audio_set_aux((sl_audio_aux)b, NULL, NULL);
        }
    }
    destroy_voices();
    if (started_audio)
        sl_audio_shutdown();
    started_audio = 0;
    sl_mem_arena_destroy(own_aram);
    own_aram.id = 0;
    sl_mx_hardware_shutdown();
    sl_mx_dspctrl_shutdown();
    sl_mx_aram_shutdown();
    sl_mx_aram = NULL;
    sl_mx_aram_size = 0;
    sl_mx_aram_base = 0;
    sl_mx_aram_read_cb = NULL;
    sl_mx_aram_write_cb = NULL;
    sl_mx_aram_zero_cb = NULL;
    sl_mx_aram_map_cb = NULL;
    sl_mx_aram_unmap_cb = NULL;
    sl_mx_aram_spu_size = 0;
    sl_mx_aram_user = NULL;
    if (sl_mx_samp_vfs_file.id != 0) {
        (void)sl_fs_close(sl_mx_samp_vfs_file);
        sl_mx_samp_vfs_file.id = 0;
    }
    sl_mx_samp_vfs_path = NULL;
    sl_mx_samp_vfs_offset = 0;
    sl_mx_samp_vfs_size = 0;
    sl_mx_flags = 0;
    memset(&sl_mx_stats, 0, sizeof sl_mx_stats);
    sl_mx_ready = 0;
    studio_given = 0;
    given_mode = SL_AUDIO_MODE_STEREO;
    given_aux[0] = given_aux[1] = 0;
    aux_tail[0] = aux_tail[1] = 0;
    aux_last_fn[0] = aux_last_fn[1] = NULL;
    aux_last_user[0] = aux_last_user[1] = NULL;
    aux_logged = 0;
    studio_logged = 0;
}

sl_result sl_musyx_get_stats(sl_musyx_stats* stats) {
    sl_musyx_stats value;
    int disabled;

    if (stats == NULL)
        return SL_ERROR_INVALID_ARGUMENT;
    disabled = sl_os_irq_disable();
    value = sl_mx_stats;
    sl_os_irq_restore(disabled);
    value.struct_size = (uint32_t)sizeof(sl_musyx_stats);
    return SL_SIZED_WRITE(sl_musyx_stats, stats, value) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}
