// SPDX-License-Identifier: GPL-3.0-or-later
/* The Dolphin SDK's glue: the GameCube SDK's functions under their own names, with C linkage, for any GameCube port. OS
   stands on kits/dolphin_os, VI and PAD on their kits, CARD on kits/card, DVD on the disc's package, AR and AI on
   core's memory and audio, and the matrices are C.

   The SDK's names are the SDK's interface, not sonarlib's API: no sonarlib header declares them. A port's game
   code declares them through its decompilation's SDK headers, and checks those headers' layouts against the glue's
   with sonar/kit/dolphin_sdk/layout_check.h. This header is the kit's set-up, the only sl_ API it adds.

   The kit is a static library in every build, the shared one too (cmake/SonarLibrary.cmake), so its functions carry
   no SL_API.

   The SDK's own init functions start the kits they stand on: OSInit creates main memory, VIInit starts the video
   kit, PADInit the pad kit and CARDInit the card kit. sl_dolphin_sdk_shutdown stops what they started. A port sets
   the pad kit up through the desc, not with its own sl_pad_init, which PADInit's would replace. */
#ifndef SONAR_KIT_DOLPHIN_SDK_DOLPHIN_SDK_H
#define SONAR_KIT_DOLPHIN_SDK_DOLPHIN_SDK_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

typedef struct sl_dolphin_sdk_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_dolphin_sdk_desc); /* in C: SL_SIZE(sl_dolphin_sdk_desc) */
    uint32_t main_memory_size; /* 0: the console's 24 MB */
    uint32_t aram_size;        /* 0: the console's 16 MB */
    const char* disc;          /* the disc package's mount, as sl_fs paths begin, such as "game:"; NULL: "game:" */
    uint32_t tv_format;        /* the SDK's VI_NTSC to VI_EURGB60 (SL_VI_TV_*) */
    int32_t pad_tick_view;     /* PADInit's pad kit: nonzero reads SL_INPUT_VIEW_TICK, 0 SL_INPUT_VIEW_RETRACE */
} sl_dolphin_sdk_desc;

/* A DSP microcode a kit runs on the host for the middleware that drove it. The glue's DSP library hands it the tasks
   the game adds and the mail the game sends, and polls it for mail back. Every callback runs on the thread of the SDK
   call that caused it. */
typedef struct sl_dolphin_sdk_dsp {
    uint32_t struct_size SL_SIZE_INIT(sl_dolphin_sdk_dsp); /* in C: SL_SIZE(sl_dolphin_sdk_dsp) */
    void* user;
    /* DSPAddTask: the task's microcode, as its iram_mmem_addr and iram_length, and its DRAM init. */
    void (*add_task)(void* user, const void* iram, uint32_t iram_length, const void* dram, uint32_t dram_length);
    /* DSPSendMailToDSP: one mail from the CPU. */
    void (*mail_to_dsp)(void* user, uint32_t mail);
    /* DSPCheckMailFromDSP and DSPReadMailFromDSP: nonzero with a mail the DSP sent, which *mail then holds. */
    int (*mail_from_dsp)(void* user, uint32_t* mail);
} sl_dolphin_sdk_dsp;

/* Keeps the desc for the SDK's init functions; NULL takes every default. Call it once before the game's OSInit.
   SL_ERROR_ALREADY_INITIALIZED when called twice without a shutdown, SL_ERROR_INVALID_ARGUMENT for a size the
   console could not have (main memory under 24 MB or past 64 MB, ARAM past 16 MB). */
sl_result sl_dolphin_sdk_init(const sl_dolphin_sdk_desc* desc);
/* Stops the kits the SDK's init functions started and forgets every SDK object the glue holds. */
void sl_dolphin_sdk_shutdown(void);
/* The microcode the DSP library runs; NULL takes it away, and the DSP then takes no task and sends no mail. The
   table is copied. */
sl_result sl_dolphin_sdk_set_dsp(const sl_dolphin_sdk_dsp* microcode);

SL_EXTERN_C_END

#endif
