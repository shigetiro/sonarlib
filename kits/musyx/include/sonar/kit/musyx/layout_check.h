// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Included by one C or C++ unit of a port after its MusyX headers: asserts at compile time that the game's
   declarations of the records MusyX's hardware layer shares with the rest of MusyX have the kit's sizes and field
   offsets (sonar/kit/musyx/layouts.h), named by MusyX's field names. A port whose MusyX lays out a record otherwise
   fails to build that unit. The checks are in three groups, by where MusyX declares the records; a port defines
   `SL_MUSYX_CHECK_NO_<GROUP>` for a group its headers lack:

   - INTERFACE, MusyX's public header: SND_AUX_INFO, SND_STUDIO_INPUT and SND_HOOKS;
   - LAYER, the layer's header: SND_STUDIO_TYPE's values, DSPADPCMblock, DSPADPCMplusInfo, SNDADPCMinfo,
     ADSR_VARS, ADSR_INFO and SAMPLE_INFO;
   - SYNTH, the runtime's own header: SynthInfo, SynthSampleHeader and SynthSDirData.

   The callbacks' types, SND_AUX_CALLBACK, SND_MESSAGE_CALLBACK and ARAMTransferCallback, are not checked: their
   parameters are in each record's comment in layouts.h. */
#ifndef SONAR_KIT_MUSYX_LAYOUT_CHECK_H
#define SONAR_KIT_MUSYX_LAYOUT_CHECK_H

#include <sonar/kit/musyx/layouts.h>

#include <stddef.h>

#ifdef __cplusplus
/** Asserts at compile time; C11's _Static_assert, or C++'s static_assert. */
#define SL_MUSYX_STATIC_ASSERT(condition, message) static_assert(condition, message)
#else
/** Asserts at compile time; C11's _Static_assert, or C++'s static_assert. */
#define SL_MUSYX_STATIC_ASSERT(condition, message) _Static_assert(condition, message)
#endif

/** Asserts at compile time that the game's record `game` has the size of the kit's `kit`, failing with a message
    that names `game`. */
#define SL_MUSYX_SAME_SIZE(game, kit) SL_MUSYX_STATIC_ASSERT(sizeof(game) == sizeof(kit), #game "'s size")
/** Asserts at compile time that `game_field` of the game's `game` has the offset and size of `kit_field` of the
    kit's `kit`, failing with a message that names the game's field. A field may be a nested designator. */
#define SL_MUSYX_SAME_FIELD(game, kit, game_field, kit_field)                                                          \
    SL_MUSYX_STATIC_ASSERT(offsetof(game, game_field) == offsetof(kit, kit_field) &&                                   \
                               sizeof(((game*)0)->game_field) == sizeof(((kit*)0)->kit_field),                         \
                           #game "." #game_field " is not where the kit has it")

/* ---- MusyX's public header ----------------------------------------------------------------------------------- */

#ifndef SL_MUSYX_CHECK_NO_INTERFACE
/** @name SND_AUX_INFO */
/** @{ */
/** Checks the game's SND_AUX_INFO against sl_musyx_aux_info: its size and every field. */
SL_MUSYX_SAME_SIZE(SND_AUX_INFO, sl_musyx_aux_info);
SL_MUSYX_SAME_FIELD(SND_AUX_INFO, sl_musyx_aux_info, data.bufferUpdate.left, data.buffer_update.left);
SL_MUSYX_SAME_FIELD(SND_AUX_INFO, sl_musyx_aux_info, data.bufferUpdate.right, data.buffer_update.right);
SL_MUSYX_SAME_FIELD(SND_AUX_INFO, sl_musyx_aux_info, data.bufferUpdate.surround, data.buffer_update.surround);
SL_MUSYX_SAME_FIELD(SND_AUX_INFO, sl_musyx_aux_info, data.parameterUpdate.para, data.parameter_update.para);
/** @} */

/** @name SND_STUDIO_INPUT */
/** @{ */
/** Checks the game's SND_STUDIO_INPUT against sl_musyx_studio_input: its size and every field. */
SL_MUSYX_SAME_SIZE(SND_STUDIO_INPUT, sl_musyx_studio_input);
SL_MUSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_musyx_studio_input, vol, vol);
SL_MUSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_musyx_studio_input, volA, vol_a);
SL_MUSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_musyx_studio_input, volB, vol_b);
SL_MUSYX_SAME_FIELD(SND_STUDIO_INPUT, sl_musyx_studio_input, srcStudio, src_studio);
/** @} */

/** @name SND_HOOKS */
/** @{ */
/** Checks the game's SND_HOOKS against sl_musyx_hooks: its size and both fields. */
SL_MUSYX_SAME_SIZE(SND_HOOKS, sl_musyx_hooks);
SL_MUSYX_SAME_FIELD(SND_HOOKS, sl_musyx_hooks, malloc, malloc);
SL_MUSYX_SAME_FIELD(SND_HOOKS, sl_musyx_hooks, free, free);
/** @} */
#endif

/* ---- The layer's header ---------------------------------------------------------------------------------------- */

#ifndef SL_MUSYX_CHECK_NO_LAYER
/** @name SND_STUDIO_TYPE */
/** @{ */
/** Checks the game's SND_STUDIO_TYPE against sl_musyx_studio_type: its size and the two types the layer mixes. */
SL_MUSYX_SAME_SIZE(SND_STUDIO_TYPE, sl_musyx_studio_type);
SL_MUSYX_STATIC_ASSERT((int)SND_STUDIO_TYPE_STD == (int)SL_MUSYX_STUDIO_TYPE_STD, "SND_STUDIO_TYPE_STD's value");
SL_MUSYX_STATIC_ASSERT((int)SND_STUDIO_TYPE_DPL2 == (int)SL_MUSYX_STUDIO_TYPE_DPL2, "SND_STUDIO_TYPE_DPL2's value");
/** @} */

/** @name DSPADPCMblock */
/** @{ */
/** Checks the game's DSPADPCMblock against sl_musyx_adpcm_block: its size and every field. */
SL_MUSYX_SAME_SIZE(DSPADPCMblock, sl_musyx_adpcm_block);
SL_MUSYX_SAME_FIELD(DSPADPCMblock, sl_musyx_adpcm_block, Y0, y0);
SL_MUSYX_SAME_FIELD(DSPADPCMblock, sl_musyx_adpcm_block, Y1, y1);
SL_MUSYX_SAME_FIELD(DSPADPCMblock, sl_musyx_adpcm_block, PS, ps);
SL_MUSYX_SAME_FIELD(DSPADPCMblock, sl_musyx_adpcm_block, reserved, reserved);
/** @} */

/** @name DSPADPCMplusInfo */
/** @{ */
/** Checks the game's DSPADPCMplusInfo against sl_musyx_adpcm_plus_info: its size and every field. */
SL_MUSYX_SAME_SIZE(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, numCoef, num_coef);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, initialPS, initial_ps);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, loopPS, loop_ps);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, loopY0, loop_y0);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, loopY1, loop_y1);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, coefTab, coef_tab);
SL_MUSYX_SAME_FIELD(DSPADPCMplusInfo, sl_musyx_adpcm_plus_info, blk, blk);
/** @} */

/** @name SNDADPCMinfo */
/** @{ */
/** Checks the game's SNDADPCMinfo against sl_musyx_adpcm_info: its size and every field. */
SL_MUSYX_SAME_SIZE(SNDADPCMinfo, sl_musyx_adpcm_info);
SL_MUSYX_SAME_FIELD(SNDADPCMinfo, sl_musyx_adpcm_info, numCoef, num_coef);
SL_MUSYX_SAME_FIELD(SNDADPCMinfo, sl_musyx_adpcm_info, initialPS, initial_ps);
SL_MUSYX_SAME_FIELD(SNDADPCMinfo, sl_musyx_adpcm_info, loopPS, loop_ps);
SL_MUSYX_SAME_FIELD(SNDADPCMinfo, sl_musyx_adpcm_info, loopY0, loop_y0);
SL_MUSYX_SAME_FIELD(SNDADPCMinfo, sl_musyx_adpcm_info, loopY1, loop_y1);
SL_MUSYX_SAME_FIELD(SNDADPCMinfo, sl_musyx_adpcm_info, coefTab, coef_tab);
/** @} */

/** @name ADSR_VARS */
/** @{ */
/** Checks the game's ADSR_VARS against sl_musyx_adsr_vars: its size and every field. */
SL_MUSYX_SAME_SIZE(ADSR_VARS, sl_musyx_adsr_vars);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, mode, mode);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, state, state);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, cnt, cnt);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, currentVolume, current_volume);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, currentIndex, current_index);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, currentDelta, current_delta);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.dls.aTime, data.dls.a_time);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.dls.dTime, data.dls.d_time);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.dls.sLevel, data.dls.s_level);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.dls.rTime, data.dls.r_time);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.dls.cutOff, data.dls.cut_off);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.dls.aMode, data.dls.a_mode);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.linear.aTime, data.linear.a_time);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.linear.dTime, data.linear.d_time);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.linear.sLevel, data.linear.s_level);
SL_MUSYX_SAME_FIELD(ADSR_VARS, sl_musyx_adsr_vars, data.linear.rTime, data.linear.r_time);
/** @} */

/** @name ADSR_INFO */
/** @{ */
/** Checks the game's ADSR_INFO against sl_musyx_adsr_info: its size and every field. */
SL_MUSYX_SAME_SIZE(ADSR_INFO, sl_musyx_adsr_info);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.dls.atime, data.dls.atime);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.dls.dtime, data.dls.dtime);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.dls.slevel, data.dls.slevel);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.dls.rtime, data.dls.rtime);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.linear.atime, data.linear.atime);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.linear.dtime, data.linear.dtime);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.linear.slevel, data.linear.slevel);
SL_MUSYX_SAME_FIELD(ADSR_INFO, sl_musyx_adsr_info, data.linear.rtime, data.linear.rtime);
/** @} */

/** @name SAMPLE_INFO */
/** @{ */
/** Checks the game's SAMPLE_INFO against sl_musyx_sample_info: its size and every field. */
SL_MUSYX_SAME_SIZE(SAMPLE_INFO, sl_musyx_sample_info);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, info, info);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, addr, addr);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, extraData, extra_data);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, offset, offset);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, length, length);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, loop, loop);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, loopLength, loop_length);
SL_MUSYX_SAME_FIELD(SAMPLE_INFO, sl_musyx_sample_info, compType, comp_type);
/** @} */
#endif

/* ---- The runtime's own header ---------------------------------------------------------------------------------- */

#ifndef SL_MUSYX_CHECK_NO_SYNTH
/** @name SynthInfo */
/** @{ */
/** Checks the game's SynthInfo against sl_musyx_synth_info: its size and every field. */
SL_MUSYX_SAME_SIZE(SynthInfo, sl_musyx_synth_info);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, mixFrq, mix_frq);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, numSamples, num_samples);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, pbInfo.frq, pb_info.frq);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, pbInfo.stereo, pb_info.stereo);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, pbInfo.bits, pb_info.bits);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, pbInfo.deviceName, pb_info.device_name);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, pbInfo.versionText, pb_info.version_text);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, voiceNum, voice_num);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, maxMusic, max_music);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, maxSFX, max_sfx);
SL_MUSYX_SAME_FIELD(SynthInfo, sl_musyx_synth_info, studioNum, studio_num);
/** @} */

/** @name SynthSampleHeader */
/** @{ */
/** Checks the game's SynthSampleHeader against sl_musyx_sample_header: its size and every field. */
SL_MUSYX_SAME_SIZE(SynthSampleHeader, sl_musyx_sample_header);
SL_MUSYX_SAME_FIELD(SynthSampleHeader, sl_musyx_sample_header, info, info);
SL_MUSYX_SAME_FIELD(SynthSampleHeader, sl_musyx_sample_header, length, length);
SL_MUSYX_SAME_FIELD(SynthSampleHeader, sl_musyx_sample_header, loopOffset, loop_offset);
SL_MUSYX_SAME_FIELD(SynthSampleHeader, sl_musyx_sample_header, loopLength, loop_length);
/** @} */

/** @name SynthSDirData */
/** @{ */
/** Checks the game's SynthSDirData against sl_musyx_sdir_entry, as sl_musyx_group_to_host lays it out: its size and
    every field. */
SL_MUSYX_SAME_SIZE(SynthSDirData, sl_musyx_sdir_entry);
SL_MUSYX_SAME_FIELD(SynthSDirData, sl_musyx_sdir_entry, id, id);
SL_MUSYX_SAME_FIELD(SynthSDirData, sl_musyx_sdir_entry, ref_cnt, ref_cnt);
SL_MUSYX_SAME_FIELD(SynthSDirData, sl_musyx_sdir_entry, offset, offset);
SL_MUSYX_SAME_FIELD(SynthSDirData, sl_musyx_sdir_entry, addr, addr);
SL_MUSYX_SAME_FIELD(SynthSDirData, sl_musyx_sdir_entry, header, header);
SL_MUSYX_SAME_FIELD(SynthSDirData, sl_musyx_sdir_entry, extraData, extra_data);
/** @} */
#endif

#endif
