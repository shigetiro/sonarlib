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


/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */



/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */


/* ---- end devices ------------------------------------------------------------------------------------------- */

#endif
