# Audio

## Model

Console audio middleware keeps its sequencers, sound tables and game-facing logic. What it loses is the hardware underneath:

- the DSP and its microcode;
- the audio interface's DMA;
- auxiliary audio RAM (ARAM).

sonarlib replaces that hardware layer with a voice engine whose parameters mean what the console's voice parameters meant.

```
game ──▶ middleware sequencer (JAudio, MusyX, HSD sound, AX users)   unchanged decompiled code
              │ voice parameters, once per audio frame
              ▼
         kit (jaudio, musyx, ax-style voice mapping)
              │ sl_voice_*
              ▼
         voice engine ──▶ buses ──▶ effects ──▶ mixer ──▶ SDL3 audio stream
```

## Device and threads

- **Device.** SDL3 audio stream, float32, at the device rate (normally 48 kHz). Stereo first; 5.1 output later.
- **Device thread.** Pulls mixed audio. It never waits on game threads.
- **Audio frame thread.** Calls the middleware's frame callback at the console's audio frame cadence. On the GameCube that was the audio DMA interrupt: 5 ms, or 160 samples at 32 kHz, for most games. The callback runs in interrupt context under the console CPU model ([platform.md](platform.md)), so the middleware keeps the atomicity its code assumes. It runs a few frames ahead of the device, within a latency target of 10 to 20 ms.
- **The mix is time-based, not tick-based.** Display rate and interpolation never change it.

## Voice engine

A voice reads a source, resamples it, applies volume and filters, and sends to buses.

| Property | Values |
|---|---|
| Source format | PCM8, PCM16 (either endianness), DSP-ADPCM with predictor and scale context and loop context, or a streamed source filled by callback |
| Loops | Start and end points, with ADPCM loop context restored at the loop start |
| Pitch | A ratio, updated per audio frame |
| Resampling | Exact: the console's interpolation, matched to the DSP's taps. Liberty: high-quality windowed sinc. |
| Volume | Per-frame ramps (start and delta), as the hardware did |
| Mix | Main left, right and surround, plus aux A and aux B sends with their own volumes |
| Filters | One-pole low-pass and biquad, and the IIR, 8-tap FIR and distortion stages of JAudio's DSP channels, for middleware that used them |
| Priority | Voice pools with priority and stealing, sized per kit to match the middleware's own pool (MusyX in PSO uses 48 voices) |

**Mixing domain.** In the Exact tier, voices mix at 32 kHz like the DSP, and the result is resampled once to the device rate. Otherwise they mix at the device rate directly.

**Surround.** Voices arrive with their surround levels before any matrix encoding. Middleware that encoded Dolby Pro Logic II downmixes to stereo by default. Discrete 4.0 or 5.1 output from the per-voice levels is a Liberty-tier option, and needs no decoding of a matrixed signal.

## Effects

Aux buses feed effects that match the standard console effects:

- reverb, high-quality and standard;
- chorus;
- delay.

They are reimplemented from documented behavior and checked against reference renders; see [validation.md](validation.md). Games that ran their own effect code on the CPU keep it: their output feeds back into a bus.

## Codecs

The ADPCM decoders live in `base`, so voices, the importer and format modules share one copy:

- the DSP-ADPCM decoder, bit-exact;
- the disc-streaming ADPCM decoder used for CD-quality music tracks.

Both are in `sonar/base/adpcm.h`, adapted from Dolphin's DSP accelerator and stream decoder. The DSP-ADPCM decoder addresses samples in nibbles, as the accelerator does, and loads each frame's header as it reaches it. Its context, the current header and the last two samples, is what a voice saves as its loop context and restores at the loop start. It leaves loop points and the accelerator's end-address cases to the voice engine.

Kits read ADPCM coefficient tables from their middleware's sound banks.

`formats/thp` decodes the console's THP video format: motion JPEG with ADPCM audio.

## Kits

| Kit | Games | Seam |
|---|---|---|
| `musyx` | PSO, plus many third-party GameCube games | MusyX's hardware layer: about 40 functions (voice start and stop, pitch, volume, ADSR, sample-rate conversion type, studio and aux routing, streams) mapped to voices and buses |
| `jaudio` | Twilight Princess and other JAudio2 games; Animal Crossing's earlier JAudio (`jaudio_NES`) | The DSP channel interface. In JAudio2: `JASDsp::TChannel` parameter blocks and about 34 functions. In Animal Crossing: the 27 `DSP_*` functions of `dspinterface.c`. The custom DSP microcode's per-channel work, filters included, becomes voice parameters. |
| `ax` | Melee (`synth.c` and `axdriver.c`) | AX voice parameter blocks mapped to voices. A port replaces the two files that call AX. |
| Stream voice (no kit) | Middleware that mixes in software | The middleware's own software synthesis runs as decompiled, and its output feeds a streamed voice. |

Animal Crossing uses both of the last paths. Its sequenced music and sounds play on DSP channels through `jaudio`. It also mixes on the CPU: an N64-style synthesizer (`rspsim.c`) and the NES emulator's sound (`emusound.c`). Those mixes run as decompiled and feed stream voices.

ARAM transfers become copies into host memory. Kits keep the middleware's ARAM addresses as offsets into a host buffer.

Switch games use the system audio renderer, directly or through third-party middleware. That seam is designed once a Switch target's audio code is decompiled far enough to measure it.

## Null sink

Tests and headless runs use a null sink. Audio is rendered as fast as the test drives it, with no device, and written to memory or a file. The output is deterministic for a given input sequence.
