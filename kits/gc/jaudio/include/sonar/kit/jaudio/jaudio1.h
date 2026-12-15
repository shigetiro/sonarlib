// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JAudio1's bank (IBNK) and wave set (WSYS) laid out for the host. JAudio1, the DSP-channel engine of jaudio_NES and
   of other GameCube games, reads both files in place as structures of 32-bit offsets, which it turns into pointers
   (Bank_Test, Wave_Test), and console-order integers and floats. This lays a file out again, from its bytes, as the
   host's structures, for a port to put where the console's file was.

   The walk is the engine's: from the head, the structures Bank_Test or Wave_Test reaches, and those each reaches,
   with a pointer of 0 empty and each count the length of the array that follows it. A bank's slots 0x00 to 0x7F
   are instruments, 0x80 to 0xE3 voices and 0xE4 to 0xEF percussion sets; an oscillator's vectors are int16 triples
   up to one whose first value is 0xD (go to the triple the third names), 0xE or 0xF. A wave set's control lists
   are followed in the slot their magic names. The image holds the structures in the order of their console offsets,
   each at a multiple of 16 and once however many pointers name it, and its size is a multiple of 32. A pointer the
   engine relocates holds its target's offset in the image, which the engine's own PTconvert turns into the pointer;
   a pointer it does not relocate keeps the console's value, widened without its sign (a wave id's -1 stays
   0xFFFFFFFF). Integers, floats and vectors are in host order; bytes, file names and fields nothing reads whose
   types are unknown stay the console's bytes. A wave's word at 0x28, which the engine never reads, is converted and
   kept after its declared fields.

   The image's structures are the host's, declared as the engine declares them (bx.h, heapctrl.h), so the host's
   compiler lays them out as it lays out the game's; a port checks that against the game's own. A pointer field
   holds an offset from the image's start, or the console's value where the engine does not relocate it. An array
   of `[1]` holds as many as the count before it.

   The kit keeps no state, so any thread may call it. */
#ifndef SONAR_KIT_JAUDIO_JAUDIO1_H
#define SONAR_KIT_JAUDIO_JAUDIO1_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** A bank's slots (bx.h): instruments, then voices, then percussion sets. */
#define SL_JAUDIO_IBNK_SLOTS 0xF0u
/** A bank's first voice slot; the slots before it hold instruments. */
#define SL_JAUDIO_IBNK_FIRST_VOICE 0x80u
/** A bank's first percussion set slot; the slots from it to the last hold percussion sets. */
#define SL_JAUDIO_IBNK_FIRST_PERC 0xE4u
/** A percussion set's keys, each with its own keymap, pan and release. */
#define SL_JAUDIO_IBNK_PERC_KEYS 128u

/** A JAudio heap (jaheap_), inside a wave archive and a wave id. The engine does not relocate its pointers, so they
    keep the console's values. */
typedef struct sl_jaudio_jaheap {
    uint8_t is_root_heap;         /**< nonzero for a root ("mother") heap */
    uint8_t memory_type;          /**< 0 for ARAM, 1 for main memory */
    uint16_t child_count;         /**< how many heaps it holds */
    uint32_t heap_id;             /**< its id */
    uintptr_t start_address;      /**< where its memory starts */
    uint32_t used_size;           /**< its bytes in use */
    uint32_t size;                /**< its bytes */
    uintptr_t first_child;        /**< the first heap it holds */
    uintptr_t parent;             /**< the heap that holds it */
    uintptr_t next_sibling;       /**< the next heap its parent holds */
    uintptr_t group_owner;        /**< the heap whose group it is in */
    uintptr_t first_grouped_heap; /**< the first heap of its group */
    uintptr_t next_grouped_heap;  /**< the next heap of the group it is in */
} sl_jaudio_jaheap;

/** A bank's slots (Bank_), inside its head. */
typedef struct sl_jaudio_ibnk_bank {
    uint32_t magic;                        /**< 'BANK' */
    uintptr_t slots[SL_JAUDIO_IBNK_SLOTS]; /**< Inst_, Voice_ or Perc_; 0 is empty */
} sl_jaudio_ibnk_bank;

/** A bank's head (Ibnk_), at the start of its file and of its image. */
typedef struct sl_jaudio_ibnk {
    uint32_t magic;           /**< 'IBNK' */
    uint32_t size;            /**< the console file's */
    uint32_t virtual_bank;    /**< _08 */
    int32_t unknown_0c;       /**< _0C */
    uintptr_t unknown_10;     /**< a pointer the engine does not relocate */
    uint8_t unknown_14[0x0C]; /**< the console's bytes */
    sl_jaudio_ibnk_bank bank; /**< its slots */
} sl_jaudio_ibnk;

/** A velocity region (Vmap_), as the code reads it (oneshot.c's testPercMap): the wave its velocities play. */
typedef struct sl_jaudio_ibnk_vmap {
    uint8_t base_velocity; /**< its base velocity */
    uint8_t unknown_01[3]; /**< the console's bytes */
    uint32_t wave;         /**< the wave set's number << 16 | the wave's */
    float volume;          /**< its volume */
    float pitch;           /**< its pitch */
} sl_jaudio_ibnk_vmap;

/** An instrument's key region (InstKeymap_): its velocity regions, from a base key. */
typedef struct sl_jaudio_ibnk_inst_keymap {
    uint8_t base_key;        /**< its base key */
    uint8_t unknown_01[3];   /**< the console's bytes */
    uint32_t velocity_count; /**< how many velocity regions follow */
    uintptr_t velocities[1]; /**< Vmap_ */
} sl_jaudio_ibnk_inst_keymap;

/** A percussion set's key (PercKeymap_): its velocity regions and two random effects. */
typedef struct sl_jaudio_ibnk_perc_keymap {
    float pitch;             /**< its pitch */
    float volume;            /**< its volume */
    uintptr_t rand_08;       /**< Rand_ */
    uintptr_t rand_0c;       /**< Rand_ */
    int32_t velocity_count;  /**< how many velocity regions follow; below 0 fails */
    uintptr_t velocities[1]; /**< Vmap_ */
} sl_jaudio_ibnk_perc_keymap;

/** An instrument's sensor (Sense_). */
typedef struct sl_jaudio_ibnk_sense {
    uint8_t id;         /**< its id */
    uint8_t type;       /**< its type */
    uint8_t threshold;  /**< its threshold */
    uint8_t unknown_03; /**< the console's byte */
    float min;          /**< its lowest value */
    float max;          /**< its highest value */
} sl_jaudio_ibnk_sense;

/** A random effect (Rand_), of an instrument or a percussion key. */
typedef struct sl_jaudio_ibnk_rand {
    uint8_t id;            /**< its id */
    uint8_t unknown_01[3]; /**< the console's bytes */
    float value;           /**< its value */
    float range;           /**< its range */
    uint8_t unknown_0c[4]; /**< the console's bytes */
} sl_jaudio_ibnk_rand;

/** An instrument's oscillator (Osc_): an envelope of an attack and a release vector. */
typedef struct sl_jaudio_ibnk_osc {
    uint8_t mode;             /**< its mode */
    uint8_t unknown_01[3];    /**< the console's bytes */
    float rate;               /**< its rate */
    uintptr_t attack_vector;  /**< int16 triples */
    uintptr_t release_vector; /**< int16 triples */
    float width;              /**< its width */
    float vertex;             /**< its vertex */
} sl_jaudio_ibnk_osc;

/** An instrument (Inst_), in a bank's slots 0x00 to 0x7F. */
typedef struct sl_jaudio_ibnk_inst {
    uint32_t magic;           /**< the console's value, not checked */
    uint32_t flag;            /**< its flags */
    float freq_multiplier;    /**< its frequency multiplier */
    float gain_multiplier;    /**< its gain multiplier */
    uintptr_t oscillators[2]; /**< Osc_ */
    uintptr_t effects[2];     /**< Rand_ */
    uintptr_t sensors[2];     /**< Sense_ */
    int32_t key_region_count; /**< how many key regions follow; below 0 fails */
    uintptr_t key_regions[1]; /**< InstKeymap_ */
} sl_jaudio_ibnk_inst;

/** A percussion set (Perc_), in a bank's slots 0xE4 to 0xEF: a keymap, a pan and a release for each key. */
typedef struct sl_jaudio_ibnk_perc {
    uint32_t magic;                                  /**< 'PER2' */
    uint8_t unknown_04[0x84];                        /**< the console's bytes */
    uintptr_t key_regions[SL_JAUDIO_IBNK_PERC_KEYS]; /**< PercKeymap_; 0 for none */
    int8_t pan[SL_JAUDIO_IBNK_PERC_KEYS];            /**< _288 */
    uint16_t release[SL_JAUDIO_IBNK_PERC_KEYS];      /**< _308 */
} sl_jaudio_ibnk_perc;

/** A wave set's head (Wsys_), at the start of its file and of its image. */
typedef struct sl_jaudio_wsys {
    uint32_t magic;              /**< 'WSYS' */
    uint32_t size;               /**< the console file's */
    int32_t global_id;           /**< the wave set's global id */
    int32_t unknown_0c;          /**< _0C */
    uintptr_t wave_archive_bank; /**< WaveArchiveBank_ */
    uintptr_t ctrl_group;        /**< CtrlGroup_ */
} sl_jaudio_wsys;

/** A wave set's wave archives (WaveArchiveBank_). */
typedef struct sl_jaudio_wsys_archive_bank {
    uint32_t magic;        /**< 'WINF' */
    int32_t count;         /**< how many archives follow; below 0 fails */
    uintptr_t archives[1]; /**< WaveArchive_ */
} sl_jaudio_wsys_archive_bank;

/** A wave archive (WaveArchive_): a file of waves, its heap and its waves. */
typedef struct sl_jaudio_wsys_archive {
    char file_path[0x40];      /**< the archive's file name, the console's bytes */
    sl_jaudio_jaheap heap;     /**< its heap */
    uint32_t file_load_status; /**< its load status */
    int32_t wave_count;        /**< how many waves follow; below 0 fails */
    uintptr_t waves[1];        /**< Wave_ */
} sl_jaudio_wsys_archive;

/** A wave (Wave_): where its samples are in its archive and how they loop. */
typedef struct sl_jaudio_wsys_wave {
    uint8_t unknown_00;          /**< the console's byte */
    uint8_t comp_block_idx;      /**< its encoding: an index into the engine's block tables */
    uint8_t key;                 /**< its base key */
    uint8_t unknown_03;          /**< the console's byte */
    float rate;                  /**< its sample rate, in hertz */
    int32_t src_address;         /**< its samples' offset in the archive's file */
    int32_t length;              /**< its samples' bytes */
    int32_t is_looping;          /**< nonzero when it loops */
    int32_t loop_address;        /**< its loop's address */
    int32_t loop_start_position; /**< its loop's start position */
    int32_t unknown_1c;          /**< _1C */
    int16_t loop_yn1;            /**< the decoder's last sample at the loop's start */
    int16_t loop_yn2;            /**< the decoder's sample before that */
    uintptr_t file_load_status;  /**< a pointer the engine sets */
    uint32_t unknown_28;         /**< after the declared fields */
} sl_jaudio_wsys_wave;

/** A wave set's scenes (CtrlGroup_). */
typedef struct sl_jaudio_wsys_ctrl_group {
    uint32_t magic;      /**< 'WBCT' */
    uint32_t scene;      /**< _04 */
    int32_t count;       /**< how many scenes follow; below 0 fails */
    uintptr_t scenes[1]; /**< SCNE_ */
} sl_jaudio_wsys_ctrl_group;

/** A scene (SCNE_): its three control lists and its ids. */
typedef struct sl_jaudio_wsys_scene {
    uint32_t magic;      /**< 'SCNE' */
    uint32_t unknown_04; /**< _04 */
    uint32_t count;      /**< of ids */
    uintptr_t cdf;       /**< Ctrl_ 'C-DF' */
    uintptr_t cex;       /**< Ctrl_ 'C-EX' */
    uintptr_t cst;       /**< Ctrl_ 'C-ST' */
    int32_t ids[1];      /**< the ids, in host order */
} sl_jaudio_wsys_scene;

/** A scene's control list (Ctrl_): its wave ids. */
typedef struct sl_jaudio_wsys_ctrl {
    uint32_t magic;        /**< 'C-DF', 'C-EX' or 'C-ST', as the scene's slot that names it */
    int32_t count;         /**< how many wave ids follow; below 0 fails */
    uintptr_t wave_ids[1]; /**< WaveID_ */
} sl_jaudio_wsys_ctrl;

/** A wave id (WaveID_): a wave and its heap. */
typedef struct sl_jaudio_wsys_wave_id {
    uint32_t id;           /**< the wave's id */
    sl_jaudio_jaheap heap; /**< its heap */
    uint32_t load_status;  /**< its load status */
    uintptr_t data;        /**< a pointer the engine sets */
} sl_jaudio_wsys_wave_id;

/** A console file to lay out and where its host image goes, for sl_jaudio_ibnk_layout and sl_jaudio_wsys_layout. */
typedef struct sl_jaudio_file_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio_file_desc); /**< in C: SL_SIZE(sl_jaudio_file_desc) */
    const uint8_t* data;                                    /**< the console's file, read during the call only */
    size_t size;                                            /**< its bytes; UINT32_MAX at most */
    /** Where the host image goes; NULL to ask for its size only. */
    uint8_t* image;
    size_t image_capacity; /**< the bytes at image */
    /** Where a failure is said, as text; NULL for none. */
    char* error;
    size_t error_size; /**< the bytes at error, its terminating 0 included; 0 for none */
} sl_jaudio_file_desc;

/** @name Layout */
/** @{ */
/** Lays desc->data out for the host into desc->image, and returns the image's size in *image_size; with no image,
    only the size. sl_jaudio_ibnk_layout takes a bank (IBNK) and sl_jaudio_wsys_layout a wave set (WSYS). The image
    is zeroed before it is written. On failure the image and *image_size are unchanged. When desc->error is given,
    it is set to "" first, and on SL_ERROR_IO it holds `bank ` or `wave set `, then `at 0x<offset>: ` and what was
    found, cut to `error_size - 1` bytes.

    SL_ERROR_INVALID_ARGUMENT for no desc, data or image_size, a size over UINT32_MAX, or an image smaller than the
    host's. SL_ERROR_IO, with desc->error naming the structure, its console offset and what was found, for: a wrong
    magic ('IBNK', 'BANK', 'PER2'; 'WSYS', 'WINF', 'WBCT', 'SCNE', and 'C-DF', 'C-EX' or 'C-ST' in its slot); a voice
    that is not empty, whose contents are unknown; a pointer of 0 the engine follows; a structure past the data's end,
    overlapping another, or reached as two kinds; a vector with no end triple, or a 0xD whose triple is past its
    end; a count below 0; and a structure or the image past 4 GiB on the host. Any thread. */
SL_API sl_result sl_jaudio_ibnk_layout(const sl_jaudio_file_desc* desc, size_t* image_size);
SL_API sl_result sl_jaudio_wsys_layout(const sl_jaudio_file_desc* desc, size_t* image_size);
/** @} */

SL_EXTERN_C_END

#endif
