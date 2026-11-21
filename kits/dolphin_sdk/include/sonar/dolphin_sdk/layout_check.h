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


/* ---- end OS ------------------------------------------------------------------------------------------------ */



/* ---- DVD and CARD ------------------------------------------------------------------------------------------ */


/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */



/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */


/* ---- end devices ------------------------------------------------------------------------------------------- */

#endif
