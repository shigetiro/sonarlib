// SPDX-License-Identifier: GPL-3.0-or-later
/* Audio: the voice engine that stands in for the console's DSP, its mixer, the sink the mix goes to, and the
   console's audio frame.

   Audio frames. The console mixed in frames of a few milliseconds: 160 samples at 32 kHz, 5 ms, on the GameCube.
   Each frame runs the middleware's frame callback first, which sets voice parameters, then mixes the frame from
   them. Frame n + 1's callback starts only once frame n is mixed, so what a callback reads back (sl_voice_get_state)
   is the state after the previous frame, as on the console. The mix is time-based: display rate and interpolation
   never change it.

   Voices. A voice reads a sample, steps through it at its pitch, applies its volume envelope and filter, and sends
   to the main bus (left, right, surround) and to aux buses A and B, each send with its own volume. Its parameters
   mean what the console's voice parameters meant: positions are the accelerator's addresses, volumes ramp per
   console sample, and a loop restores the ADPCM loop context. A voice's changes take effect when the next frame is
   mixed.

   Buses. An aux bus's sends go to the effect the caller gives it, and the effect's output joins the main bus two
   frames later, as the console's aux callbacks' did. The output stage then folds the main surround channel, and
   with Dolby Pro Logic II the rear channels, into left and right, as the console's AX modes did.

   Sinks. The null sink (SL_AUDIO_SINK_NULL) has no device: the mix goes only to the capture callback, so a render
   is deterministic and lands in memory. The device sink (SL_AUDIO_SINK_DEVICE) plays the mix on the platform's
   default audio device, or the one sl_audio_desc.audio_device names, and hands it to the capture callback too. The
   device plays it at the output gain, the player's volume, applied after the mix's statistics and the capture callback,
   so those are the game's at any volume.

   Pacing. With SL_AUDIO_PACE_MANUAL nothing runs on its own: sl_audio_step runs frames on the caller. With
   SL_AUDIO_PACE_DEVICE the library's audio thread runs them as the sink plays, keeping latency_frames frames queued
   ahead of it; both callbacks then run on that thread. The null sink plays in real time at the output rate, as a
   device would. With SL_AUDIO_PACE_ALARM an os alarm (os.h) runs them on the console's time base, one each frame's
   worth of ticks, exactly frame_samples * time base rate / console_rate apart however the game sets its clock.

   Interrupt context (os.h). Start os before audio and stop it after. With os started, the frame callback runs in
   interrupt context, as the console's audio DMA interrupt ran it. With device pacing the audio thread raises an
   interrupt for it and mixes once it has run, so a game that holds off interrupts delays its sound changes, not the
   output already queued. With alarm pacing the whole frame, capture callback included, runs in the alarm's
   interrupt context; in deterministic mode that is at the runtime's fixed points, so each tick runs a fixed number
   of frames and the game never sees the device's timing. The device sink then drops a frame's output while more
   than twice latency_frames' worth is queued, as when the device plays slower than virtual time moves, and plays
   silence when it runs dry.

   Units. Samples are floats where 1.0 is a 16-bit sample's full scale (32768); the console's 16-bit voice data reads
   as n / 32768 and its 8-bit as n / 128. Volumes are gains, 1.0 for unity (the console's 0x8000). */
#ifndef SONAR_AUDIO_H
#define SONAR_AUDIO_H

#include <sonar/adpcm.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

typedef struct sl_voice {
    uint32_t id;
} sl_voice;

/* ---- Lifetime -------------------------------------------------------------------------------------------- */

typedef enum sl_audio_sink {
    SL_AUDIO_SINK_NULL = 0,  /* no device: the mix goes to the capture callback alone */
    SL_AUDIO_SINK_DEVICE = 1 /* a platform audio device */
} sl_audio_sink;

/* The voice engine's fidelity. */
typedef enum sl_audio_tier {
    SL_AUDIO_TIER_EXACT = 0, /* mix at the console's rate with its interpolation */
    /* Mix at the output rate, each voice resampled from its source by a windowed sinc in place of the console's
       interpolation, its ramps and low-pass scaled to keep their timing. */
    SL_AUDIO_TIER_LIBERTY = 1
} sl_audio_tier;

typedef enum sl_audio_pacing {
    SL_AUDIO_PACE_MANUAL = 1, /* frames run only in sl_audio_step */
    SL_AUDIO_PACE_DEVICE = 2, /* the audio thread runs frames as the sink plays them; not in deterministic mode */
    SL_AUDIO_PACE_ALARM = 3   /* an os alarm runs frames on the time base; needs os */
} sl_audio_pacing;

/* The middleware's audio frame callback, with the frame's index from 0. */
typedef void (*sl_audio_frame_fn)(void* user, uint64_t frame);

/* One frame of the final mix: `frames` frames of `channels` interleaved samples at `rate` Hz, left first. Valid
   only during the call. At an output rate other than the console's, `frames` varies from frame to frame, and the
   resampler holds back its first 32 console samples' worth. */
typedef void (*sl_audio_capture_fn)(void* user, const float* samples, uint32_t frames, uint32_t channels,
                                    uint32_t rate);

/* A zeroed field means its documented default. */
typedef struct sl_audio_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_audio_desc); /* in C: SL_SIZE(sl_audio_desc) */
    sl_audio_sink sink;
    sl_audio_tier tier;
    sl_audio_pacing pacing; /* required */
    /* The console's mix rate in Hz and samples per audio frame; 0 means 32000 and 160, the GameCube's 5 ms. */
    uint32_t console_rate;
    uint32_t frame_samples;
    /* The output's rate in Hz; 0 means the device's own with SL_AUDIO_SINK_DEVICE, else the console rate. The mix
       is resampled to it once, after mixing. */
    uint32_t output_rate;
    /* Voices that may exist at once, at most 1024; 0 means 64. */
    uint32_t max_voices;
    /* With SL_AUDIO_PACE_DEVICE, the audio frames kept queued ahead of the sink, at most 64; 0 means 3, 15 ms at
       the defaults. With SL_AUDIO_PACE_ALARM and the device sink, half the most it may queue. Fewer frames answer
       sooner but leave less room for a late frame before the sink runs dry. A device that takes more at a time than
       this has queued gets its own amount instead. */
    uint32_t latency_frames;
    /* With SL_AUDIO_SINK_DEVICE, the platform's audio driver by name, such as "pipewire", "pulseaudio", "alsa",
       "wasapi" or "coreaudio", or "dummy" for no output, in real time (tests); it overrides the SDL_AUDIO_DRIVER
       environment variable. NULL: the environment's choice, else the platform's default. */
    const char* audio_driver;
    /* The DSP coefficient ROM's polyphase weights, 2048 values in host order as the ROM lays them out (four banks of
       128 phases of four taps, 1.15 fixed point), copied at init; for a player who dumped their own console's ROM.
       NULL: weights computed as Dolphin's free replacement ROM computes them, which the real ones resemble. */
    const int16_t* polyphase_coefs;
    sl_audio_frame_fn frame_fn; /* optional */
    void* frame_user;
    sl_audio_capture_fn capture_fn; /* optional */
    void* capture_user;
    /* With SL_AUDIO_SINK_DEVICE, the playback device by name, as sl_audio_get_device_name gives it: the first of
       that name. NULL or "": the default device, which the platform moves to the system's new default when that
       changes; a named device does not move. A name no device has is logged and the default plays. */
    const char* audio_device;
} sl_audio_desc;

/* Starts audio. SL_ERROR_NOT_INITIALIZED before sl_init, SL_ERROR_ALREADY_INITIALIZED when started,
   SL_ERROR_INVALID_ARGUMENT for no desc, an unknown pacing, sink or tier, a frame of more than 4096 samples, more
   than 1024 voices, more than 64 latency frames, or a rate outside 8000 to 384000 Hz, SL_ERROR_UNSUPPORTED when
   the audio thread cannot start, for SL_AUDIO_PACE_ALARM without os or
   SL_AUDIO_PACE_DEVICE with os in deterministic mode, or for SL_AUDIO_SINK_DEVICE in a build without SDL3 or when
   no audio driver or device starts, SL_ERROR_OUT_OF_MEMORY. Main thread. */
SL_API sl_result sl_audio_init(const sl_audio_desc* desc);
/* Stops audio and destroys every voice still alive. The audio thread, or the alarm, finishes the frame it is running
   first; with os, the call holds the CPU while it removes its interrupt or alarm. sl_shutdown does
   this too. Main thread, while no other audio call runs. */
SL_API void sl_audio_shutdown(void);
/* Nonzero while started. Any thread. */
SL_API int sl_audio_is_initialized(void);
/* Writes the name of a playback device of the driver audio started on, NUL-terminated, into `buffer`, by index
   from 0: for a menu that sets sl_audio_desc.audio_device. Its length without the NUL goes to *length when length is
   not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT). The list changes as devices come and go.
   SL_ERROR_NOT_FOUND past the last, SL_ERROR_NOT_INITIALIZED when stopped, SL_ERROR_UNSUPPORTED without
   SL_AUDIO_SINK_DEVICE or when the driver cannot list them. Any thread. */
SL_API sl_result sl_audio_get_device_name(uint32_t index, char* buffer, size_t capacity, size_t* length);

/* Runs `frames` audio frames on the caller, each the frame callback, then the mix, then the capture callback.
   SL_ERROR_NOT_INITIALIZED when stopped, SL_ERROR_UNSUPPORTED unless pacing is SL_AUDIO_PACE_MANUAL,
   SL_ERROR_BUSY from a frame or capture callback. Any thread, one at a time. */
SL_API sl_result sl_audio_step(uint32_t frames);
/* Frames mixed since init. Any thread. */
SL_API uint64_t sl_audio_frame_count(void);

/* ---- Volume ---------------------------------------------------------------------------------------------- */

/* Sets the device sink's gain, the player's volume: 0 is silent, 1 (the default) plays the mix as it is. Values
   outside 0 to 1 are clamped; NaN is SL_ERROR_INVALID_ARGUMENT. The device applies it as it plays, after the mix's
   statistics and the capture callback, so the mix statistics (sonar/dev/audio.h) and what the capture callback gets
   never change with it; the null sink ignores it. Kept across sl_audio_init and sl_audio_shutdown, and set on each
   device as it opens. Any thread. */
SL_API sl_result sl_audio_set_output_gain(float gain);
/* The gain last set, 1 until one is. Any thread. */
SL_API float sl_audio_get_output_gain(void);

/* Registers the volume as a library setting (settings.h), so the settings file keeps it and the overlay shows it,
   on the first call, and sets the output gain from it now and at each change:
     sonar.audio.volume  int 0 to 100, default 100, applied at once
   The gain is (volume / 100) squared: half the slider is a quarter of the amplitude, -12 dB, which sounds about
   half as loud. A value the settings file or the command line holds is adopted at registration. Binding again
   sets the gain from the setting again, and after a call that failed finishes what it left; the watch is never
   installed twice. Needs sl_init, not audio; the setting stays registered until sl_shutdown.
   SL_ERROR_NOT_INITIALIZED before sl_init, or the registration's or the watch's error (sl_settings_add_watch).
   Main thread. */
SL_API sl_result sl_audio_settings_bind(void);

/* ---- Voices ---------------------------------------------------------------------------------------------- */

typedef enum sl_voice_format {
    SL_VOICE_FORMAT_DSP_ADPCM = 0, /* addresses are nibbles (sonar/adpcm.h) */
    SL_VOICE_FORMAT_PCM16_BE = 1,  /* addresses are samples, 2 bytes each, console order */
    SL_VOICE_FORMAT_PCM16_LE = 2,  /* host order */
    SL_VOICE_FORMAT_PCM8 = 3,      /* addresses are bytes, signed */
    SL_VOICE_FORMAT_FILL = 4       /* samples from the source's fill callback; no data or addresses */
} sl_voice_format;

/* Gives a fill voice its next `count` source samples, at most, in `samples`, and returns how many it wrote; 0 ends
   the stream, and the voice stops as one without a loop does at its end. It is asked once a frame for the samples
   that frame reads, at its pitch, and again for the rest when it gives fewer. Samples are clamped to 16 bits, as
   the console's were. It runs during the mix, on the thread mixing the frame: there the sl_voice_* functions and
   sl_audio_step return SL_ERROR_BUSY, and sl_voice_create the zero handle. Once the voice gets another source or
   is destroyed, it is not running and is never called again. */
typedef uint32_t (*sl_voice_fill_fn)(void* user, float* samples, uint32_t count);

/* What a voice plays. Addresses count from `data` in the format's units, as the accelerator's did, so a kit can pass
   the console's own: `data` is then the start of the ARAM arena (SL_MEM_ARENA_ARAM). */
typedef struct sl_voice_source {
    uint32_t struct_size SL_SIZE_INIT(sl_voice_source); /* in C: SL_SIZE(sl_voice_source) */
    sl_voice_format format;
    const void* data; /* the caller's, kept until the voice gets another source or is destroyed */
    size_t size;      /* bytes; no read goes past them */
    uint32_t current; /* where it starts */
    uint32_t loop;    /* where a loop goes back to */
    uint32_t end;     /* its last sample, inclusive */
    int32_t looping;  /* nonzero: at the end, go back to `loop`; zero: stop after `end` */
    /* Nonzero for a looping stream that the caller refills as it plays: at the loop, DSP-ADPCM loads the loop
       context's header but keeps decoding from its own history, and the loop count goes up. */
    int32_t stream;
    /* DSP-ADPCM: the coefficient table, the context at `current` and the context restored at `loop`. */
    int16_t coefs[16];
    sl_adpcm_dsp_context adpcm;
    sl_adpcm_dsp_context loop_adpcm;
    /* SL_VOICE_FORMAT_FILL: what gives its samples, a stream that only ends, without addresses; `current` then counts
       the samples read. Data, size, loop, end, looping and stream are not used. */
    sl_voice_fill_fn fill;
    void* fill_user;
} sl_voice_source;

/* How a voice reads between its samples, in the Exact tier. In Liberty, both interpolations are the windowed sinc,
   and SL_VOICE_INTERPOLATION_NONE still reads one sample per console sample. */
typedef enum sl_voice_interpolation {
    SL_VOICE_INTERPOLATION_LINEAR = 0, /* between the two nearest samples */
    SL_VOICE_INTERPOLATION_NONE = 1,   /* one input sample per output sample, whatever the pitch */
    /* Four taps of the DSP's coefficient ROM, by one of 128 phases, from the bank polyphase_bank selects */
    SL_VOICE_INTERPOLATION_POLYPHASE = 2
} sl_voice_interpolation;

/* A value that ramps: `delta` is added after each console sample, frame after frame, until the next change. */
typedef struct sl_voice_ramp {
    float value;
    float delta;
} sl_voice_ramp;

/* A voice's sends, in the order of sl_voice_params.sends. The DSP's nine buses: SL_VOICE_SEND_COUNT is fixed, and
   sizes the sends arrays below. */
typedef enum sl_voice_send {
    SL_VOICE_SEND_MAIN_L = 0,
    SL_VOICE_SEND_MAIN_R,
    SL_VOICE_SEND_MAIN_S,
    SL_VOICE_SEND_AUX_A_L,
    SL_VOICE_SEND_AUX_A_R,
    SL_VOICE_SEND_AUX_A_S,
    SL_VOICE_SEND_AUX_B_L,
    SL_VOICE_SEND_AUX_B_R,
    SL_VOICE_SEND_AUX_B_S,
    SL_VOICE_SEND_COUNT
} sl_voice_send;

/* The most taps sl_voice_params.fir has: JAudio's 24. */
#define SL_VOICE_FIR_TAPS 24

/* A zeroed block is silent: no sends, volume 0, pitch 0. */
typedef struct sl_voice_params {
    uint32_t struct_size SL_SIZE_INIT(sl_voice_params); /* in C: SL_SIZE(sl_voice_params) */
    /* Source samples per console sample: 1.0 plays a sample recorded at the console rate as it was. At most 64. */
    float pitch;
    sl_voice_interpolation interpolation;
    /* With SL_VOICE_INTERPOLATION_POLYPHASE, the coefficient bank, 0 to 3, as the console's coef_select. Banks 0, 1
       and 2 cut off at a half, three quarters and all of the console rate's Nyquist frequency: 8, 12 and 16 kHz at
       32 kHz, the SDK's 4-tap 8K, 12K and 16K source types. */
    uint32_t polyphase_bank;
    /* The volume envelope, applied before the filter and the sends. */
    sl_voice_ramp volume;
    /* Nonzero: the one-pole low-pass y = a0 * x + b0 * y', after the envelope: the AX library's. */
    int32_t lowpass;
    float lowpass_a0;
    float lowpass_b0;
    /* JAudio's distortion, after the low-pass, with a gain from 0, which is off: y = y' + distortion * (x - x'),
       its output clamped to 16 bits, so a large gain clips. JAudio's 16-bit parameter, unsigned, over 128. */
    float distortion;
    /* JAudio's FIR, after the distortion, of fir_taps taps from 0, which is off, to SL_VOICE_FIR_TAPS:
       y = fir[0] * x + fir[1] * x' + ..., each JAudio coefficient over 32768. */
    uint32_t fir_taps;
    float fir[SL_VOICE_FIR_TAPS];
    /* Nonzero: the biquad y = b0 * x + b1 * x' + b2 * x'' + a1 * y' + a2 * y'', last, as the Wii's AX library and
       JAudio's IIR had it. The Wii's coefficients are over 16384. JAudio's four are b1, b2, a1 and a2 over 32768,
       with b0 zero. */
    int32_t biquad;
    float biquad_b0;
    float biquad_b1;
    float biquad_b2;
    float biquad_a1;
    float biquad_a2;
    sl_voice_ramp sends[SL_VOICE_SEND_COUNT];
} sl_voice_params;

/* What the last mixed frame left. */
typedef struct sl_voice_state {
    uint32_t struct_size SL_SIZE_INIT(sl_voice_state); /* in C: SL_SIZE(sl_voice_state) */
    int32_t running;            /* zero once a voice without a loop has played its end, or after sl_voice_stop */
    uint32_t current;           /* the address of the next sample it reads */
    uint32_t loops;             /* times a stream voice has looped since it got its source */
    sl_adpcm_dsp_context adpcm; /* DSP-ADPCM: the context at `current` */
    sl_voice_ramp volume;       /* the ramps as they stand */
    sl_voice_ramp sends[SL_VOICE_SEND_COUNT];
} sl_voice_state;

/* A stopped voice with no source and a zeroed parameter block. The zero handle when audio is stopped or every voice
   is taken. Any thread. */
SL_API sl_voice sl_voice_create(void);
/* Stops and frees it. Any thread. */
SL_API void sl_voice_destroy(sl_voice voice);

/* Called when sl_voice_acquire takes `voice` for a voice of higher priority: on that call's thread, before it
   returns, with the handle already stale. */
typedef void (*sl_voice_stolen_fn)(void* user, sl_voice voice);
/* As sl_voice_create, a voice with a priority from 1 up, higher first, as the AX library's AXAcquireVoice gave one
   (its priorities 1 to 31 mean the same here). With every voice taken, it takes the voice of the lowest priority
   below `priority`, the one that got that priority first, and calls its `stolen` callback; with none below, it
   returns the zero handle, as for a priority of 0. A voice from sl_voice_create has no priority and is never taken.
   Any thread. */
SL_API sl_voice sl_voice_acquire(uint32_t priority, sl_voice_stolen_fn stolen, void* user);
/* Gives a voice a priority from 1 up, after every voice already at it, as AXSetVoicePriority did; a voice from
   sl_voice_create may then be taken too. SL_ERROR_INVALID_ARGUMENT for 0, and the errors below. Any thread. */
SL_API sl_result sl_voice_set_priority(sl_voice voice, uint32_t priority);

/* The voice functions below return SL_ERROR_NOT_INITIALIZED when audio is stopped and SL_ERROR_NOT_FOUND for a stale
   or zero handle. */

/* Replaces what it plays, from the source's `current`, with its interpolation and filter history cleared and its
   loop count at 0. SL_ERROR_INVALID_ARGUMENT for an unknown format, no data, addresses past the data or out of
   order (current and loop after end), a DSP-ADPCM end on a frame header, or SL_VOICE_FORMAT_FILL without a fill
   callback. Any thread. */
SL_API sl_result sl_voice_set_source(sl_voice voice, const sl_voice_source* source);
/* Replaces its whole parameter block, ramps' values included. SL_ERROR_INVALID_ARGUMENT for a pitch that is
   negative, past 64 or not a number, an unknown interpolation, a polyphase bank past 3, or FIR taps past
   SL_VOICE_FIR_TAPS. Any thread. */
SL_API sl_result sl_voice_set_params(sl_voice voice, const sl_voice_params* params);
/* Starts it playing from where its source left it, or stops it, at the next frame. Starting needs a source:
   SL_ERROR_INVALID_ARGUMENT without one. Any thread. */
SL_API sl_result sl_voice_start(sl_voice voice);
SL_API sl_result sl_voice_stop(sl_voice voice);
/* Fills *state as the last mixed frame left the voice; a change not yet mixed does not show. Any thread. */
SL_API sl_result sl_voice_get_state(sl_voice voice, sl_voice_state* state);

/* ---- Buses ----------------------------------------------------------------------------------------------- */

/* What the output stage does with the main surround channel and the rear channels, as the console's AX modes did.
   The output is stereo in each. */
typedef enum sl_audio_mode {
    /* The main surround channel joins left and right, one frame late. The default. */
    SL_AUDIO_MODE_STEREO = 0,
    /* The main surround channel joins right as it is and left inverted, one frame late, for a matrix decoder. */
    SL_AUDIO_MODE_SURROUND = 1,
    /* Dolby Pro Logic II: aux B's left and right sends are the rear left and right channels, which join left and
       right one frame late, and the main surround channel is dropped. Aux A's effect takes four channels: aux A's
       left, right and surround sends, and aux B's surround send; its last two return to the rear channels. Aux B
       has no effect. */
    SL_AUDIO_MODE_DPL2 = 2
} sl_audio_mode;

/* Sets the output stage's mode from the next frame on. A change drops what the aux buses and the rear channels
   hold. SL_ERROR_NOT_INITIALIZED when stopped, SL_ERROR_INVALID_ARGUMENT for an unknown mode. Any thread. */
SL_API sl_result sl_audio_set_mode(sl_audio_mode mode);

typedef enum sl_audio_aux { SL_AUDIO_AUX_A = 0, SL_AUDIO_AUX_B = 1 } sl_audio_aux;

/* An aux bus's effect, as the console's aux callbacks were: it changes one frame of the bus in place, `frames`
   samples at `rate` Hz in each of `channel_count` channels (left, right and surround, or four with
   SL_AUDIO_MODE_DPL2), and what it leaves is added to the main bus two frames after the voices sent it. It runs
   just before the frame callback, in the same context: interrupt context with os (os.h). */
typedef void (*sl_audio_aux_fn)(void* user, float* const* channels, uint32_t channel_count, uint32_t frames,
                                uint32_t rate);

/* Gives an aux bus an effect, or with NULL none. A bus without one drops what voices send to it, as the console
   did. From the next frame mixed: the first call has that frame's sends, and a bus that loses its effect returns
   nothing more. Once the call returns, the old effect is not running and is never called again, unless the call
   comes from that effect itself. SL_ERROR_NOT_INITIALIZED when stopped, SL_ERROR_INVALID_ARGUMENT for an unknown
   bus. Any thread. */
SL_API sl_result sl_audio_set_aux(sl_audio_aux bus, sl_audio_aux_fn fn, void* user);

/* ---- Effects --------------------------------------------------------------------------------------------- */

/* The console SDK's aux effects, as objects an aux bus runs: sl_audio_set_aux(bus, sl_audio_effect_process,
   effect). Each works in the SDK's 16-bit units and rounds where the SDK did. Settings are fixed at creation, as the
   SDK's were between its settings calls: to change them, create another effect, give it to the bus, and destroy the
   old one once sl_audio_set_aux returns. */
typedef enum sl_audio_effect_type {
    /* AXFXReverbStd: per channel, two combs and two allpasses with a low-pass between them. */
    SL_AUDIO_EFFECT_REVERB_STD = 0,
    /* AXFXReverbHi: three combs and three allpasses, and crosstalk between left and right. With four channels
       (SL_AUDIO_MODE_DPL2) it is AXFXReverbHiDpl2, which has a fourth set and no crosstalk. */
    SL_AUDIO_EFFECT_REVERB_HI = 1,
    /* AXFXChorus: each channel read back at a delay swept up and down by a triangle. */
    SL_AUDIO_EFFECT_CHORUS = 2,
    /* AXFXDelay: an echo with feedback, its own for each channel. */
    SL_AUDIO_EFFECT_DELAY = 3
} sl_audio_effect_type;

/* The SDK's settings for one effect, in its units and ranges; the fields another type uses are ignored. */
typedef struct sl_audio_effect_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_audio_effect_desc); /* in C: SL_SIZE(sl_audio_effect_desc) */
    sl_audio_effect_type type;
    /* The rate the effect runs at, which each call's must match: the console rate, or with Liberty the output
       rate. 0 means 32000. At another rate than 32000 its delays keep their length in time. */
    uint32_t rate;
    /* Reverbs. coloration 0..1, the allpasses' coefficient; time 0.01..10 s, the combs' decay to -60 dB; mix 0..1,
       from dry to wet; damping 0..1, the low-pass between the allpasses; predelay 0..0.1 s; crosstalk 0..1, high
       quality only, the share of left and right mixed into each other before the reverb. */
    float coloration;
    float time;
    float mix;
    float damping;
    float predelay;
    float crosstalk;
    /* Chorus, in ms. base_delay 5..15, variation 0..5, the sweep's depth; period 500..10000, its cycle. */
    uint32_t base_delay;
    uint32_t variation;
    uint32_t period;
    /* Chorus: the DSP coefficient ROM's polyphase weights, as sl_audio_desc.polyphase_coefs; the SDK's
       interpolation table is the second bank's. NULL: computed. Copied at creation. */
    const int16_t* polyphase_coefs;
    /* Delay, for left, right and surround; a fourth channel has the surround's. delay 10..5000 ms: the echo comes
       delay - 5 ms later, rounded up to a 5 ms frame. feedback and output 0..100 percent: of the echo, what is
       fed back, and what is sent out. */
    uint32_t delay[3];
    uint32_t feedback[3];
    uint32_t output[3];
} sl_audio_effect_desc;

typedef struct sl_audio_effect sl_audio_effect;

/* Makes an effect, silent so far. SL_ERROR_INVALID_ARGUMENT for an unknown type, a setting out of range or a rate
   outside 8000..192000, SL_ERROR_OUT_OF_MEMORY. Needs no audio. Any thread. */
SL_API sl_result sl_audio_effect_create(const sl_audio_effect_desc* desc, sl_audio_effect** effect);
/* Frees an effect, which no bus may still run. NULL is ignored. Any thread. */
SL_API void sl_audio_effect_destroy(sl_audio_effect* effect);
/* Runs an effect on one block in place, as an sl_audio_aux_fn whose user is the effect. Up to four channels; a
   block at another rate than the effect's, and channels past four, come back silent. One call at a time. */
SL_API void sl_audio_effect_process(void* effect, float* const* channels, uint32_t channel_count, uint32_t frames,
                                    uint32_t rate);

SL_EXTERN_C_END

#endif
