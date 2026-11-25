// SPDX-License-Identifier: GPL-3.0-or-later
/* The host layouts of the SDK's structures the glue reads or writes, in the SDK's field order with pointers and
   callbacks at the host's width. A port checks its decompilation's declarations against them with
   sonar/kit/dolphin_sdk/layout_check.h. Each library's are in its own section. */
#ifndef SONAR_KIT_DOLPHIN_SDK_LAYOUTS_H
#define SONAR_KIT_DOLPHIN_SDK_LAYOUTS_H

#include <sonar/kit/dolphin_os/dolphin_os.h>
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

/* DVDDiskID: the disc header's first 32 bytes. */
typedef struct sl_dolphin_sdk_dvd_disk_id {
    char game_name[4];
    char company[2];
    uint8_t disk_number;
    uint8_t game_version;
    uint8_t streaming;
    uint8_t stream_buf_size;
    uint8_t padding[22];
} sl_dolphin_sdk_dvd_disk_id;

typedef struct sl_dolphin_sdk_dvd_command_block sl_dolphin_sdk_dvd_command_block;
typedef struct sl_dolphin_sdk_dvd_file_info sl_dolphin_sdk_dvd_file_info;

/* DVDCBCallback and DVDCallback. */
typedef void (*sl_dolphin_sdk_dvd_cb_callback)(int32_t result, sl_dolphin_sdk_dvd_command_block* block);
typedef void (*sl_dolphin_sdk_dvd_callback)(int32_t result, sl_dolphin_sdk_dvd_file_info* file_info);

/* DVDCommandBlock. */
struct sl_dolphin_sdk_dvd_command_block {
    sl_dolphin_sdk_dvd_command_block* next;
    sl_dolphin_sdk_dvd_command_block* prev;
    uint32_t command;
    int32_t state;
    uint32_t offset;
    uint32_t length;
    void* addr;
    uint32_t curr_transfer_size;
    uint32_t transferred_size;
    sl_dolphin_sdk_dvd_disk_id* id;
    sl_dolphin_sdk_dvd_cb_callback callback;
    void* user_data;
};

/* DVDFileInfo. */
struct sl_dolphin_sdk_dvd_file_info {
    sl_dolphin_sdk_dvd_command_block cb;
    uint32_t start_addr;
    uint32_t length;
    sl_dolphin_sdk_dvd_callback callback;
};

/* CARDFileInfo. */
typedef struct sl_dolphin_sdk_card_file_info {
    int32_t chan;
    int32_t file_no;
    int32_t offset;
    int32_t length;
    uint16_t i_block;
} sl_dolphin_sdk_card_file_info;

/* CARDStat. */
typedef struct sl_dolphin_sdk_card_stat {
    char file_name[32];
    uint32_t length;
    uint32_t time;
    uint8_t game_name[4];
    uint8_t company[2];
    uint8_t banner_format;
    uint32_t icon_addr;
    uint16_t icon_format;
    uint16_t icon_speed;
    uint32_t comment_addr;
    uint32_t offset_banner;
    uint32_t offset_banner_tlut;
    uint32_t offset_icon[8];
    uint32_t offset_icon_tlut;
    uint32_t offset_data;
} sl_dolphin_sdk_card_stat;

/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */

/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */

/* GXRenderModeObj, of which VIConfigure reads vi_tv_mode, fb_width and xfb_height. */
typedef struct sl_dolphin_sdk_gx_render_mode_obj {
    uint32_t vi_tv_mode; /* VITVMode: the format times 4, plus VI_INTERLACE, VI_NON_INTERLACE or VI_PROGRESSIVE */
    uint16_t fb_width;
    uint16_t efb_height;
    uint16_t xfb_height;
    uint16_t vi_x_origin;
    uint16_t vi_y_origin;
    uint16_t vi_width;
    uint16_t vi_height;
    uint32_t xfb_mode; /* VIXFBMode */
    uint8_t field_rendering;
    uint8_t aa;
    uint8_t sample_pattern[12][2];
    uint8_t vfilter[7];
} sl_dolphin_sdk_gx_render_mode_obj;

/* ARQRequest. Main memory's addresses are the host's; ARAM's are offsets in it. */
typedef struct sl_dolphin_sdk_arq_request {
    struct sl_dolphin_sdk_arq_request* next;
    uintptr_t owner;
    uint32_t type;     /* 0: main memory to ARAM; 1: ARAM to main memory */
    uint32_t priority; /* 0: low; 1: high */
    uintptr_t source;
    uintptr_t dest;
    uint32_t length;
    void (*callback)(uintptr_t request); /* ARQCallback, given the request's address */
} sl_dolphin_sdk_arq_request;

/* DSPTaskInfo. */
typedef struct sl_dolphin_sdk_dsp_task_info {
    uint32_t state; /* 0: init; 1: running; 2: yielded; 3: done */
    uint32_t priority;
    uint32_t flags; /* 1: on the task list */
    uint16_t* iram_mmem_addr;
    uint32_t iram_length;
    uint32_t iram_addr;
    uint16_t* dram_mmem_addr;
    uint32_t dram_length;
    uint32_t dram_addr;
    uint16_t dsp_init_vector;
    uint16_t dsp_resume_vector;
    void (*init_cb)(void* task); /* DSPCallback, given the task */
    void (*res_cb)(void* task);
    void (*done_cb)(void* task);
    void (*req_cb)(void* task);
    struct sl_dolphin_sdk_dsp_task_info* next;
    struct sl_dolphin_sdk_dsp_task_info* prev;
    int64_t t_context;
    int64_t t_task;
} sl_dolphin_sdk_dsp_task_info;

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
