// SPDX-License-Identifier: GPL-3.0-or-later
/* The audio mix's statistics, for a run's proof, outside the stable API. Not installed. */
#ifndef SONAR_DEV_AUDIO_H
#define SONAR_DEV_AUDIO_H

#include <sonar/audio.h>

SL_EXTERN_C_BEGIN

/* What the output has carried since init, for a run's proof as sl_render_frame_hash is for frames: what the sink
   was given, and the capture callback, with either sink. */
typedef struct sl_audio_mix_stats {
    uint64_t frames;      /* output frames, one sample per channel at the output rate */
    uint64_t loud_frames; /* those with a sample at or above 1/256 of full scale */
    uint64_t hash;        /* sl_hash_xxh3 (seed 0) of every output sample's float bits, in order, in host order */
} sl_audio_mix_stats;

/* Fills *stats, all zero when stopped; does nothing for no stats. Any thread. */
SL_DEV_API void sl_audio_get_mix_stats(sl_audio_mix_stats* stats);

SL_EXTERN_C_END

#endif
