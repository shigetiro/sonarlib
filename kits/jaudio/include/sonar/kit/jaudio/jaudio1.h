// SPDX-License-Identifier: GPL-3.0-or-later
/* JAudio1's bank (IBNK) and wave set (WSYS) laid out for the host. JAudio1, the DSP-channel engine of Animal Crossing's
   jaudio_NES and of other GameCube games, reads both files in place as structures of 32-bit offsets, which it turns
   into pointers (Bank_Test, Wave_Test), and console-order integers and floats. This lays a file out again, from its
   bytes, as the host's structures, for a port to put where the console's file was.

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

   One thread at a time; the kit keeps no state. */
#ifndef SONAR_KIT_JAUDIO_JAUDIO1_H
#define SONAR_KIT_JAUDIO_JAUDIO1_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/* A bank's slots (bx.h): instruments, then voices, then percussion sets. */
#define SL_JAUDIO_IBNK_SLOTS 0xF0u
#define SL_JAUDIO_IBNK_FIRST_VOICE 0x80u
#define SL_JAUDIO_IBNK_FIRST_PERC 0xE4u
#define SL_JAUDIO_IBNK_PERC_KEYS 128u

/* The host's structures, declared as the engine declares them (bx.h, heapctrl.h), so the host's compiler lays them
   out as it lays out the game's; a port checks that against the game's own. A pointer field holds an offset from
   the image's start, or the console's value where the engine does not relocate it. An array of [1] holds as many
   as the count before it. */
typedef struct sl_jaudio_jaheap { /* jaheap_ */
    uint8_t is_root_heap;
    uint8_t memory_type;
    uint16_t child_count;
    uint32_t heap_id;
    uintptr_t start_address;
    uint32_t used_size;
    uint32_t size;
    uintptr_t first_child;
    uintptr_t parent;
    uintptr_t next_sibling;
    uintptr_t group_owner;
    uintptr_t first_grouped_heap;
    uintptr_t next_grouped_heap;
} sl_jaudio_jaheap;

typedef struct sl_jaudio_ibnk_bank {       /* Bank_ */
    uint32_t magic;                        /* 'BANK' */
    uintptr_t slots[SL_JAUDIO_IBNK_SLOTS]; /* Inst_, Voice_ or Perc_ */
} sl_jaudio_ibnk_bank;

typedef struct sl_jaudio_ibnk { /* Ibnk_ */
    uint32_t magic;             /* 'IBNK' */
    uint32_t size;              /* the console file's */
    uint32_t virtual_bank;      /* _08 */
    int32_t unknown_0c;         /* _0C */
    uintptr_t unknown_10;       /* a pointer the engine does not relocate */
    uint8_t unknown_14[0x0C];   /* the console's bytes */
    sl_jaudio_ibnk_bank bank;
} sl_jaudio_ibnk;

typedef struct sl_jaudio_ibnk_vmap { /* Vmap_, as the code reads it (oneshot.c's testPercMap) */
    uint8_t base_velocity;
    uint8_t unknown_01[3]; /* the console's bytes */
    uint32_t wave;         /* the wave set's number << 16 | the wave's */
    float volume;
    float pitch;
} sl_jaudio_ibnk_vmap;

typedef struct sl_jaudio_ibnk_inst_keymap { /* InstKeymap_ */
    uint8_t base_key;
    uint8_t unknown_01[3];
    uint32_t velocity_count;
    uintptr_t velocities[1]; /* Vmap_ */
} sl_jaudio_ibnk_inst_keymap;

typedef struct sl_jaudio_ibnk_perc_keymap { /* PercKeymap_ */
    float pitch;
    float volume;
    uintptr_t rand_08; /* Rand_ */
    uintptr_t rand_0c; /* Rand_ */
    int32_t velocity_count;
    uintptr_t velocities[1]; /* Vmap_ */
} sl_jaudio_ibnk_perc_keymap;

typedef struct sl_jaudio_ibnk_sense { /* Sense_ */
    uint8_t id;
    uint8_t type;
    uint8_t threshold;
    uint8_t unknown_03;
    float min;
    float max;
} sl_jaudio_ibnk_sense;

typedef struct sl_jaudio_ibnk_rand { /* Rand_ */
    uint8_t id;
    uint8_t unknown_01[3];
    float value;
    float range;
    uint8_t unknown_0c[4];
} sl_jaudio_ibnk_rand;

typedef struct sl_jaudio_ibnk_osc { /* Osc_ */
    uint8_t mode;
    uint8_t unknown_01[3];
    float rate;
    uintptr_t attack_vector;  /* int16 triples */
    uintptr_t release_vector; /* int16 triples */
    float width;
    float vertex;
} sl_jaudio_ibnk_osc;

typedef struct sl_jaudio_ibnk_inst { /* Inst_ */
    uint32_t magic;
    uint32_t flag;
    float freq_multiplier;
    float gain_multiplier;
    uintptr_t oscillators[2]; /* Osc_ */
    uintptr_t effects[2];     /* Rand_ */
    uintptr_t sensors[2];     /* Sense_ */
    int32_t key_region_count;
    uintptr_t key_regions[1]; /* InstKeymap_ */
} sl_jaudio_ibnk_inst;

typedef struct sl_jaudio_ibnk_perc {                 /* Perc_ */
    uint32_t magic;                                  /* 'PER2' */
    uint8_t unknown_04[0x84];                        /* the console's bytes */
    uintptr_t key_regions[SL_JAUDIO_IBNK_PERC_KEYS]; /* PercKeymap_ */
    int8_t pan[SL_JAUDIO_IBNK_PERC_KEYS];            /* _288 */
    uint16_t release[SL_JAUDIO_IBNK_PERC_KEYS];      /* _308 */
} sl_jaudio_ibnk_perc;

typedef struct sl_jaudio_wsys { /* Wsys_ */
    uint32_t magic;             /* 'WSYS' */
    uint32_t size;              /* the console file's */
    int32_t global_id;
    int32_t unknown_0c;
    uintptr_t wave_archive_bank; /* WaveArchiveBank_ */
    uintptr_t ctrl_group;        /* CtrlGroup_ */
} sl_jaudio_wsys;

typedef struct sl_jaudio_wsys_archive_bank { /* WaveArchiveBank_ */
    uint32_t magic;                          /* 'WINF' */
    int32_t count;
    uintptr_t archives[1]; /* WaveArchive_ */
} sl_jaudio_wsys_archive_bank;

typedef struct sl_jaudio_wsys_archive { /* WaveArchive_ */
    char file_path[0x40];
    sl_jaudio_jaheap heap;
    uint32_t file_load_status;
    int32_t wave_count;
    uintptr_t waves[1]; /* Wave_ */
} sl_jaudio_wsys_archive;

typedef struct sl_jaudio_wsys_wave { /* Wave_ */
    uint8_t unknown_00;
    uint8_t comp_block_idx;
    uint8_t key;
    uint8_t unknown_03;
    float rate;
    int32_t src_address;
    int32_t length;
    int32_t is_looping;
    int32_t loop_address;
    int32_t loop_start_position;
    int32_t unknown_1c;
    int16_t loop_yn1;
    int16_t loop_yn2;
    uintptr_t file_load_status; /* a pointer the engine sets */
    uint32_t unknown_28;        /* after the declared fields */
} sl_jaudio_wsys_wave;

typedef struct sl_jaudio_wsys_ctrl_group { /* CtrlGroup_ */
    uint32_t magic;                        /* 'WBCT' */
    uint32_t scene;                        /* _04 */
    int32_t count;
    uintptr_t scenes[1]; /* SCNE_ */
} sl_jaudio_wsys_ctrl_group;

typedef struct sl_jaudio_wsys_scene { /* SCNE_ */
    uint32_t magic;                   /* 'SCNE' */
    uint32_t unknown_04;
    uint32_t count; /* of ids */
    uintptr_t cdf;  /* Ctrl_ 'C-DF' */
    uintptr_t cex;  /* Ctrl_ 'C-EX' */
    uintptr_t cst;  /* Ctrl_ 'C-ST' */
    int32_t ids[1];
} sl_jaudio_wsys_scene;

typedef struct sl_jaudio_wsys_ctrl { /* Ctrl_ */
    uint32_t magic;
    int32_t count;
    uintptr_t wave_ids[1]; /* WaveID_ */
} sl_jaudio_wsys_ctrl;

typedef struct sl_jaudio_wsys_wave_id { /* WaveID_ */
    uint32_t id;
    sl_jaudio_jaheap heap;
    uint32_t load_status;
    uintptr_t data; /* a pointer the engine sets */
} sl_jaudio_wsys_wave_id;

typedef struct sl_jaudio_file_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio_file_desc); /* in C: SL_SIZE(sl_jaudio_file_desc) */
    const uint8_t* data; /* the console's file */
    size_t size;
    /* Where the host image goes; NULL to ask for its size only. */
    uint8_t* image;
    size_t image_capacity;
    /* Where a failure is said, as text; NULL for none. */
    char* error;
    size_t error_size;
} sl_jaudio_file_desc;

/* Lays desc->data out for the host into desc->image, and returns the image's size in *image_size; with no image,
   only the size. On failure the image and *image_size are unchanged.

   SL_ERROR_INVALID_ARGUMENT for no desc, data or image_size, or an image smaller than the host's.
   SL_ERROR_IO, with desc->error naming the structure, its console offset and what was found, for: a wrong magic
   ('IBNK', 'BANK', 'PER2'; 'WSYS', 'WINF', 'WBCT', 'SCNE', and 'C-DF', 'C-EX' or 'C-ST' in its slot); a voice that
   is not empty, whose contents are unknown; a pointer of 0 the engine follows; a structure past the data's end,
   overlapping another, or reached as two kinds; a vector with no end triple, or a 0xD whose triple is past its
   end; and a count below 0. */
SL_API sl_result sl_jaudio_ibnk_layout(const sl_jaudio_file_desc* desc, size_t* image_size);
SL_API sl_result sl_jaudio_wsys_layout(const sl_jaudio_file_desc* desc, size_t* image_size);

SL_EXTERN_C_END

#endif
