// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   MusyX's hardware layer, for any GameCube port whose game links MusyX: the functions the rest of MusyX calls to
   drive the DSP, under MusyX's names, on core's voices, buses and ARAM. No command list is built and no microcode
   runs. The rest of MusyX, its synthesizer, sequencer, streams, 3D sound and effects, is the game's, compiled as it
   is; a port leaves the layer's own units out of its build (hardware.c, hw_dspctrl.c, hw_aramdma.c, hw_dolphin.c,
   hw_volconv.c and dsp_import.c, in MusyX's names) and links this kit.

   MusyX's names are MusyX's interface, not sonarlib's API: no sonarlib header declares them, and the port's MusyX
   headers do. The kit defines, with C linkage: the 42 functions of the layer the rest of MusyX calls (hwInit,
   hwInitSamplePlayback, hwStart, hwSetVolume and the others of the hw prefix), aramGetStreamBufferAddress and
   sndSetHooks; and the layer's globals the rest of MusyX's headers declare, salTimeOffset, salHooks,
   salMaxStudioNum, salNumVoices, salAuxFrame, salFrame and dspHRTFOn. It needs from the rest of MusyX, as the layer
   did: sndActive, synthInfo, dspDLSVolTab, dspScale2IndexTab, salMalloc, salFree, adsrSetup, adsrHandle,
   adsrRelease, adsrStartRelease, adsrConvertTimeCents, seqHandle, synthHandle, s3dHandle, streamHandle,
   streamCorrectLoops and vsSampleUpdates. The records the two sides share are in sonar/kit/musyx/layouts.h.

   The kit is a static library in every build, the shared one too, so its functions carry no SL_API.

   What the layer did, the kit does on core:

   - **The frame.** hwInit starts core audio when the port has not (sl_audio_is_initialized): 160 samples a frame, the
     Exact tier, alarm pacing with os started and manual without, the device sink, or the null sink in deterministic
     mode, and the kit's frame as the frame callback. That start runs on the thread that calls sndInit, and
     sl_audio_init is a main thread's call, so a port whose game runs on a thread other than the main thread starts
     audio itself, on the main thread, before the game calls sndInit. A port that starts audio itself starts it with
     160-sample frames, the layer's 5 ms (with fewer, the changes past the frame are refused and counted in
     voice_errors; with more, the passes run less often than MusyX's timing expects), and calls sl_musyx_frame from its
     own frame callback. Either way the kit sets core's output mode and both aux buses' effects for the heard studio, so
     the port leaves them to it. The frame is the layer's: MusyX's passes, as the layer called them, then its voices'
     changes, given to core as the layer gave them to the DSP. On core the frame runs in interrupt context with
     interrupts disabled throughout; on the console the layer ran it from the audio interface's interrupt with
     interrupts enabled, so an ARAM transfer's callback raised during it ran during it, and here runs after it.
   - **Voices.** One core voice for each of the layer's, made at hwInit. A voice's start sets its source from its
     sample, its parameters and its start at the millisecond the sound asked for; its changes at each of the
     frame's five milliseconds go to core at that millisecond's first sample (sl_voice_set_params_at,
     sl_voice_start_at, sl_voice_stop_at), and a stream's or a virtual sample's loop changes through
     sl_voice_set_loop. The envelope's and the sends' ramps run on the CPU in the DSP's integer steps, as the DSP
     ran them, and each change gives core the values they have reached. What the DSP wrote back, the place, the
     loop count, the decoder's context and each mixed send's last sample, is read back from the voice's state at
     the frame's start.
   - **The layer's state machine is MusyX's**: the voice states, the changed bits, the volume ramps and their
     resets, the release on a break, the play position kept on the CPU, the messages to the synthesizer, the depop
     fade's sums and rule, and the DSP's cycle budget, which drops the lowest-priority voices when the frame's
     voices would have overrun the console's DSP.
   - **Studios.** The first active master studio plays on core's buses: a standard studio in
     SL_AUDIO_MODE_SURROUND, a Pro Logic II one in SL_AUDIO_MODE_SURROUND_REARS. Its aux callbacks run as core's aux
     effects, with buffers in the layer's 32-bit units. Another studio's voices run, play their envelopes and
     report, but are not heard, and a studio's inputs are not mixed; sl_musyx_get_stats counts both.
   - **ARAM.** The layer's allocator, its stream buffers, its zero buffer and its transfers, each transfer copied at
     once and its callback delivered as the SDK kit's ARQ delivers its own: from an os interrupt, or inline without
     os.

   Not done: the interaural delay (a voice that asks for it plays without it, with its pan's narrowing kept),
   MusyX's HRTF path, aux callbacks under the Liberty tier or at a frame other than 160 samples (not run: the bus
   returns nothing, logged once), and the layer's upload callback, which no MusyX call sets. Bugs of the original
   layer the kit keeps are in docs/kits-and-formats.md, "MusyX".

   MusyX's uaddr, which hwSaveSample takes a sample's bytes in and gives its ARAM address back in, must be an
   integer a host pointer fits in: the port declares it as uintptr_t, as it declares the address type of sonarlib's
   host64 rewrite pass. The other ARAM addresses the layer and the rest of MusyX pass each other are the console's
   u32: SAMPLE_INFO's addr, hwGetStreamPlayBuffer's result and hwSetVirtualSampleLoopBuffer's addr. A port checks the
   rest of its declarations with sonar/kit/musyx/layout_check.h.

   A group's data, the project, sample directory and pool a game gives sndPushGroup, is the console's: its bytes
   in the console's order, its sample directory at the console's size of SynthSDirData. The rest of MusyX reads
   it as the host's records, so a port's sndPushGroup gives it sl_musyx_group_to_host's copies in its place. */
#ifndef SONAR_KIT_MUSYX_MUSYX_H
#define SONAR_KIT_MUSYX_MUSYX_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** The most ARAM the kit plays from: the console's 16 MiB. */
#define SL_MUSYX_ARAM_MAX (16u * 1024u * 1024u)

/** sl_musyx_desc.flags: the game fills its 16-bit PCM streams with the console's bytes, as a disc holds them, not
    with 16-bit values its code wrote; the kit plays them in the console's byte order. Without it, the host's. */
#define SL_MUSYX_STREAMS_CONSOLE_ORDER 0x1u

/** How sl_musyx_init sets the kit up. A zeroed desc takes every default. */
typedef struct sl_musyx_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_musyx_desc); /**< in C: SL_SIZE(sl_musyx_desc) */
    /** The ARAM the layer's addresses index, from address 0, as the console's: the caller's, kept until
        sl_musyx_shutdown. A port whose game allocates ARAM through the SDK kit passes the SDK kit's
        (sl_dolphin_sdk_get_aram), so MusyX's region and the game's are one memory. NULL: the kit's own, in a core
        arena of kind SL_MEM_ARENA_ARAM, zeroed. */
    void* aram;
    /** The ARAM's bytes, at most SL_MUSYX_ARAM_MAX; with aram NULL, 0 means SL_MUSYX_ARAM_MAX. */
    uint32_t aram_size;
    /** Where MusyX's ARAM starts, which the SDK's ARGetBaseAddress gave the layer: a multiple of 32; 0 means 0x4000,
        the first address the SDK lets a game allocate. The layer's zero buffer, 1280 bytes, is there. */
    uint32_t aram_base;
    /** SL_MUSYX_STREAMS_CONSOLE_ORDER or 0. A stream's samples are the game's: its update callback wrote them into
        the stream's buffer, which sndStreamAllocEx took from main memory, and the layer copied them to ARAM as they
        were. A game's code that writes them as 16-bit values, a decoder's output, writes them in the host's byte
        order, so by default the kit plays a 16-bit PCM stream in the host's order; ADPCM streams and every sample are
        bytes, in the console's order either way. */
    uint32_t flags;
    /** Optional tiered ARAM read callback (used when aram == NULL for console hardware sound RAM + VFS-backed ARAM).
        When aram_read and aram_write are both non-NULL, the kit does not allocate host RAM for ARAM and reads
        samples through aram_read on demand. */
    void (*aram_read)(void* user, uint32_t ar_addr, void* dst, uint32_t size);
    /** Optional tiered ARAM write callback paired with aram_read to store sample or stream bytes at ar_addr. */
    void (*aram_write)(void* user, uint32_t ar_addr, const void* src, uint32_t size);
    /** Optional tiered ARAM zero-fill callback used to clear sample tail padding and the ARAM zero buffer. */
    void (*aram_zero)(void* user, uint32_t ar_addr, uint32_t size);
    /** Optional tiered ARAM callback that maps a read-only VFS file slice directly into ARAM at ar_addr. */
    sl_result (*aram_map_file)(void* user, uint32_t ar_addr, uint32_t size, const char* vfs_path, uint64_t file_offset);
    /** Optional tiered ARAM callback that unmaps a previously mapped VFS slice or frees pages when samples unload. */
    void (*aram_unmap)(void* user, uint32_t ar_addr, uint32_t size);
    uint32_t aram_spu_size; /**< low ARAM bytes backed by fast hardware sound RAM (streamed directly from VFS) */
    void* aram_user;        /**< passed as first argument to aram_* callbacks */
} sl_musyx_desc;

/** Binds a VFS file slice as the sample source for the next sndPushGroup() call so `.samp` data streams directly from
    the package into hardware sound RAM or VFS-backed ARAM without staging the whole blob in main RAM. Returns an
    opaque base token to pass as sndPushGroup()'s `samples` argument, or NULL when `vfs_path` is NULL or `file_size` is
    0 (which clears the binding). Call with NULL after sndPushGroup() returns. */
const void* sl_musyx_bind_samp_file(const char* vfs_path, uint64_t file_offset, uint32_t file_size);

/** The kit's counts since sl_musyx_init, from sl_musyx_get_stats. */
typedef struct sl_musyx_stats {
    uint32_t struct_size SL_SIZE_INIT(sl_musyx_stats); /**< in C: SL_SIZE(sl_musyx_stats) */
    uint64_t frames;                                   /**< frames run while sndActive was set */
    uint64_t unheard_voices; /**< voices given to core in a frame on a studio that is not heard, once a frame each */
    uint64_t lost_inputs;    /**< studio inputs added (hwAddInput), which the kit does not mix */
    uint64_t itd_voices;     /**< voices started with the interaural delay asked for, which plays without it */
    uint64_t budget_drops;   /**< voices the DSP's cycle budget dropped */
    /** a heard studio's aux callback frames not run, its bus returning nothing: Liberty, a frame not of 160
        samples, or sndActive clear */
    uint64_t aux_skipped;
    uint64_t voice_errors;    /**< voice changes core refused, each logged once */
    uint64_t transfer_errors; /**< ARAM transfers outside the ARAM, not copied, their callbacks still delivered */
} sl_musyx_stats;

/** Sets the kit up before the game's sndInit, which calls hwInit: the ARAM the layer plays from and where MusyX's
    starts. Optional: with no call, hwInit sets the kit up with every default. Returns SL_OK;
    SL_ERROR_ALREADY_INITIALIZED once set up, by a call or by hwInit, until sl_musyx_shutdown;
    SL_ERROR_INVALID_ARGUMENT for a desc of a size the kit does not know, more ARAM than SL_MUSYX_ARAM_MAX, aram set
    with aram_size 0, a base not a multiple of 32, no room for the zero buffer at the base, or a flag the kit does not
    know; SL_ERROR_OUT_OF_MEMORY when the kit's own ARAM could not be made. Main thread. */
sl_result sl_musyx_init(const sl_musyx_desc* desc);
/** The layer's frame, as the audio interface's interrupt ran it: MusyX's passes, then the next frame's changes to
    the voices. hwInit's own audio start calls it from core's frame callback; a port that started core audio itself
    calls it from its own, once a frame, in the frame callback's context. Does nothing before hwInit, or while the
    game's sndActive is clear. */
void sl_musyx_frame(void);
/** Stops the kit: destroys its voices, clears its aux effects, stops core audio if hwInit started it, frees its
    own ARAM and resets its state and its logs, so that sl_musyx_init or hwInit may set it up again. The game's
    memory the layer took through salMalloc is not freed, since MusyX never freed it. Main thread, while no MusyX
    call runs. */
void sl_musyx_shutdown(void);
/** The kit's counts. Returns SL_OK, or SL_ERROR_INVALID_ARGUMENT for NULL or a struct of a size the kit does not
    know. Any thread: a game thread reads them with interrupts disabled, so between two frames; another thread
    reads them without a lock, so they may be part-way through a frame's counting. */
sl_result sl_musyx_get_stats(sl_musyx_stats* stats);

/** A group's data in the host's order, from sl_musyx_group_to_host: the kit's copies of the console's project,
    sample directory and pool, which the port gives sndPushGroup in their place and keeps until the group's
    sndPopGroup has returned. The rest of MusyX writes into them as it wrote into the console's buffers: each
    directory entry's ref_cnt and addr, and each effect's vGroup. */
typedef struct sl_musyx_group {
    void* project;       /**< the project, at the console's offsets */
    size_t project_size; /**< its bytes, the console's count */
    uint16_t id;         /**< the group's ID */
    const void* samples; /**< the samples as they were given, in the console's order: sndPushGroup only reads them */
    void* sdir;          /**< the sample directory: sl_musyx_sdir_entry records, then the data after them */
    size_t sdir_size;    /**< its bytes */
    void* pool;          /**< the pool, or NULL when none was given */
    size_t pool_size;    /**< its bytes, 0 with no pool */
} sl_musyx_group;

/** Converts a group as sndPushGroup takes it, in the console's form: the project, the group's ID, the samples,
    the sample directory and the pool. The formats are those MusyX 2.0's runtime reads. The console's buffers are
    only read, so a buffer a game checks by its CRC-16 still checks, and a buffer pushed twice converts the same
    both times. Each call makes copies of its own.

    - The project is copied whole. Its chain of groups, up to the one of ID `group`, is put in the host's order:
      each group's nextOff and id. So is that group's header, its five ID lists, and its effects table (type 1)
      or its song pages and MIDI set-ups (type 0). The rest stays in the console's order, as the runtime reads
      only the group pushed.
    - Each sample directory entry is laid out at sl_musyx_sdir_entry's size. The bytes after the entries move by
      the entries' growth, and each extraData moves with them. The ADPCM information an extraData names is put in
      the host's order: an SNDADPCMinfo for compression types 0, 4 and 5, and a DSPADPCMplusInfo with its blocks
      for type 1.
    - The pool is laid out again: its four chains, in its header's order. Each entry has room for what the
      runtime reads from it, which can be more than the entry holds: a macro's steps, a curve as the macros that
      name it read it (an envelope of 8 or 20 bytes, or a volume table of 128), a keymap's 256 entries up to the
      last one's panning (2044 bytes, as an effect's key reads entries 128 to 255), and a layer's count and
      entries. Where the runtime reads past an entry, the copy holds what the console's runtime read there: the
      bytes after it in the console's pool, converted as the runtime reads them, and zeros past the pool's end.
      Fields the runtime reads a byte at a time stay as they are, and so do the fields an envelope's reader puts
      in its own order; the u16 fields it swaps are converted, so its swap gives the console's values.
    - The samples are not copied: they stay in the console's order, as the layer reads them.

    `project` is required, as is `sdir`, which ends at the entry of ID 0xFFFF. `pool` may be NULL, with
    `pool_size` 0, and is then a NULL pool for sndPushGroup; otherwise it holds at least its 16-byte header.
    `samples` may be NULL. The copies stay valid until sl_musyx_group_release.

    Returns SL_OK, with *out set. On failure *out is NULL, with:
    - SL_ERROR_INVALID_ARGUMENT: a required pointer NULL, a pool too small, or a buffer the runtime would read
      past the end of, or never finish walking. These are a chain or a list that leaves its buffer, a chain of
      groups that loops, an ID range ending at 0xFFFF, an extraData inside the entries, a pool entry whose nextOff
      is under 8, a layer that runs past the pool, a list naming a pool chain at offset 0, and a field over
      another field's bytes;
    - SL_ERROR_NOT_FOUND: no group of ID `group` in the chain;
    - SL_ERROR_UNSUPPORTED: a field the host cannot read where the runtime reads it, or would read in more than one
      way. These are a field off its size's alignment, a curve the macros read both as an envelope and as a table,
      or both as linear and DLS, and copies past 4 GiB;
    - SL_ERROR_OUT_OF_MEMORY: the copies could not be allocated.
    Any thread. */
sl_result sl_musyx_group_to_host(const void* project, size_t project_size, uint16_t group, const void* samples,
                                 const void* sdir, size_t sdir_size, const void* pool, size_t pool_size,
                                 sl_musyx_group** out);
/** Frees a group's copies, after the group's sndPopGroup has returned. NULL is ignored. Any thread, while nothing
    reads the copies. */
void sl_musyx_group_release(sl_musyx_group* group);

SL_EXTERN_C_END

#endif
