// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   newsyx: a high-performance native replacement for the entire MusyX 2.0 runtime, built directly on sonarlib's core
   audio engine (`sonar/audio.h`), without compiling any original MusyX runtime units or emulating DSP command lists,
   5 ms sub-millisecond patch lists, or a 16 MiB simulated ARAM.

   Ports leave all original MusyX units out of their build and link `sonar::kit_newsyx` instead of `sonar::kit_musyx`.
   The kit provides:

   - **Complete MusyX 2.0 C-linkage symbols**: `sndInit`, `sndSetHooks`, `sndPushGroup`, `sndPopGroup`,
     `sndFXStart`, `sndFXStartParaInfo`, `sndFXCheck`, `sndFXCtrl`, `sndFXCtrl14`, `sndFXKeyOff`, `sndVolume`,
     `sndOutputMode`, `sndSetAuxProcessingCallbacks`, `sndAuxCallbackPrepareReverbHI`, `sndAuxCallbackReverbHI`,
     `sndAuxCallbackPrepareChorus`, `sndAuxCallbackChorus`, `sndStreamAllocLength`, `sndStreamAllocEx`,
     `sndStreamARAMUpdate`, `sndStreamMixParameter`, `sndStreamMixParameterEx`, `sndStreamFrq`, `sndStreamFree`,
     `sndStreamActivate`, `sndStreamDeactivate`, `sndSeqPlayEx`, `sndSeqSpeed`, `sndSeqContinue`, `sndSeqMute`,
     `sndSeqVolume`, `sndActivateStudio`, `sndDeactivateStudio`, `sndAddStudioInput`, `sndRemoveStudioInput`,
     and helpers (`sndRand`, `sndSin`, `sndConvertMs`, `sndConvert2Ms`, `sndPitchUpOne`, `sndGetPitch`).
   - **Clean `sl_newsyx_*` seam API**: every operation also has a direct C11 entry point so a port can override any
     MusyX call at its seams (e.g., passing VFS file slices for `.samp` banks via `sl_newsyx_push_group_vfs` or
     `sl_newsyx_bind_samp_vfs`, sizing voice/studio budgets cleanly via `sl_newsyx_desc`, or disabling aux effects on
     constrained consoles with `SL_NEWSYX_NO_AUX`).
   - **High-performance clean architecture**:
     - Event-driven 5 ms frame stepping with bitmask-skipped idle paths (near-zero CPU when voices/streams/faders are
       idle, no 1 kHz polling loop, no DSP command list builder, no per-ms sub-frame voice splits).
     - Direct big-endian `.proj`/`.pool`/`.sdir` parser into compact host-endian tables (never mutates game buffers,
       no full-blob host-layout copies).
     - Zero-copy streams reading directly from the game's ring buffer into core voices.
     - Compact LIFO group sample slabs in host RAM on desktop, or direct VFS streaming with optional hardware aux RAM
       caching (`SL_NEWSYX_USE_AUX_RAM`, e.g., Dreamcast AICA SPU RAM) and an LRU read cache on low-RAM consoles.
     - Native float `sl_audio_effect` fast path for `sndAuxCallbackReverbHI` and `sndAuxCallbackChorus` with automatic
       silence/tail bypass, plus full `SND_AUX_CALLBACK` `s32` bridge for custom game aux callbacks.

   The kit is a static library in every build (static and shared), so its functions carry no `SL_API`. */
#ifndef SONAR_KIT_NEWSYX_NEWSYX_H
#define SONAR_KIT_NEWSYX_NEWSYX_H

#include <sonar/kit/newsyx/layouts.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** sl_newsyx_desc.flags: the game fills its 16-bit PCM streams in big-endian console byte order rather than host
    order. Without this flag, 16-bit PCM streams play in host byte order (matching decoders that write int16_t). */
#define SL_NEWSYX_STREAMS_CONSOLE_ORDER 0x1u

/** sl_newsyx_desc.flags: disable aux bus effects (ReverbHI, Chorus, and custom aux callbacks) cleanly at init time.
    Useful on CPU- or RAM-constrained consoles without per-game overrides. */
#define SL_NEWSYX_NO_AUX 0x2u

/** sl_newsyx_desc.flags: when loading VFS-backed sample banks, cache sample data in dedicated hardware auxiliary RAM
    via `sl_mem_aux_alloc` (e.g. Dreamcast AICA SPU RAM) before falling back to VFS LRU reads. */
#define SL_NEWSYX_USE_AUX_RAM 0x4u

/** Mask of all valid `sl_newsyx_desc.flags` bits. */
#define SL_NEWSYX_VALID_FLAGS (SL_NEWSYX_STREAMS_CONSOLE_ORDER | SL_NEWSYX_NO_AUX | SL_NEWSYX_USE_AUX_RAM)

/** Configuration for `sl_newsyx_init`. A zeroed descriptor takes every default. */
typedef struct sl_newsyx_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_newsyx_desc); /**< in C: SL_SIZE(sl_newsyx_desc) */
    uint32_t flags;                                    /**< bitwise OR of SL_NEWSYX_* flags */
    /** Optional cap on active MusyX voices (1..64); 0 uses the count passed to `sndInit` (up to 64). */
    uint32_t max_voices;
    /** Optional cap on active studios (1..8); 0 uses the count passed to `sndInit` (up to 8). */
    uint32_t max_studios;
    /** Maximum bytes to request from `sl_mem_aux_alloc` when `SL_NEWSYX_USE_AUX_RAM` is set; 0 defaults to 1.5 MiB. */
    uint32_t aux_ram_max_bytes;
    /** Bytes of hardware auxiliary RAM reserved for platform audio streaming; 0 defaults to 384 KiB. */
    uint32_t aux_ram_reserve_bytes;
    /** Size in bytes of the LRU read cache for VFS-backed samples (rounded to 4 KiB blocks); 0 defaults to 32 KiB. */
    uint32_t vfs_cache_bytes;
} sl_newsyx_desc;

/** Runtime counters since `sl_newsyx_init`, returned by `sl_newsyx_get_stats`. */
typedef struct sl_newsyx_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_newsyx_stats); /**< in C: SL_SIZE(sl_newsyx_stats) */
    uint64_t frames;                                    /**< audio frames processed while active */
    uint64_t idle_frames;                               /**< frames completed via fast idle path */
    uint64_t voice_steals;                              /**< voices stolen by priority or maxVoices limit */
    uint64_t aux_bypassed_frames;                       /**< aux effect frames skipped while silent/decayed */
    uint64_t voice_errors;                              /**< core audio errors, each kind logged once */
    uint32_t active_voices;                             /**< currently active synth + stream voices */
    uint32_t peak_voices;                               /**< peak simultaneous active voices */
    uint32_t groups_pushed;                             /**< current pushed group stack depth */
    uint32_t samples_loaded;                            /**< unique samples currently referenced */
    uint64_t sample_ram_bytes;                          /**< host RAM currently held by sample slabs */
    uint64_t sample_aux_bytes;                          /**< hardware aux RAM currently held by samples */
    uint64_t sample_vfs_bytes;                          /**< VFS-streamed sample bytes currently referenced */
} sl_newsyx_stats;

/** Sets up the newsyx kit before the game's `sndInit`. Optional: if not called, `sndInit` initializes with defaults.
    Returns SL_OK, SL_ERROR_ALREADY_INITIALIZED, SL_ERROR_INVALID_ARGUMENT, or SL_ERROR_OUT_OF_MEMORY. Main thread. */
sl_result sl_newsyx_init(const sl_newsyx_desc* desc);

/** Processes one 5 ms audio frame (160 samples at 32 kHz): updates streams, advances active macros, ADSRs, faders,
    and modulation, and pushes dirty parameters to core voices. Call from core audio's frame callback when the port
    initializes core audio itself. Does nothing before `sndInit` or after shutdown. */
void sl_newsyx_frame(void);

/** Stops the kit, releases all voices, groups, sample slabs, aux effects, and hardware aux RAM, and shuts down core
    audio if `sndInit` started it. Safe to call when not initialized. Main thread. */
void sl_newsyx_shutdown(void);

/** Reads runtime statistics into `stats`. Returns SL_OK or SL_ERROR_INVALID_ARGUMENT. Any thread. */
sl_result sl_newsyx_get_stats(sl_newsyx_stats* stats);

/** Binds a VFS file slice as the sample backing for subsequent `sndPushGroup()` calls so `.samp` data never has to be
    staged in main RAM. Returns an opaque non-NULL token to pass as `sndPushGroup()`'s `samples` argument, or NULL when
    `vfs_path` is NULL or `file_size` is 0 (which clears the binding). Call with NULL after `sndPushGroup()` returns. */
const void* sl_newsyx_bind_samp_vfs(const char* vfs_path, uint64_t file_offset, uint32_t file_size);

/** Direct seam entry point for pushing a MusyX sound group with explicit buffer sizes (0 means unknown/unbounded).
    Reads big-endian console data directly without mutating the caller's buffers. Returns 1 on success, 0 on failure. */
uint32_t sl_newsyx_push_group(const void* project, size_t project_size, uint16_t group_id, const void* samples,
                              size_t samples_size, const void* sdir, size_t sdir_size, const void* pool,
                              size_t pool_size);

/** Direct seam entry point for pushing a MusyX sound group whose `.samp` data resides in a VFS file slice
    `[samp_offset, samp_offset + samp_size)` of `samp_vfs_path`. Zero main-RAM staging of `.samp`. Returns 1 on
    success, 0 on failure. */
uint32_t sl_newsyx_push_group_vfs(const void* project, size_t project_size, uint16_t group_id,
                                  const char* samp_vfs_path, uint64_t samp_offset, uint32_t samp_size, const void* sdir,
                                  size_t sdir_size, const void* pool, size_t pool_size);

/** Direct seam entry point for popping the top sound group from the LIFO group stack. Returns 1 on success, 0 if
    empty. */
uint32_t sl_newsyx_pop_group(void);

/** @name Direct MusyX seam entry points
    Mirror the MusyX FX, volume, and output mode APIs so a port can override individual MusyX calls at seams without
    going through C-linkage MusyX symbols. */
/** @{ */
/** Starts an FX sound effect and returns its voice handle. */
uint32_t sl_newsyx_fx_start(uint16_t fx_id, uint8_t vol, uint8_t pan, uint8_t studio,
                            const sl_newsyx_parameter_info* para_info);
/** Returns `vid` if the FX voice is still active, or `0xFFFFFFFFu` otherwise. */
uint32_t sl_newsyx_fx_check(uint32_t vid);
/** Sends a 7-bit MIDI controller value to an active FX voice. */
int32_t sl_newsyx_fx_ctrl(uint32_t vid, uint8_t ctrl, uint8_t value);
/** Sends a 14-bit MIDI controller value to an active FX voice. */
int32_t sl_newsyx_fx_ctrl14(uint32_t vid, uint8_t ctrl, uint16_t value);
/** Sends a key-off event to an active FX voice. */
int32_t sl_newsyx_fx_key_off(uint32_t vid);
/** Sets the volume of a MusyX volume group over `time_ms` milliseconds. */
void sl_newsyx_volume(uint8_t volume, uint16_t time_ms, uint8_t vgroup);
/** Sets the MusyX output mode (mono, stereo, or surround). */
void sl_newsyx_output_mode(int32_t mode);
/** @} */

SL_EXTERN_C_END

#endif
