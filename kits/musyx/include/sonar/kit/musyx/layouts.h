// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The host layouts of the records MusyX's hardware layer shares with the rest of MusyX, in MusyX's field order with
   pointers and callbacks at the host's width: what the rest of MusyX passes to the layer's functions, what the
   layer passes back to it, and the globals each side reads of the other. A port checks its MusyX's declarations
   against them with sonar/kit/musyx/layout_check.h, which compares each record's size and the offset and size of
   each field. MusyX's own names for them are in each record's comment. The layer's own records, the DSP's parameter
   blocks and its voices and studios, are the kit's and no one else's. */
#ifndef SONAR_KIT_MUSYX_LAYOUTS_H
#define SONAR_KIT_MUSYX_LAYOUTS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** SND_STUDIO_TYPE: a studio's mix. */
typedef enum sl_musyx_studio_type {
    SL_MUSYX_STUDIO_TYPE_STD = 0,       /**< SND_STUDIO_TYPE_STD: left, right and surround */
    SL_MUSYX_STUDIO_TYPE_DPL2 = 1,      /**< SND_STUDIO_TYPE_DPL2: Dolby Pro Logic II, its rears on aux B */
    SL_MUSYX_STUDIO_TYPE_RESERVED1 = 2, /**< SND_STUDIO_TYPE_RESERVED1 */
    SL_MUSYX_STUDIO_TYPE_RESERVED2 = 3  /**< SND_STUDIO_TYPE_RESERVED2 */
} sl_musyx_studio_type;

/** DSPADPCMblock: a DSP-ADPCM sample's decoder context at one of its frames. */
typedef struct sl_musyx_adpcm_block {
    int16_t y0;       /**< Y0: the older of the two last samples */
    int16_t y1;       /**< Y1: the last sample */
    uint8_t ps;       /**< PS: the frame's predictor and scale */
    uint8_t reserved; /**< reserved */
} sl_musyx_adpcm_block;

/** DSPADPCMplusInfo: SNDADPCMinfo followed by a context per block of the sample, for a sample of compression type 1,
    which a voice may start partway into. The array runs past its one declared entry. */
typedef struct sl_musyx_adpcm_plus_info {
    uint16_t num_coef;           /**< numCoef */
    uint8_t initial_ps;          /**< initialPS: the predictor and scale at the start */
    uint8_t loop_ps;             /**< loopPS: the predictor and scale at the loop */
    int16_t loop_y0;             /**< loopY0: the older history sample at the loop */
    int16_t loop_y1;             /**< loopY1: the history sample at the loop */
    int16_t coef_tab[8][2];      /**< coefTab: the coefficient pairs */
    sl_musyx_adpcm_block blk[1]; /**< blk: the context at each block of 14 samples */
} sl_musyx_adpcm_plus_info;

/** SNDADPCMinfo: a DSP-ADPCM sample's coefficients and the decoder's context at its start and its loop. */
typedef struct sl_musyx_adpcm_info {
    uint16_t num_coef;      /**< numCoef */
    uint8_t initial_ps;     /**< initialPS: the predictor and scale at the start */
    uint8_t loop_ps;        /**< loopPS: the predictor and scale at the loop */
    int16_t loop_y0;        /**< loopY0: the older history sample at the loop */
    int16_t loop_y1;        /**< loopY1: the history sample at the loop */
    int16_t coef_tab[8][2]; /**< coefTab: the coefficient pairs */
} sl_musyx_adpcm_info;

/** ADSR_VARS: a voice's envelope as the rest of MusyX's envelope functions (adsrSetup, adsrHandle, adsrRelease,
    adsrStartRelease) run it; the layer keeps one in each voice and passes it to them. */
typedef struct sl_musyx_adsr_vars {
    uint8_t mode;           /**< mode: 0 linear, 1 DLS */
    uint8_t state;          /**< state */
    uint32_t cnt;           /**< cnt */
    int32_t current_volume; /**< currentVolume */
    int32_t current_index;  /**< currentIndex */
    int32_t current_delta;  /**< currentDelta */
    /** data */
    union sl_musyx_adsr_vars_data {
        /** _dls */
        struct sl_musyx_adsr_vars_dls {
            uint32_t a_time;  /**< aTime */
            uint32_t d_time;  /**< dTime */
            uint16_t s_level; /**< sLevel */
            uint32_t r_time;  /**< rTime */
            uint16_t cut_off; /**< cutOff */
            uint8_t a_mode;   /**< aMode */
        } dls;                /**< the DLS envelope's times */
        /** _linear */
        struct sl_musyx_adsr_vars_linear {
            uint32_t a_time;  /**< aTime */
            uint32_t d_time;  /**< dTime */
            uint16_t s_level; /**< sLevel */
            uint32_t r_time;  /**< rTime */
        } linear;             /**< the linear envelope's times */
    } data;                   /**< data: by the envelope's mode */
} sl_musyx_adsr_vars;

/** ADSR_INFO: an envelope as hwSetADSR takes it. */
typedef struct sl_musyx_adsr_info {
    /** ai_data */
    union sl_musyx_adsr_info_data {
        /** dls */
        struct sl_musyx_adsr_info_dls {
            int32_t atime;   /**< atime */
            int32_t dtime;   /**< dtime */
            uint16_t slevel; /**< slevel */
            uint16_t rtime;  /**< rtime */
        } dls;               /**< dls: the DLS envelope */
        /** linear */
        struct sl_musyx_adsr_info_linear {
            uint16_t atime;  /**< atime */
            uint16_t dtime;  /**< dtime */
            uint16_t slevel; /**< slevel */
            uint16_t rtime;  /**< rtime */
        } linear;            /**< linear: the linear envelope */
    } data;                  /**< ai_data: by the envelope's mode */
} sl_musyx_adsr_info;

/** SAMPLE_INFO: a sample as hwInitSamplePlayback takes it. `addr` holds the sample's ARAM address, as
    hwSaveSample gave it, not a host pointer. */
typedef struct sl_musyx_sample_info {
    uint32_t info;        /**< info */
    uint32_t addr;        /**< addr: the sample's ARAM address */
    void* extra_data;     /**< extraData: its SNDADPCMinfo, or DSPADPCMplusInfo for compression type 1 */
    uint32_t offset;      /**< offset: the sample to start at */
    uint32_t length;      /**< length: in samples */
    uint32_t loop;        /**< loop: the loop's first sample */
    uint32_t loop_length; /**< loopLength: 0 for no loop */
    /** compType: 0 DSP-ADPCM, 1 DSP-ADPCM with a context per block, 2 PCM16, 3 PCM8, 4 a stream, 5 a virtual
        sample */
    uint8_t comp_type;
} sl_musyx_sample_info;

/** SND_AUX_INFO: what an aux callback gets. */
typedef struct sl_musyx_aux_info {
    /** SND_AUX_DATA */
    union sl_musyx_aux_data {
        /** SND_AUX_BUFFERUPDATE: one frame of the bus, 160 samples of each channel in the DSP's 32-bit units */
        struct sl_musyx_aux_buffer_update {
            int32_t* left;     /**< left */
            int32_t* right;    /**< right */
            int32_t* surround; /**< surround */
        } buffer_update;       /**< bufferUpdate: reason 0 */
        /** SND_AUX_PARAMETERUPDATE */
        struct sl_musyx_aux_parameter_update {
            uint16_t para[4]; /**< para */
        } parameter_update;   /**< parameterUpdate */
    } data;                   /**< data: by the callback's reason */
} sl_musyx_aux_info;

/** SND_AUX_CALLBACK: an aux bus's effect. The layer calls it with reason 0, a buffer update, each frame. */
typedef void (*sl_musyx_aux_fn)(uint8_t reason, sl_musyx_aux_info* info, void* user);

/** SND_STUDIO_INPUT: a studio mixed into another, as hwAddInput takes it. */
typedef struct sl_musyx_studio_input {
    uint8_t vol;        /**< vol */
    uint8_t vol_a;      /**< volA */
    uint8_t vol_b;      /**< volB */
    uint8_t src_studio; /**< srcStudio */
} sl_musyx_studio_input;

/** SND_HOOKS: the game's allocator, as sndSetHooks takes it and the rest of MusyX's salMalloc reads it back from
    salHooks. */
typedef struct sl_musyx_hooks {
    void* (*malloc)(uint32_t size); /**< malloc */
    void (*free)(void* addr);       /**< free */
} sl_musyx_hooks;

/** SynthInfo: the synthesizer's settings, of which the layer reads mixFrq and sets numSamples. */
typedef struct sl_musyx_synth_info {
    uint32_t mix_frq;     /**< mixFrq */
    uint32_t num_samples; /**< numSamples */
    /** pbInfo */
    struct sl_musyx_synth_pb_info {
        uint32_t frq;             /**< frq */
        uint8_t stereo;           /**< stereo */
        uint8_t bits;             /**< bits */
        int8_t device_name[256];  /**< deviceName */
        int8_t version_text[256]; /**< versionText */
    } pb_info;                    /**< pbInfo: the playback device */
    uint8_t voice_num;            /**< voiceNum */
    uint8_t max_music;            /**< maxMusic */
    uint8_t max_sfx;              /**< maxSFX */
    uint8_t studio_num;           /**< studioNum */
} sl_musyx_synth_info;

/** SynthSampleHeader: a sample's header, as hwSaveSample and hwRemoveSample take it. */
typedef struct sl_musyx_sample_header {
    uint32_t info;        /**< info */
    uint32_t length;      /**< length: the compression type in the top 8 bits, the samples in the low 24 */
    uint32_t loop_offset; /**< loopOffset */
    uint32_t loop_length; /**< loopLength */
} sl_musyx_sample_header;

/** SynthSDirData: a sample's entry in a sample directory, as the rest of MusyX reads it on the host and as
    sl_musyx_group_to_host lays it out: 0x28 bytes with 64-bit pointers, the console's 0x20 with 32-bit ones. */
typedef struct sl_musyx_sdir_entry {
    uint16_t id;                   /**< id */
    uint16_t ref_cnt;              /**< ref_cnt: 0xFFFF when another directory pushed first holds the sample */
    uint32_t offset;               /**< offset: the sample's bytes from the group's samples */
    uintptr_t addr;                /**< addr: uaddr, the sample's address in ARAM once hwSaveSample has saved it */
    sl_musyx_sample_header header; /**< header */
    uint32_t extra_data;           /**< extraData: its ADPCM information's offset from the directory's start, or 0 */
} sl_musyx_sdir_entry;

/** SND_MESSAGE_CALLBACK: how the layer tells the synthesizer about a voice: `mesg` 0 when its envelope or sample has
    ended, 1 when the DSP's budget dropped it or a virtual sample had no loop buffer, 2 to ask a virtual sample's ID,
    which the callback returns, and 3 when a virtual sample's voice is broken off; `data` is the voice's callback
    value from hwInitSamplePlayback. */
typedef uint32_t (*sl_musyx_message_fn)(uint32_t mesg, uint32_t data);

/** ARAMTransferCallback: called with `user` when an ARAM transfer is done. */
typedef void (*sl_musyx_transfer_fn)(uint32_t user);

SL_EXTERN_C_END

#endif
