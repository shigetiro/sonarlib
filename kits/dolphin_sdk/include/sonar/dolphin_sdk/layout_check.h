/* Included by one C unit of a port's tests after its decompilation's SDK headers: asserts at compile time that the
   game's declarations of the SDK structures the glue reads have the glue's sizes and field offsets
   (sonar/dolphin_sdk/layouts.h), named by the SDK's field names. A port whose SDK lays out a structure otherwise
   fails to build that unit. A port defines SL_DOLPHIN_SDK_CHECK_NO_<LIBRARY> for a library its SDK headers lack. */
#ifndef SONAR_DOLPHIN_SDK_LAYOUT_CHECK_H
#define SONAR_DOLPHIN_SDK_LAYOUT_CHECK_H

#include <sonar/dolphin_sdk/layouts.h>

#include <stddef.h>

#define SL_DOLPHIN_SDK_SAME_SIZE(game, glue) _Static_assert(sizeof(game) == sizeof(glue), #game "'s size")
#define SL_DOLPHIN_SDK_SAME_FIELD(game, glue, game_field, glue_field)                                               \
    _Static_assert(offsetof(game, game_field) == offsetof(glue, glue_field) &&                                      \
                       sizeof(((game*)0)->game_field) == sizeof(((glue*)0)->glue_field),                            \
                   #game "." #game_field " is not where the glue has it")

/* ---- OS ---------------------------------------------------------------------------------------------------- */

#ifndef SL_DOLPHIN_SDK_CHECK_NO_OS
SL_DOLPHIN_SDK_SAME_SIZE(OSThreadQueue, sl_dolphin_os_thread_queue);
SL_DOLPHIN_SDK_SAME_FIELD(OSThreadQueue, sl_dolphin_os_thread_queue, head, head);
SL_DOLPHIN_SDK_SAME_FIELD(OSThreadQueue, sl_dolphin_os_thread_queue, tail, tail);

SL_DOLPHIN_SDK_SAME_SIZE(OSMessageQueue, sl_dolphin_os_message_queue);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, queueSend, queue_send);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, queueReceive, queue_receive);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, msgArray, msg_array);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, msgCount, msg_count);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, firstIndex, first_index);
SL_DOLPHIN_SDK_SAME_FIELD(OSMessageQueue, sl_dolphin_os_message_queue, usedCount, used_count);

SL_DOLPHIN_SDK_SAME_SIZE(OSMutex, sl_dolphin_os_mutex);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, queue, queue);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, thread, thread);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, count, count);
SL_DOLPHIN_SDK_SAME_FIELD(OSMutex, sl_dolphin_os_mutex, link, link);

SL_DOLPHIN_SDK_SAME_SIZE(OSAlarm, sl_dolphin_os_alarm);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, handler, handler);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, fire, fire);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, prev, prev);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, period, period);
SL_DOLPHIN_SDK_SAME_FIELD(OSAlarm, sl_dolphin_os_alarm, start, start);

SL_DOLPHIN_SDK_SAME_SIZE(OSContext, sl_dolphin_sdk_context);
SL_DOLPHIN_SDK_SAME_FIELD(OSContext, sl_dolphin_sdk_context, mode, mode);
SL_DOLPHIN_SDK_SAME_FIELD(OSContext, sl_dolphin_sdk_context, state, state);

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

SL_DOLPHIN_SDK_SAME_SIZE(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, func, func);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, priority, priority);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, next, next);
SL_DOLPHIN_SDK_SAME_FIELD(OSResetFunctionInfo, sl_dolphin_sdk_reset_function_info, prev, prev);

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
SL_DOLPHIN_SDK_SAME_SIZE(DVDDiskID, sl_dolphin_sdk_dvd_disk_id);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, gameName, game_name);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, company, company);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, diskNumber, disk_number);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, gameVersion, game_version);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, streaming, streaming);
SL_DOLPHIN_SDK_SAME_FIELD(DVDDiskID, sl_dolphin_sdk_dvd_disk_id, streamBufSize, stream_buf_size);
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
SL_DOLPHIN_SDK_SAME_SIZE(DVDFileInfo, sl_dolphin_sdk_dvd_file_info);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, cb, cb);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, startAddr, start_addr);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(DVDFileInfo, sl_dolphin_sdk_dvd_file_info, callback, callback);
#endif

#ifndef SL_DOLPHIN_SDK_CHECK_NO_CARD
SL_DOLPHIN_SDK_SAME_SIZE(CARDFileInfo, sl_dolphin_sdk_card_file_info);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, chan, chan);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, fileNo, file_no);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, offset, offset);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, length, length);
SL_DOLPHIN_SDK_SAME_FIELD(CARDFileInfo, sl_dolphin_sdk_card_file_info, iBlock, i_block);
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
#endif

/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */



/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */


/* ---- end devices ------------------------------------------------------------------------------------------- */

#endif
