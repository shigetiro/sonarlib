// SPDX-License-Identifier: GPL-3.0-or-later
/* The audio ROM of jaudio_NES's sequenced engine (its N64-style Nas_* functions), laid out for the host. The engine
   reads one ROM (Animal Crossing's audiorom.img) through tables compiled into the game: a data table of the ROM's
   regions (sequences, banks, waves), and a table of the entries in each. Sequences and sample data are read as the
   console's bytes, but the engine copies a bank into its cache and turns the bank's offsets into pointers in place
   (Nas_BankOfsToAddr_Inner, __WaveTouch), so a host build needs each bank as the host's structures. This lays the ROM
   out again at import, and gives each table entry's new address and size for the port to put in the game's tables.

   A bank is its head (the drum list's offset, the sound effects' offset and one offset per instrument), then the
   structures the engine reaches from it, by the engine's own conditions: the drums (a list of offsets) when the
   list's offset and the count are not 0, each drum not 0; the sound effects when their offset and count are not 0;
   each instrument not 0, with its low sample when its low range is not 0, its normal sample, and its high sample
   when its high range is not 0x7F; each drum's and instrument's envelope; each sample's wave table, and its loop
   and book when its size is not 0. The host bank holds those structures in the order of their console offsets,
   each once however many offsets name it, at a multiple of 16 from the bank's start, with every pointer field the
   offset of its target's host copy. A pointer the engine never relocates is 0, and a wave table's sample offset
   stays an offset into its wave bank. Integers, tunings, loops and books are in host order; envelopes stay the
   console's bytes, as sequences hold envelopes too and the engine reads them in the console's order.

   One thread at a time; the kit keeps no state. */
#ifndef SONAR_KIT_JAUDIO_NAS_ROM_H
#define SONAR_KIT_JAUDIO_NAS_ROM_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/* The engine's values (audiocommon.h): a table entry's medium, and a bank's cache type. */
#define SL_JAUDIO_NAS_MEDIUM_CART 2u
#define SL_JAUDIO_NAS_CACHE_PERMANENT 0u
#define SL_JAUDIO_NAS_CACHE_PERSISTENT 1u
#define SL_JAUDIO_NAS_CACHE_TEMPORARY 2u
/* The most instruments the engine relocates in a bank (Nas_BankOfsToAddr_Inner). */
#define SL_JAUDIO_NAS_MAX_INSTRUMENTS 126u

/* The host's bank structures, declared as the engine declares them (audiostruct.h), so the host's compiler lays
   them out as it lays out the game's; a port checks that against the game's own. A pointer field holds an offset
   from the bank's start. */
typedef struct sl_jaudio_nas_loop { /* adpcmloop */
    uint32_t loop_start;
    uint32_t loop_end;
    uint32_t count;
    uint32_t sample_end;
    int16_t predictor_state[16]; /* only when count is not 0; else the loop is 0x10 bytes */
} sl_jaudio_nas_loop;

typedef struct sl_jaudio_nas_book { /* adpcmbook, followed by order * n_predictors * 8 codebook int16s */
    int32_t order;
    int32_t n_predictors;
} sl_jaudio_nas_book;

typedef struct sl_jaudio_nas_wavetable { /* smzwavetable */
    uint32_t bit31 : 1;
    uint32_t codec : 3;
    uint32_t medium : 2;
    uint32_t bit26 : 1;
    uint32_t is_relocated : 1;
    uint32_t size : 24;
    uintptr_t sample; /* the console's offset into its wave bank */
    uintptr_t loop;
    uintptr_t book;
} sl_jaudio_nas_wavetable;

typedef struct sl_jaudio_nas_tuned_sample { /* wtstr */
    uintptr_t wavetable;
    float tuning;
} sl_jaudio_nas_tuned_sample;

typedef struct sl_jaudio_nas_instrument { /* voicetable */
    uint8_t is_relocated;
    uint8_t normal_range_low;
    uint8_t normal_range_high;
    uint8_t adsr_decay_idx;
    uintptr_t envelope;
    sl_jaudio_nas_tuned_sample low_pitch_tuned_sample;
    sl_jaudio_nas_tuned_sample normal_pitch_tuned_sample;
    sl_jaudio_nas_tuned_sample high_pitch_tuned_sample;
} sl_jaudio_nas_instrument;

typedef struct sl_jaudio_nas_drum { /* perctable */
    uint8_t adsr_decay_idx;
    uint8_t pan;
    uint8_t is_relocated;
    sl_jaudio_nas_tuned_sample tuned_sample;
    uintptr_t envelope;
} sl_jaudio_nas_drum;

typedef struct sl_jaudio_nas_sound_effect { /* percvoicetable */
    sl_jaudio_nas_tuned_sample tuned_sample;
} sl_jaudio_nas_sound_effect;

/* A table entry's fields the layout reads (ArcEntry): its address in its region and size, and for a bank its
   medium, cache type and counts (param1's high and low bytes, and param2). The layout writes addr and size. */
typedef struct sl_jaudio_nas_entry {
    uint32_t addr;
    uint32_t size;
    uint8_t medium;
    uint8_t cache_type;
    uint8_t instruments;
    uint8_t drums;
    uint16_t sound_effects;
    uint16_t reserved;
} sl_jaudio_nas_entry;

typedef struct sl_jaudio_nas_rom_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio_nas_rom_desc); /* in C: SL_SIZE(sl_jaudio_nas_rom_desc) */
    const uint8_t* rom; /* the console's audio ROM */
    size_t rom_size;    /* which the data table's regions must end at */
    sl_jaudio_nas_entry* data;
    uint32_t data_count;
    uint32_t bank_region; /* the data entry that holds the banks (the engine's BANK_TABLE, 1) */
    sl_jaudio_nas_entry* banks;
    uint32_t bank_count;
    /* The caller's build's limits: the host size no bank may pass (its NA_RELOCATED_BASE), the room a persistent
       bank and a temporary bank have in their caches (0 for no limit beyond relocated_base), and the most the
       banks may grow together. */
    uint32_t relocated_base;
    uint32_t persistent_room;
    uint32_t temporary_room;
    uint32_t max_growth;
    /* Where the host ROM goes: at least rom_size + max_growth bytes. */
    uint8_t* image;
    size_t image_capacity;
    /* Where a failure is said, as text; NULL for none. */
    char* error;
    size_t error_size;
} sl_jaudio_nas_rom_desc;

/* Lays out desc->rom for the host into desc->image, and returns its size in *image_size. The regions before and
   after the banks are the console's bytes, those after moved by what the banks grew. The banks are each bank entry
   of nonzero size, once per console address, in their order, each at a multiple of 32 from the region's start and
   its size rounded up to 32. On success each data and bank entry's addr and size are the host image's: a bank's
   size runs to the next bank's start, and an entry of size 0 keeps its addr. On failure the entries and *image_size
   are unchanged.

   SL_ERROR_INVALID_ARGUMENT for no desc, ROM, tables or image, or an image smaller than rom_size + max_growth.
   SL_ERROR_IO, with desc->error naming the bank, the offset and what was found, for: regions that do not end at
   rom_size, or a region after the banks that overlaps them; a bank not on SL_JAUDIO_NAS_MEDIUM_CART or past its
   region; more than SL_JAUDIO_NAS_MAX_INSTRUMENTS instruments; a structure past its bank, overlapping another, or
   reached as two kinds; a sample, envelope, loop or book at offset 0, where the engine would read the bank's start;
   a wave table already marked relocated; an envelope with no end; a bank past relocated_base or its cache's room;
   and banks that grow by more than max_growth. */
SL_API sl_result sl_jaudio_nas_rom_layout(const sl_jaudio_nas_rom_desc* desc, size_t* image_size);

SL_EXTERN_C_END

#endif
