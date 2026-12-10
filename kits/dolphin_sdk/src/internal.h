// SPDX-License-Identifier: GPL-3.0-or-later
/* What the glue's libraries share. Private to the kit. */
#ifndef SONAR_DOLPHIN_SDK_INTERNAL_H
#define SONAR_DOLPHIN_SDK_INTERNAL_H

#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

#define SL_DSDK_MAIN_MEMORY_DEFAULT (24u << 20)
#define SL_DSDK_ARAM_DEFAULT (16u << 20)

/* The desc sl_dolphin_sdk_init kept, its defaults filled; every default before init. */
const sl_dolphin_sdk_desc* sl_dsdk_desc(void);
/* The microcode sl_dolphin_sdk_set_dsp gave, or NULL. */
const sl_dolphin_sdk_dsp* sl_dsdk_dsp(void);

/* Each library's part of sl_dolphin_sdk_shutdown: stops what its init function started and forgets its objects.
   Called in this order: dsp, ai, ar, gba, exi, si, pad, vi, card, dvd, os_alloc, os. */
void sl_dsdk_os_shutdown(void);
void sl_dsdk_os_alloc_shutdown(void);
void sl_dsdk_dvd_shutdown(void);
void sl_dsdk_card_shutdown(void);
void sl_dsdk_vi_shutdown(void);
void sl_dsdk_pad_shutdown(void);
void sl_dsdk_si_shutdown(void);
void sl_dsdk_exi_shutdown(void);
void sl_dsdk_gba_shutdown(void);
void sl_dsdk_ar_shutdown(void);
void sl_dsdk_ai_shutdown(void);
void sl_dsdk_dsp_shutdown(void);

SL_EXTERN_C_END

#endif
