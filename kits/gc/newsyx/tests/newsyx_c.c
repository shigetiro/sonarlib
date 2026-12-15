// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: newsyx public headers must be valid C, and layout_check.h must validate MusyX ABI structs in C. */
#include <sonar/kit/newsyx/layouts.h>
#include <sonar/kit/newsyx/newsyx.h>

#include <stdint.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;
typedef float f32;

typedef struct SND_FVECTOR {
    f32 x;
    f32 y;
    f32 z;
} SND_FVECTOR;

typedef struct SND_FMATRIX {
    f32 m[3][3];
    f32 t[3];
} SND_FMATRIX;

typedef struct SND_AUX_INFO {
    union {
        struct {
            s32* left;
            s32* right;
            s32* surround;
        } bufferUpdate;
        struct {
            u16 para[4];
        } parameterUpdate;
    } data;
} SND_AUX_INFO;

typedef struct SND_STUDIO_INPUT {
    u8 vol;
    u8 volA;
    u8 volB;
    u8 srcStudio;
} SND_STUDIO_INPUT;

typedef struct SND_PARAMETER {
    u8 ctrl;
    union {
        u8 value7;
        u16 value14;
    } paraData;
} SND_PARAMETER;

typedef struct SND_PARAMETER_INFO {
    u8 numPara;
    SND_PARAMETER* paraArray;
} SND_PARAMETER_INFO;

typedef struct SND_ADPCMSTREAM_INFO {
    s16 coefTab[8][2];
} SND_ADPCMSTREAM_INFO;

typedef struct SND_HOOKS {
    void* (*malloc)(u32 len);
    void (*free)(void* addr);
} SND_HOOKS;

typedef struct SND_AUX_CHORUS_SRC_INFO {
    s32* dest;
    s32* smpBase;
    s32* old;
    u32 posLo;
    u32 posHi;
    u32 pitchLo;
    u32 pitchHi;
    u32 trigger;
    u32 target;
} SND_AUX_CHORUS_SRC_INFO;

typedef struct SND_AUX_CHORUS_WORK {
    s32* lastLeft[3];
    s32* lastRight[3];
    s32* lastSur[3];
    u8 currentLast;
    s32 oldLeft[4];
    s32 oldRight[4];
    s32 oldSur[4];
    u32 currentPosLo;
    u32 currentPosHi;
    s32 pitchOffset;
    u32 pitchOffsetPeriodCount;
    u32 pitchOffsetPeriod;
    SND_AUX_CHORUS_SRC_INFO src;
} SND_AUX_CHORUS_WORK;

typedef struct SND_AUX_CHORUS {
    SND_AUX_CHORUS_WORK work;
    u32 baseDelay;
    u32 variation;
    u32 period;
} SND_AUX_CHORUS;

typedef struct _SND_REVHI_DELAYLINE {
    s32 inPoint;
    s32 outPoint;
    s32 length;
    f32* inputs;
    f32 lastOutput;
} _SND_REVHI_DELAYLINE;

typedef struct _SND_REVHI_WORK {
    _SND_REVHI_DELAYLINE AP[9];
    _SND_REVHI_DELAYLINE C[9];
    f32 allPassCoeff;
    f32 combCoef[9];
    f32 lpLastout[3];
    f32 level;
    f32 damping;
    s32 preDelayTime;
    f32 crosstalk;
    f32* preDelayLine[3];
    f32* preDelayPtr[3];
} _SND_REVHI_WORK;

typedef struct SND_AUX_REVERBHI {
    _SND_REVHI_WORK rv;
    u8 tempDisableFX;
    f32 coloration;
    f32 mix;
    f32 time;
    f32 damping;
    f32 preDelay;
    f32 crosstalk;
} SND_AUX_REVERBHI;

#include <sonar/kit/newsyx/layout_check.h>

int sl_test_newsyx_c(void);

int sl_test_newsyx_c(void) {
    sl_newsyx_desc bad_flags = {SL_SIZE(sl_newsyx_desc), .flags = 0x8000u};
    sl_newsyx_desc bad_voices = {SL_SIZE(sl_newsyx_desc), .max_voices = 65u};
    sl_newsyx_desc bad_studios = {SL_SIZE(sl_newsyx_desc), .max_studios = 9u};
    sl_newsyx_stats stats = {SL_SIZE(sl_newsyx_stats)};

    if (sl_newsyx_init(&bad_flags) != SL_ERROR_INVALID_ARGUMENT)
        return 1;
    if (sl_newsyx_init(&bad_voices) != SL_ERROR_INVALID_ARGUMENT)
        return 2;
    if (sl_newsyx_init(&bad_studios) != SL_ERROR_INVALID_ARGUMENT)
        return 3;
    if (sl_newsyx_get_stats(&stats) != SL_OK || stats.frames != 0 || stats.active_voices != 0)
        return 4;
    if (sl_newsyx_get_stats(NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 5;
    sl_newsyx_shutdown();
    return 0;
}
