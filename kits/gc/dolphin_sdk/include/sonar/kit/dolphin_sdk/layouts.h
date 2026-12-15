// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The host layouts of the SDK's structures the glue reads or writes, in the SDK's field order with pointers and
   callbacks at the host's width. A port checks its decompilation's declarations against them with
   sonar/kit/dolphin_sdk/layout_check.h, which compares each structure's size and the offset and size of the fields
   each structure's comment names. Each library's are in its own section. The SDK's OSThreadQueue, OSMessageQueue,
   OSMutex and OSAlarm are the dolphin_os kit's sl_dolphin_os_thread_queue, sl_dolphin_os_message_queue,
   sl_dolphin_os_mutex and sl_dolphin_os_alarm, which the glue passes straight to the kit. The matrix and vector
   types hold only floats, so they have the SDK's layout on any host and no checks. */
#ifndef SONAR_KIT_DOLPHIN_SDK_LAYOUTS_H
#define SONAR_KIT_DOLPHIN_SDK_LAYOUTS_H

#include <sonar/kit/dolphin_os/dolphin_os.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* ---- OS ---------------------------------------------------------------------------------------------------- */

/* The SDK's OSThreadQueue, OSMessageQueue, OSMutex and OSAlarm are kits/dolphin_os's sl_dolphin_os_thread_queue,
   sl_dolphin_os_message_queue, sl_dolphin_os_mutex and sl_dolphin_os_alarm, which the glue passes straight to the
   kit. */

/** OSContext: the console's registers. The host keeps none in it; OSClearContext clears mode and state, and a
    thread's own context is the first field of its OSThread. layout_check.h checks its size, mode and state. */
typedef struct sl_dolphin_sdk_context {
    uint32_t gpr[32];   /**< the general-purpose registers */
    uint32_t cr;        /**< the condition register */
    uint32_t lr;        /**< the link register */
    uint32_t ctr;       /**< the count register */
    uint32_t xer;       /**< the integer exception register */
    double fpr[32];     /**< the floating-point registers */
    uint32_t fpscr_pad; /**< the high word of the eight bytes the FPSCR is saved as */
    uint32_t fpscr;     /**< the floating-point status and control register */
    uint32_t srr0;      /**< save/restore register 0: the address the thread resumes at */
    uint32_t srr1;      /**< save/restore register 1: the machine state it resumes with */
    uint16_t mode;      /**< the SDK's mode flags, which OSClearContext clears */
    uint16_t state;     /**< the SDK's state flags, which OSClearContext clears */
    uint32_t gqr[8];    /**< the graphics quantization registers */
    double psf[32];     /**< the second values of the paired-single floating-point registers */
} sl_dolphin_sdk_context;

/** OSThreadLink and OSMutexLink: an entry's neighbors in a list the SDK keeps. */
typedef struct sl_dolphin_sdk_thread_link {
    void* next; /**< the next entry */
    void* prev; /**< the previous entry */
} sl_dolphin_sdk_thread_link;

/** OSThread. The kit knows a thread by its address; the glue keeps here the fields game code reads: state, attr,
    suspend, priority and base as the SDK kept them, val as OSCreateThread sets it, and the game's stack bounds with
    the SDK's magic word at stack_end. The links and queues stay NULL. layout_check.h checks its size and context,
    state, attr, suspend, priority, base, val, stack_base and stack_end. */
typedef struct sl_dolphin_sdk_thread {
    sl_dolphin_sdk_context context; /**< the thread's registers, of which the host keeps none */
    /** The SDK's state, an SL_DOLPHIN_OS_THREAD_* value, as of the thread's creation or its last OSResumeThread or
        OSSuspendThread. */
    uint16_t state;
    uint16_t attr;    /**< the SDK's attributes: 1 (OS_THREAD_ATTR_DETACH) for a detached thread, else 0 */
    int32_t suspend;  /**< the suspend count: 1 at creation; above 0 while suspended */
    int32_t priority; /**< the effective priority; a lower number runs first */
    int32_t base;     /**< the base priority, before any raise for a mutex; the glue keeps it equal to priority */
    void* val;        /**< the SDK's exit value; OSCreateThread sets (void*)-1 and the glue never changes it */
    sl_dolphin_os_thread_queue* queue;      /**< the queue the thread waits in; NULL */
    sl_dolphin_sdk_thread_link link;        /**< its entry in that queue; NULL */
    sl_dolphin_os_thread_queue queue_join;  /**< the threads waiting to join it; empty */
    void* mutex;                            /**< the mutex it waits for; NULL */
    sl_dolphin_os_thread_queue queue_mutex; /**< the mutexes it holds; empty */
    sl_dolphin_sdk_thread_link link_active; /**< its entry in the SDK's list of all threads; NULL */
    uint8_t* stack_base; /**< the top of the game's stack, as OSCreateThread was given it; NULL for the boot thread */
    uint32_t* stack_end; /**< the stack's lowest word, holding the SDK's magic 0xDEADBABE; NULL without a stack */
} sl_dolphin_sdk_thread;

/** OSResetFunctionInfo: OSRegisterResetFunction links the game's entries through next and prev in priority order,
    as the SDK did. layout_check.h checks its size and every field. */
typedef struct sl_dolphin_sdk_reset_function_info {
    /** Nonzero once ready for the reset. OSResetSystem calls it with final 0 until every entry is ready, then once
        with 1. */
    int (*func)(int final);
    uint32_t priority;                               /**< lower ones are called first */
    struct sl_dolphin_sdk_reset_function_info* next; /**< the next entry, which OSRegisterResetFunction sets */
    struct sl_dolphin_sdk_reset_function_info* prev; /**< the previous entry, which OSRegisterResetFunction sets */
} sl_dolphin_sdk_reset_function_info;

/** OSCalendarTime, which OSTicksToCalendarTime fills: mon from 0, mday from 1. layout_check.h checks its size and
    every field. */
typedef struct sl_dolphin_sdk_calendar_time {
    int32_t sec;  /**< seconds, 0 to 59 */
    int32_t min;  /**< minutes, 0 to 59 */
    int32_t hour; /**< hours, 0 to 23 */
    int32_t mday; /**< the day of the month, 1 to 31 */
    int32_t mon;  /**< months since January, 0 to 11 */
    int32_t year; /**< the year, such as 2001 */
    int32_t wday; /**< days since Sunday, 0 to 6 */
    int32_t yday; /**< days since January 1, 0 to 365 */
    int32_t msec; /**< milliseconds, 0 to 999 */
    int32_t usec; /**< microseconds, 0 to 999 */
} sl_dolphin_sdk_calendar_time;

/* ---- end OS ------------------------------------------------------------------------------------------------ */

/* ---- DVD and CARD ------------------------------------------------------------------------------------------ */

/** DVDDiskID: the disc header's first 32 bytes. layout_check.h checks its size and every field but padding. */
typedef struct sl_dolphin_sdk_dvd_disk_id {
    char game_name[4];       /**< the game code */
    char company[2];         /**< the maker code */
    uint8_t disk_number;     /**< which disc of the game this is, from 0 */
    uint8_t game_version;    /**< the release's version number */
    uint8_t streaming;       /**< nonzero when the game streams audio from the disc */
    uint8_t stream_buf_size; /**< the size of the audio stream's buffer the game asks for */
    uint8_t padding[22];     /**< the rest of the 32 bytes */
} sl_dolphin_sdk_dvd_disk_id;

typedef struct sl_dolphin_sdk_dvd_command_block sl_dolphin_sdk_dvd_command_block;
typedef struct sl_dolphin_sdk_dvd_file_info sl_dolphin_sdk_dvd_file_info;

/** DVDCBCallback: called when a command block's command ends, with the bytes it transferred or a negative error
    (-1 fatal, -3 canceled). */
typedef void (*sl_dolphin_sdk_dvd_cb_callback)(int32_t result, sl_dolphin_sdk_dvd_command_block* block);
/** DVDCallback: called when a file's asynchronous read ends, with the bytes it read or a negative error (-1 fatal,
    -3 canceled). */
typedef void (*sl_dolphin_sdk_dvd_callback)(int32_t result, sl_dolphin_sdk_dvd_file_info* file_info);

/** DVDCommandBlock: one disc command, queued until it ends. layout_check.h checks its size and every field. */
struct sl_dolphin_sdk_dvd_command_block {
    sl_dolphin_sdk_dvd_command_block* next; /**< the next block in the queue of commands */
    sl_dolphin_sdk_dvd_command_block* prev; /**< the previous block in the queue */
    uint32_t command;                       /**< the SDK's command code; the glue's reads set 1, a read */
    /** The SDK's state: -1 fatal error, 0 ended, 1 busy, 2 waiting in the queue, 3 cover closed, 10 canceled. */
    int32_t state;
    uint32_t offset; /**< where the read starts on the disc, in bytes: the file's start_addr plus the offset in it */
    uint32_t length; /**< the bytes to transfer */
    void* addr;      /**< where in memory the bytes go */
    uint32_t curr_transfer_size;             /**< the bytes of the transfer under way */
    uint32_t transferred_size;               /**< the bytes transferred so far */
    sl_dolphin_sdk_dvd_disk_id* id;          /**< the disc ID a disc ID read fills; the glue never uses it */
    sl_dolphin_sdk_dvd_cb_callback callback; /**< called when the command ends */
    void* user_data;                         /**< the game's own, which the glue leaves alone */
};

/** DVDFileInfo: an open disc file, as DVDOpen and DVDFastOpen fill it, with the command block its reads use.
    layout_check.h checks its size and every field. */
struct sl_dolphin_sdk_dvd_file_info {
    sl_dolphin_sdk_dvd_command_block cb;  /**< the command block of the file's reads */
    uint32_t start_addr;                  /**< where the file starts on the disc, in bytes */
    uint32_t length;                      /**< the file's size in bytes */
    sl_dolphin_sdk_dvd_callback callback; /**< called when an asynchronous read of the file ends */
};

/** CARDFileInfo: an open memory card file, as CARDOpen and CARDCreate fill it. layout_check.h checks its size and
    every field. */
typedef struct sl_dolphin_sdk_card_file_info {
    int32_t chan;     /**< the slot, 0 or 1; -1 once closed */
    int32_t file_no;  /**< the file's directory entry */
    int32_t offset;   /**< the SDK's position in the file; 0 at open */
    int32_t length;   /**< the SDK's length of the transfer under way; the glue never sets it */
    uint16_t i_block; /**< the SDK's current block; the file's first block at open */
} sl_dolphin_sdk_card_file_info;

/** CARDStat: a memory card file's directory details, which CARDGetStatus fills; CARDSetStatus writes back the
    banner, icon and comment fields. layout_check.h checks its size and every field. */
typedef struct sl_dolphin_sdk_card_stat {
    char file_name[32];    /**< the file's name, without a NUL when it uses all 32 bytes */
    uint32_t length;       /**< the file's size in bytes: its blocks times SL_CARD_BLOCK_SIZE */
    uint32_t time;         /**< the last change, in seconds since 2000-01-01 00:00 */
    uint8_t game_name[4];  /**< the game code of the game that owns the file */
    uint8_t company[2];    /**< the owner's maker code */
    uint8_t banner_format; /**< the banner's format, as sl_card_dir_entry's banner_format */
    uint32_t icon_addr;    /**< where the banner and icons start in the file, or SL_CARD_ADDRESS_NONE */
    uint16_t icon_format;  /**< the icons' formats, two bits each, as sl_card_dir_entry's icon_formats */
    uint16_t icon_speed;   /**< the icons' animation speeds, two bits each */
    uint32_t comment_addr; /**< where the file's two 32-byte comment lines are, or SL_CARD_ADDRESS_NONE */
    /** @name Graphics offsets */
    /** @{ */
    /** Where the file keeps its banner, the banner's palette, each icon, the icons' shared palette and the first
        byte after them, which CARDGetStatus works out from the formats as sl_card_graphics_layout does: offsets in
        the file, or SL_CARD_ADDRESS_NONE for what the file lacks; offset_data is 0 without an icon address. */
    uint32_t offset_banner;
    uint32_t offset_banner_tlut;
    uint32_t offset_icon[8];
    uint32_t offset_icon_tlut;
    uint32_t offset_data;
    /** @} */
} sl_dolphin_sdk_card_stat;

/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */

/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */

/** GXRenderModeObj, of which VIConfigure reads vi_tv_mode, fb_width and xfb_height, and whose SDK values render_mode.h
    gives. layout_check.h checks its size and every field. */
typedef struct sl_dolphin_sdk_gx_render_mode_obj {
    uint32_t vi_tv_mode;     /**< VITVMode: the format times 4, plus VI_INTERLACE, VI_NON_INTERLACE or VI_PROGRESSIVE */
    uint16_t fb_width;       /**< the frame buffer's width in pixels */
    uint16_t efb_height;     /**< the embedded frame buffer's height in lines */
    uint16_t xfb_height;     /**< the external frame buffer's height in lines */
    uint16_t vi_x_origin;    /**< where the VI starts the picture on screen, in its pixels from the left */
    uint16_t vi_y_origin;    /**< where the VI starts the picture on screen, in lines from the top */
    uint16_t vi_width;       /**< the picture's width on screen, in the VI's pixels */
    uint16_t vi_height;      /**< the picture's height on screen, in lines */
    uint32_t xfb_mode;       /**< VIXFBMode */
    uint8_t field_rendering; /**< nonzero when each frame renders one field */
    uint8_t aa;              /**< nonzero for the anti-aliased mode */
    uint8_t sample_pattern[12][2]; /**< the anti-aliasing sample positions, x and y, three for each of four pixels */
    uint8_t vfilter[7];            /**< the vertical filter's coefficients for copies to the external frame buffer */
} sl_dolphin_sdk_gx_render_mode_obj;

/** ARQRequest. Main memory's addresses are the host's; ARAM's are offsets in it. layout_check.h checks its size and
    every field. */
typedef struct sl_dolphin_sdk_arq_request {
    struct sl_dolphin_sdk_arq_request* next; /**< the next request in its queue, which ARQPostRequest links */
    uintptr_t owner;                         /**< the game's tag for the request, as ARQPostRequest was given it */
    uint32_t type;                           /**< 0: main memory to ARAM; 1: ARAM to main memory */
    uint32_t priority;                       /**< 0: low; 1: high */
    uintptr_t source; /**< where the copy reads: a main memory address for type 0, an ARAM offset for type 1 */
    uintptr_t dest;   /**< where the copy writes: an ARAM offset for type 0, a main memory address for type 1 */
    uint32_t length;  /**< the bytes to copy */
    void (*callback)(uintptr_t request); /**< ARQCallback, given the request's address */
} sl_dolphin_sdk_arq_request;

/** DSPTaskInfo: a task for the DSP, which DSPAddTask puts on the task list. layout_check.h checks its size and
    state, flags, iram_mmem_addr, iram_length, dram_mmem_addr, dram_length, the callbacks, next and prev. */
typedef struct sl_dolphin_sdk_dsp_task_info {
    uint32_t state;                            /**< 0: init; 1: running; 2: yielded; 3: done */
    uint32_t priority;                         /**< its place on the task list, which keeps lower numbers first */
    uint32_t flags;                            /**< 1: on the task list; 2: canceled, so that its next yield ends it */
    uint16_t* iram_mmem_addr;                  /**< the task's code in main memory, for the DSP's instruction RAM */
    uint32_t iram_length;                      /**< the code's length in bytes */
    uint32_t iram_addr;                        /**< where the code goes in the DSP's instruction RAM */
    uint16_t* dram_mmem_addr;                  /**< the task's data in main memory, for the DSP's data RAM */
    uint32_t dram_length;                      /**< the data's length in bytes */
    uint32_t dram_addr;                        /**< where the data goes in the DSP's data RAM */
    uint16_t dsp_init_vector;                  /**< the DSP address the task starts at */
    uint16_t dsp_resume_vector;                /**< the DSP address the task resumes at after a yield */
    void (*init_cb)(void* task);               /**< DSPCallback, given the task: called when the task starts */
    void (*res_cb)(void* task);                /**< called when it resumes */
    void (*done_cb)(void* task);               /**< called when it is done */
    void (*req_cb)(void* task);                /**< called when it asks the CPU for something */
    struct sl_dolphin_sdk_dsp_task_info* next; /**< the next task on the list */
    struct sl_dolphin_sdk_dsp_task_info* prev; /**< the previous task on the list */
    int64_t t_context;                         /**< the SDK's time field; the glue leaves it */
    int64_t t_task;                            /**< the SDK's time field; the glue leaves it */
} sl_dolphin_sdk_dsp_task_info;

/* ---- end devices ------------------------------------------------------------------------------------------- */

/* ---- matrices ---------------------------------------------------------------------------------------------- */

/** The SDK's Mtx (Mtx34): three rows of four floats, the fourth column the translation. */
typedef float sl_dolphin_sdk_mtx[3][4];
/** The SDK's Mtx44: four rows of four floats. */
typedef float sl_dolphin_sdk_mtx44[4][4];

/** Vec: a vector of three floats. */
typedef struct sl_dolphin_sdk_vec {
    float x; /**< the x component */
    float y; /**< the y component */
    float z; /**< the z component */
} sl_dolphin_sdk_vec;

/** Quaternion, and PSQuaternion as four floats in the same order. */
typedef struct sl_dolphin_sdk_quaternion {
    float x; /**< the vector part's x */
    float y; /**< the vector part's y */
    float z; /**< the vector part's z */
    float w; /**< the scalar part */
} sl_dolphin_sdk_quaternion;

/* ---- end matrices ------------------------------------------------------------------------------------------ */

SL_EXTERN_C_END

#endif
