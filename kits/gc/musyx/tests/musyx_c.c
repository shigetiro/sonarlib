// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's headers must be valid C, and layout_check.h's SYNTH group must check, in a C unit, the
   runtime's records as MusyX 2.0's musyx_internal.h declares them with uaddr a uintptr_t. */
#include <sonar/kit/musyx/layouts.h>
#include <sonar/kit/musyx/musyx.h>

#include <stdint.h>

typedef uintptr_t uaddr;

typedef struct SynthInfo {
    uint32_t mixFrq;
    uint32_t numSamples;
    struct {
        uint32_t frq;
        uint8_t stereo;
        uint8_t bits;
        int8_t deviceName[256];
        int8_t versionText[256];
    } pbInfo;
    uint8_t voiceNum;
    uint8_t maxMusic;
    uint8_t maxSFX;
    uint8_t studioNum;
} SynthInfo;

typedef struct SynthSampleHeader {
    uint32_t info;
    uint32_t length;
    uint32_t loopOffset;
    uint32_t loopLength;
} SynthSampleHeader;

typedef struct SynthSDirData {
    uint16_t id;
    uint16_t ref_cnt;
    uint32_t offset;
    uaddr addr;
    SynthSampleHeader header;
    uint32_t extraData;
} SynthSDirData;

#define SL_MUSYX_CHECK_NO_INTERFACE
#define SL_MUSYX_CHECK_NO_LAYER
#include <sonar/kit/musyx/layout_check.h>

int sl_test_musyx_c(void);

int sl_test_musyx_c(void) {
    /* A base off the ARAM's 32-byte alignment. */
    sl_musyx_desc desc = {SL_SIZE(sl_musyx_desc), .aram_size = 1u << 20, .aram_base = 0x4010};
    sl_musyx_stats stats = {SL_SIZE(sl_musyx_stats)};
    sl_musyx_sample_header header = {0};
    /* An sdir of no entries but its end, and a project of no groups but the chain's end. */
    const uint8_t sdir[2] = {0xFF, 0xFF};
    const uint8_t project[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    sl_musyx_group unset = {0};
    sl_musyx_group* group = &unset;
    if (sl_musyx_init(&desc) != SL_ERROR_INVALID_ARGUMENT)
        return 1;
    if (sl_musyx_get_stats(&stats) != SL_OK || stats.frames != 0)
        return 2;
    if (sl_musyx_get_stats(NULL) != SL_ERROR_INVALID_ARGUMENT)
        return 3;
    if (sl_musyx_group_to_host(NULL, 0, 0, NULL, sdir, sizeof sdir, NULL, 0, &group) != SL_ERROR_INVALID_ARGUMENT ||
        group != NULL)
        return 5;
    group = &unset;
    if (sl_musyx_group_to_host(project, sizeof project, 0, NULL, sdir, sizeof sdir, NULL, 0, &group) !=
            SL_ERROR_NOT_FOUND ||
        group != NULL)
        return 6;
    sl_musyx_group_release(NULL);
    _Static_assert(sizeof(sl_musyx_sdir_entry) == (sizeof(void*) == 8 ? 0x28u : 0x20u), "sl_musyx_sdir_entry size");
    header.length = (2u << 24) | 16u;
    return header.length >> 24 == 2 ? 0 : 4;
}
