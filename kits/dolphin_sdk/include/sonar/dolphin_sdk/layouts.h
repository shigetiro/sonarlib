/* The host layouts of the SDK's structures the glue reads or writes (decisions.md D53), in the SDK's field order
   with pointers and callbacks at the host's width. A port checks its decompilation's declarations against them with
   sonar/dolphin_sdk/layout_check.h. Each library's are in its own section. */
#ifndef SONAR_DOLPHIN_SDK_LAYOUTS_H
#define SONAR_DOLPHIN_SDK_LAYOUTS_H

#include <sonar/dolphin_os/os.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* ---- OS ---------------------------------------------------------------------------------------------------- */


/* ---- end OS ------------------------------------------------------------------------------------------------ */



/* ---- DVD and CARD ------------------------------------------------------------------------------------------ */


/* ---- end DVD and CARD -------------------------------------------------------------------------------------- */



/* ---- devices: VI, PAD, SI, EXI, GBA, AR, AI, DSP ----------------------------------------------------------- */


/* ---- end devices ------------------------------------------------------------------------------------------- */



/* ---- matrices ---------------------------------------------------------------------------------------------- */


/* ---- end matrices ------------------------------------------------------------------------------------------ */

SL_EXTERN_C_END

#endif
