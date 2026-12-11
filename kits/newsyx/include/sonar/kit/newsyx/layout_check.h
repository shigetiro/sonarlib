// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Included by one C or C++ unit of a port after its MusyX headers: asserts at compile time that the game's
   declarations of the public MusyX records match kits/newsyx's sizes and field offsets (sonar/kit/newsyx/layouts.h).
   Define `SL_NEWSYX_CHECK_NO_REVERB` or `SL_NEWSYX_CHECK_NO_CHORUS` if the port's headers omit SoundReverb or
   SND_AUX_CHORUS. */
#ifndef SONAR_KIT_NEWSYX_LAYOUT_CHECK_H
#define SONAR_KIT_NEWSYX_LAYOUT_CHECK_H

#include <sonar/kit/newsyx/layouts.h>

#include <stddef.h>

/** Compile-time assertion helper that works in both C11 and C++. */
#ifdef __cplusplus
#define SL_NEWSYX_STATIC_ASSERT(condition, message) static_assert(condition, message)
#else
#define SL_NEWSYX_STATIC_ASSERT(condition, message) _Static_assert(condition, message)
#endif

/** Asserts at compile time that the game's structure `game` has the size of the kit's `kit`. */
#define SL_NEWSYX_SAME_SIZE(game, kit) SL_NEWSYX_STATIC_ASSERT(sizeof(game) == sizeof(kit), #game "'s size")
/** Asserts at compile time that `game_field` of `game` matches the offset and size of `kit_field` of `kit`. */
#define SL_NEWSYX_SAME_FIELD(game, kit, game_field, kit_field)                                                         \
    SL_NEWSYX_STATIC_ASSERT(offsetof(game, game_field) == offsetof(kit, kit_field) &&                                  \
                                sizeof(((game*)0)->game_field) == sizeof(((kit*)0)->kit_field),                        \
                            #game "." #game_field " is not where the kit has it")

/** @cond */
SL_NEWSYX_SAME_SIZE(SND_FVECTOR, sl_newsyx_fvector);
SL_NEWSYX_SAME_FIELD(SND_FVECTOR, sl_newsyx_fvector, x, x);
SL_NEWSYX_SAME_FIELD(SND_FVECTOR, sl_newsyx_fvector, y, y);
SL_NEWSYX_SAME_FIELD(SND_FVECTOR, sl_newsyx_fvector, z, z);

SL_NEWSYX_SAME_SIZE(SND_FMATRIX, sl_newsyx_fmatrix);
SL_NEWSYX_SAME_FIELD(SND_FMATRIX, sl_newsyx_fmatrix, m, m);
SL_NEWSYX_SAME_FIELD(SND_FMATRIX, sl_newsyx_fmatrix, t, t);

SL_NEWSYX_SAME_SIZE(SND_AUX_INFO, sl_newsyx_aux_info);
SL_NEWSYX_SAME_FIELD(SND_AUX_INFO, sl_newsyx_aux_info, data.bufferUpdate.left, data.buffer_update.left);
SL_NEWSYX_SAME_FIELD(SND_AUX_INFO, sl_newsyx_aux_info, data.bufferUpdate.right, data.buffer_update.right);
SL_NEWSYX_SAME_FIELD(SND_AUX_INFO, sl_newsyx_aux_info, data.bufferUpdate.surround, data.buffer_update.surround);
SL_NEWSYX_SAME_FIELD(SND_AUX_INFO, sl_newsyx_aux_info, data.parameterUpdate.para, data.parameter_update.para);

SL_NEWSYX_SAME_SIZE(SND_STUDIO_INPUT, sl_newsyx_studio_input);
SL_NEWSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_newsyx_studio_input, vol, vol);
SL_NEWSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_newsyx_studio_input, volA, vol_a);
SL_NEWSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_newsyx_studio_input, volB, vol_b);
SL_NEWSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_newsyx_studio_input, srcStudio, src_studio);

SL_NEWSYX_SAME_SIZE(SND_PARAMETER, sl_newsyx_parameter);
SL_NEWSYX_SAME_FIELD(SND_PARAMETER, sl_newsyx_parameter, ctrl, ctrl);
SL_NEWSYX_SAME_FIELD(SND_PARAMETER, sl_newsyx_parameter, paraData.value7, para_data.value7);
SL_NEWSYX_SAME_FIELD(SND_PARAMETER, sl_newsyx_parameter, paraData.value14, para_data.value14);

SL_NEWSYX_SAME_SIZE(SND_PARAMETER_INFO, sl_newsyx_parameter_info);
SL_NEWSYX_SAME_FIELD(SND_PARAMETER_INFO, sl_newsyx_parameter_info, numPara, num_para);
SL_NEWSYX_SAME_FIELD(SND_PARAMETER_INFO, sl_newsyx_parameter_info, paraArray, para_array);

SL_NEWSYX_SAME_SIZE(SND_ADPCMSTREAM_INFO, sl_newsyx_adpcm_stream_info);
SL_NEWSYX_SAME_FIELD(SND_ADPCMSTREAM_INFO, sl_newsyx_adpcm_stream_info, coefTab, coef_tab);

SL_NEWSYX_SAME_SIZE(SND_HOOKS, sl_newsyx_hooks);
SL_NEWSYX_SAME_FIELD(SND_HOOKS, sl_newsyx_hooks, malloc, malloc);
SL_NEWSYX_SAME_FIELD(SND_HOOKS, sl_newsyx_hooks, free, free);

#ifndef SL_NEWSYX_CHECK_NO_CHORUS
SL_NEWSYX_SAME_SIZE(SND_AUX_CHORUS, sl_newsyx_aux_chorus);
SL_NEWSYX_SAME_FIELD(SND_AUX_CHORUS, sl_newsyx_aux_chorus, baseDelay, base_delay);
SL_NEWSYX_SAME_FIELD(SND_AUX_CHORUS, sl_newsyx_aux_chorus, variation, variation);
SL_NEWSYX_SAME_FIELD(SND_AUX_CHORUS, sl_newsyx_aux_chorus, period, period);
#endif

#ifndef SL_NEWSYX_CHECK_NO_REVERB
SL_NEWSYX_SAME_SIZE(SoundReverb, sl_newsyx_reverb_hi);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, disabled, disabled);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, parameterColoration, parameter_coloration);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, parameterMix, parameter_mix);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, parameterTime, parameter_time);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, parameterDamping, parameter_damping);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, parameterPreDelay, parameter_pre_delay);
SL_NEWSYX_SAME_FIELD(SoundReverb, sl_newsyx_reverb_hi, parameterCrossTalk, parameter_cross_talk);
#endif
/** @endcond */

#endif
