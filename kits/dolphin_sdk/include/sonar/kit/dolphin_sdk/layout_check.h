// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Included by one C unit of a port's tests after its decompilation's SDK headers: asserts at compile time that the
   game's declarations of the SDK structures the glue reads have the glue's sizes and field offsets
   (sonar/kit/dolphin_sdk/layouts.h), named by the SDK's field names. A port whose SDK lays out a structure otherwise
   fails to build that unit. A port defines `SL_DOLPHIN_SDK_CHECK_NO_<LIBRARY>` for a library its SDK headers lack,
   where the library is OS, DVD, CARD, VI, PAD, AR or DSP. The OS checks also assert that the SDK's message flags,
   thread states, thread priorities and reset kinds have the dolphin_os kit's values. */
#ifndef SONAR_KIT_DOLPHIN_SDK_LAYOUT_CHECK_H
#define SONAR_KIT_DOLPHIN_SDK_LAYOUT_CHECK_H

#include <sonar/kit/dolphin_sdk/layouts.h>

#include <stddef.h>

/** Asserts at compile time that the game's structure `game` has the size of the glue's `glue`, failing with a
    message that names `game`. */
#define SL_DOLPHIN_SDK_SAME_SIZE(game, glue) _Static_assert(sizeof(game) == sizeof(glue), #game "'s size")
/** Asserts at compile time that `game_field` of the game's `game` has the offset and size of `glue_field` of the
    glue's `glue`, failing with a message that names the game's field. */
#define SL_DOLPHIN_SDK_SAME_FIELD(game, glue, game_field, glue_field)                                                  \
    _Static_assert(offsetof(game, game_field) == offsetof(glue, glue_field) &&                                         \
                       sizeof(((game*)0)->game_field) == sizeof(((glue*)0)->glue_field),                               \
                   #game "." #game_field " is not where the glue has it")

/* ---- OS ---------------------------------------------------------------------------------------------------- */

#ifndef SL_DOLPHIN_SDK_CHECK_NO_OS
/** @name OSThreadQueue */
/** @{ */
/** Checks the game's OSThreadQueue against sl_dolphin_os_thread_queue: its size, head and tail. */
SL_DOLPHIN_SDK_SAME_SIZE(OSThreadQueue, sl_dolphin_os_thread_queue);
SL_DOLPHIN_SDK_SAME_FIELD(OSThreadQueue, sl_dolphin_os_thread_queue, head, head);
SL_DOLPHIN_SDK_SAME_FIELD(OSThreadQueue, sl_dolphin_os_thread_queue, tail, tail);
/** @} */

/** @name OSMessageQueue */
/** @{ */
/** Checks the game's OSMessageQueue against sl_dolphin_os_message_queue: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(OSMessageQueue, sl_dolphin_os_message_queue);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, queueSend, queue_send);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, queueReceive, queue_receive);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, msgArray, msg_array);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, msgCount, msg_count);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, firstIndex, first_index);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, usedCount, used_count);
/** @} */

/** @name OSMutex */
/** @{ */
/** Checks the game's OSMutex against sl_dolphin_os_mutex: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(OSMutex, sl_dolphin_os_mutex);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, queue, queue);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, thread, thread);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, count, count);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, link, link);
/** @} */

/** @name OSAlarm */
/** @{ */
/** Checks the game's OSAlarm against sl_dolphin_os_alarm: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(OSAlarm, sl_dolphin_os_alarm);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, handler, handler);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, fire, fire);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, prev, prev);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, period, period);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, start, start);
/** @} */

/** @name OSContext */
/** @{ */
/** Checks the game's OSContext against sl_dolphin_sdk_context: its size, mode and state. */
SL_DOLPHIN_SDK_SAME_SIZE(OSContext, sl_dolphin_sdk_context);
SL_DOLPHIN_SDK_SAME_FIELD(OSContext, sl_dolphin_sdk_context, mode, mode);
SL_DOLPHIN_SDK_SAME_FIELD(OSContext, sl_dolphin_sdk_context, state, state);
/** @} */

/** @name OSThread */
/** @{ */
/** Checks the game's OSThread against sl_dolphin_sdk_thread: its size and the fields the glue keeps: context, state,
    attr, suspend, priority, base, val, stackBase and stackEnd. */
SL_DOLPHIN_SDK_SAME_SIZE(OSThread, sl_dolphin_sdk_thread);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, context, context);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, state, state);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, attr, attr);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, suspend, suspend);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, priority, priority);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, base, base);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, val, val);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, stackBase, stack_base);
SL_DOLPHIN_SDK_SAME_FIELD(OSThread, sl_dolphin_sdk_thread, stackEnd, stack_end);
/** @} */

/** @name OSResetFunctionInfo */
/** @{ */
/** Checks the game's OSResetFunctionInfo against sl_dolphin_sdk_reset_function_info: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, func, func);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, priority, priority);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, prev, prev);
/** @} */

/** @name OSCalendarTime */
/** @{ */
/** Checks the game's OSCalendarTime against sl_dolphin_sdk_calendar_time: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(OSCalendarTime, sl_dolphin_sdk_calendar_time);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, sec, sec);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, min, min);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, hour, hour);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, mday, mday);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, mon, mon);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, year, year);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, wday, wday);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, yday, yday);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, msec, msec);
SL_DOLPHIN_SDK_SAME_FIELD(OSCalendarTime, sl_dolphin_sdk_calendar_time, usec, usec);
/** @} */

_Static_assert(OS_MESSAGE_NOBLOCK == SL_DOLPHIN_OS_MESSAGE_NOBLOCK && OS_MESSAGE_BLOCK == SL_DOLPHIN_OS_MESSAGE_BLOCK,
               "the SDK's message flags");
_Static_assert(OS_THREAD_STATE_READY == SL_DOLPHIN_OS_THREAD_READY &&
                   OS_THREAD_STATE_RUNNING == SL_DOLPHIN_OS_THREAD_RUNNING &&
                   OS_THREAD_STATE_WAITING == SL_DOLPHIN_OS_THREAD_WAITING &&
                   OS_THREAD_STATE_MORIBUND == SL_DOLPHIN_OS_THREAD_MORIBUND,
               "the SDK's thread states");
_Static_assert(OS_PRIORITY_MIN == SL_DOLPHIN_OS_PRIORITY_MIN && OS_PRIORITY_MAX == SL_DOLPHIN_OS_PRIORITY_MAX,
               "the SDK's thread priorities");
_Static_assert(OS_RESET_RESTART == SL_DOLPHIN_OS_RESET_RESTART && OS_RESET_HOTRESET == SL_DOLPHIN_OS_RESET_HOTRESET &&
                   OS_RESET_SHUTDOWN == SL_DOLPHIN_OS_RESET_SHUTDOWN,
               "the SDK's reset kinds");
#endif

/* ---- end OS ------------------------------------------------------------------------------------------------ */

/* ---- DVD and CARD ------------------------------------------------------------------------------------------ */

#ifndef SL_DOLPHIN_SDK_CHECK_NO_DVD
/** @name DVDDiskID */
/** @{ */
/** Checks the game's DVDDiskID against sl_dolphin_sdk_dvd_disk_id: its size and every field but padding. */
SL_DOLPHIN_SDK_SAME_SIZE(DVDDiskID, sl_dolphin_sdk_dvd_disk_id);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, gameName, game_name);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, company, company);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, diskNumber, disk_number);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, gameVersion, game_version);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, streaming, streaming);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, streamBufSize, stream_buf_size);
/** @} */
/** @name DVDCommandBlock */
/** @{ */
/** Checks the game's DVDCommandBlock against sl_dolphin_sdk_dvd_command_block: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, prev, prev);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, command, command);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, state, state);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, offset, offset);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, addr, addr);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, currTransferSize, curr_transfer_size);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, transferredSize, transferred_size);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, id, id);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, callback, callback);
SL_DOLPHIN_SDK_SAME_FIELD(DVDCommandBlock, sl_dolphin_sdk_dvd_command_block, userData, user_data);
/** @} */
/** @name DVDFileInfo */
/** @{ */
/** Checks the game's DVDFileInfo against sl_dolphin_sdk_dvd_file_info: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(DVDFileInfo, sl_dolphin_sdk_dvd_file_info);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, cb, cb);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, startAddr, start_addr);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, callback, callback);
/** @} */
#endif

#ifndef SL_DOLPHIN_SDK_CHECK_NO_CARD
/** @name CARDFileInfo */
/** @{ */
/** Checks the game's CARDFileInfo against sl_dolphin_sdk_card_file_info: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(CARDFileInfo, sl_dolphin_sdk_card_file_info);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, chan, chan);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, fileNo, file_no);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, offset, offset);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, iBlock, i_block);
/** @} */
/** @name CARDStat */
/** @{ */
/** Checks the game's CARDStat against sl_dolphin_sdk_card_stat: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(CARDStat, sl_dolphin_sdk_card_stat);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, fileName, file_name);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, time, time);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, gameName, game_name);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, company, company);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, bannerFormat, banner_format);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, iconAddr, icon_addr);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, iconFormat, icon_format);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, iconSpeed, icon_speed);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, commentAddr, comment_addr);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, offsetBanner, offset_banner);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, offsetBannerTlut, offset_banner_tlut);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, offsetIcon, offset_icon);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, offsetIconTlut, offset_icon_tlut);
SL_DOLPHIN_SDK_SAME_FIELD(CARDStat, sl_dolphin_sdk_card_stat, offsetData, offset_data);
/** @} */
#endif

/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */

/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */

#include <sonar/kit/pad/pad.h>

#ifndef SL_DOLPHIN_SDK_CHECK_NO_VI
/** @name GXRenderModeObj */
/** @{ */
/** Checks the game's GXRenderModeObj against sl_dolphin_sdk_gx_render_mode_obj: its size and every field, since a
    seam copies the kit's render modes (render_mode.h) into the game's whole. */
SL_DOLPHIN_SDK_SAME_SIZE(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, viTVmode, vi_tv_mode);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, fbWidth, fb_width);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, efbHeight, efb_height);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, xfbHeight, xfb_height);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, viXOrigin, vi_x_origin);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, viYOrigin, vi_y_origin);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, viWidth, vi_width);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, viHeight, vi_height);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, xFBmode, xfb_mode);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, field_rendering, field_rendering);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, aa, aa);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, sample_pattern, sample_pattern);
SL_DOLPHIN_SDK_SAME_FIELD(GXRenderModeObj, sl_dolphin_sdk_gx_render_mode_obj, vfilter, vfilter);
/** @} */
#endif

#ifndef SL_DOLPHIN_SDK_CHECK_NO_PAD
/** @name PADStatus */
/** @{ */
/** Checks the game's PADStatus against sl_pad_status: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(PADStatus, sl_pad_status);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, button, button);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, stickX, stick_x);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, stickY, stick_y);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, substickX, substick_x);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, substickY, substick_y);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, triggerLeft, trigger_l);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, triggerRight, trigger_r);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, analogA, analog_a);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, analogB, analog_b);
SL_DOLPHIN_SDK_SAME_FIELD(PADStatus, sl_pad_status, err, err);
/** @} */
#endif

#ifndef SL_DOLPHIN_SDK_CHECK_NO_AR
/** @name ARQRequest */
/** @{ */
/** Checks the game's ARQRequest against sl_dolphin_sdk_arq_request: its size and every field. */
SL_DOLPHIN_SDK_SAME_SIZE(ARQRequest, sl_dolphin_sdk_arq_request);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, owner, owner);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, type, type);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, priority, priority);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, source, source);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, dest, dest);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(ARQRequest, sl_dolphin_sdk_arq_request, callback, callback);
/** @} */
#endif

#ifndef SL_DOLPHIN_SDK_CHECK_NO_DSP
/** @name DSPTaskInfo */
/** @{ */
/** Checks the game's DSPTaskInfo against sl_dolphin_sdk_dsp_task_info: its size, state, flags, the main memory
    addresses and lengths of its code and data, the callbacks, next and prev. */
SL_DOLPHIN_SDK_SAME_SIZE(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, state, state);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, flags, flags);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, iram_mmem_addr, iram_mmem_addr);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, iram_length, iram_length);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, dram_mmem_addr, dram_mmem_addr);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, dram_length, dram_length);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, init_cb, init_cb);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, res_cb, res_cb);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, done_cb, done_cb);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, req_cb, req_cb);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(DSPTaskInfo, sl_dolphin_sdk_dsp_task_info, prev, prev);
/** @} */
#endif

/* ---- end devices ------------------------------------------------------------------------------------------- */

#endif
