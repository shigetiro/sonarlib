/* The host layouts of the SDK's structures the glue reads or writes (decisions.md D53), in the SDK's field order
   with pointers and callbacks at the host's width. A port checks its decompilation's declarations against them with
   sonar/dolphin_sdk/layout_check.h. Each library's are in its own section. */
#ifndef SONAR_DOLPHIN_SDK_LAYOUTS_H
#define SONAR_DOLPHIN_SDK_LAYOUTS_H

#include <sonar/dolphin_os/os.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* ---- OS ---------------------------------------------------------------------------------------------------- */

/* The SDK's OSThreadQueue, OSMessageQueue, OSMutex and OSAlarm are kits/dolphin_os's sl_dolphin_os_thread_queue,
   sl_dolphin_os_message_queue, sl_dolphin_os_mutex and sl_dolphin_os_alarm, which the glue passes straight to the
   kit. */

/* OSContext: the console's registers. The host keeps none in it; OSClearContext clears mode and state, and a
   thread's own context is the first field of its OSThread. */
typedef struct sl_dolphin_sdk_context {
    uint32_t gpr[32];
    uint32_t cr;
    uint32_t lr;
    uint32_t ctr;
    uint32_t xer;
    double fpr[32];
    uint32_t fpscr_pad;
    uint32_t fpscr;
    uint32_t srr0;
    uint32_t srr1;
    uint16_t mode;
    uint16_t state;
    uint32_t gqr[8];
    double psf[32];
} sl_dolphin_sdk_context;

/* OSThreadLink and OSMutexLink. */
typedef struct sl_dolphin_sdk_thread_link {
    void* next;
    void* prev;
} sl_dolphin_sdk_thread_link;

/* OSThread. The kit knows a thread by its address; the glue keeps here the fields game code reads: state, attr,
   suspend, priority and base as the SDK kept them, val, and the game's stack bounds with the SDK's magic word at
   stack_end. The links and queues stay NULL. */
typedef struct sl_dolphin_sdk_thread {
    sl_dolphin_sdk_context context;
    uint16_t state;
    uint16_t attr;
    int32_t suspend;
    int32_t priority;
    int32_t base;
    void* val;
    sl_dolphin_os_thread_queue* queue;
    sl_dolphin_sdk_thread_link link;
    sl_dolphin_os_thread_queue queue_join;
    void* mutex;
    sl_dolphin_os_thread_queue queue_mutex;
    sl_dolphin_sdk_thread_link link_active;
    uint8_t* stack_base;
    uint32_t* stack_end;
} sl_dolphin_sdk_thread;

/* OSResetFunctionInfo: OSRegisterResetFunction links the game's entries through next and prev in priority order,
   as the SDK did. */
typedef struct sl_dolphin_sdk_reset_function_info {
    int (*func)(int final);
    uint32_t priority;
    struct sl_dolphin_sdk_reset_function_info* next;
    struct sl_dolphin_sdk_reset_function_info* prev;
} sl_dolphin_sdk_reset_function_info;

/* OSCalendarTime, which OSTicksToCalendarTime fills: mon from 0, mday from 1. */
typedef struct sl_dolphin_sdk_calendar_time {
    int32_t sec;
    int32_t min;
    int32_t hour;
    int32_t mday;
    int32_t mon;
    int32_t year;
    int32_t wday;
    int32_t yday;
    int32_t msec;
    int32_t usec;
} sl_dolphin_sdk_calendar_time;

/* ---- end OS ------------------------------------------------------------------------------------------------ */

/* ---- DVD and CARD ------------------------------------------------------------------------------------------ */

/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */

/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */

/* ---- end devices ------------------------------------------------------------------------------------------- */

/* ---- matrices ---------------------------------------------------------------------------------------------- */

/* The SDK's Mtx (Mtx34), three rows of four, and Mtx44. */
typedef float sl_dolphin_sdk_mtx[3][4];
typedef float sl_dolphin_sdk_mtx44[4][4];

/* Vec. */
typedef struct sl_dolphin_sdk_vec {
    float x;
    float y;
    float z;
} sl_dolphin_sdk_vec;

/* Quaternion, and PSQuaternion as four floats in the same order. */
typedef struct sl_dolphin_sdk_quaternion {
    float x;
    float y;
    float z;
    float w;
} sl_dolphin_sdk_quaternion;

/* ---- end matrices ------------------------------------------------------------------------------------------ */

SL_EXTERN_C_END

#endif
