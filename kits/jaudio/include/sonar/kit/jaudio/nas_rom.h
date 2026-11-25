// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The audio ROM of jaudio_NES's sequenced engine (its N64-style Nas_* functions), laid out for the host. The engine
   reads one ROM (its audiorom.img) through tables compiled into the game: a data table of the ROM's regions
   (sequences, banks, waves), and a table of the entries in each. Sequences and sample data are read as the console's
   bytes, but the engine copies a bank into its cache and turns the bank's offsets into pointers in place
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

   The host's bank structures are declared as the engine declares them (audiostruct.h), so the host's compiler lays
   them out as it lays out the game's; a port checks that against the game's own. A pointer field holds an offset
   from the bank's start.

   The kit keeps no state, so any thread may call it. */
#ifndef SONAR_KIT_JAUDIO_NAS_ROM_H
#define SONAR_KIT_JAUDIO_NAS_ROM_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** The medium a bank's table entry must give (the engine's MEDIUM_CART, audiocommon.h): the ROM. */
#define SL_JAUDIO_NAS_MEDIUM_CART 2u
/** @name Cache types */
/** @{ */
/** A bank's cache type, the engine's CACHE_LOAD_* values (audiocommon.h): permanent, persistent or temporary. A
    persistent or a temporary bank must fit its cache's room (persistent_room, temporary_room); a bank of any other
    cache type is checked against relocated_base only. */
#define SL_JAUDIO_NAS_CACHE_PERMANENT 0u
#define SL_JAUDIO_NAS_CACHE_PERSISTENT 1u
#define SL_JAUDIO_NAS_CACHE_TEMPORARY 2u
/** @} */
/** The most instruments the engine relocates in a bank (Nas_BankOfsToAddr_Inner). */
#define SL_JAUDIO_NAS_MAX_INSTRUMENTS 126u

/** An ADPCM sample's loop (adpcmloop): 0x30 bytes when count is not 0, else 0x10, as on the console. */
typedef struct sl_jaudio_nas_loop {
    uint32_t loop_start;         /**< where the loop starts */
    uint32_t loop_end;           /**< where it ends */
    uint32_t count;              /**< its count; predictor_state is there only when it is not 0 */
    uint32_t sample_end;         /**< where the sample ends */
    int16_t predictor_state[16]; /**< only when count is not 0; else the loop is 0x10 bytes */
} sl_jaudio_nas_loop;

/** An ADPCM sample's codebook (adpcmbook), followed by order * n_predictors * 8 codebook int16s in host order. */
typedef struct sl_jaudio_nas_book {
    int32_t order;        /**< the predictors' order */
    int32_t n_predictors; /**< how many predictors */
} sl_jaudio_nas_book;

/** A sample's wave table (smzwavetable): its encoding, where its data is, and its loop and book. The bit fields hold
    the console word's bits as named, in whatever order the host's compiler puts them. */
typedef struct sl_jaudio_nas_wavetable {
    uint32_t bit31 : 1;        /**< bit 31 */
    uint32_t codec : 3;        /**< bits 30 to 28: the sample's codec */
    uint32_t medium : 2;       /**< bits 27 and 26: where its data is */
    uint32_t bit26 : 1;        /**< bit 25, under the engine's name */
    uint32_t is_relocated : 1; /**< bit 24: set by the engine when it relocates the table; never set here */
    uint32_t size : 24;        /**< bits 23 to 0: the sample's bytes */
    uintptr_t sample;          /**< the console's offset into its wave bank */
    uintptr_t loop;            /**< the sample's loop; 0 when size is 0 */
    uintptr_t book;            /**< the sample's codebook; 0 when size is 0 */
} sl_jaudio_nas_wavetable;

/** A sample and its tuning (wtstr). */
typedef struct sl_jaudio_nas_tuned_sample {
    uintptr_t wavetable; /**< its wave table; 0 where the engine does not relocate it */
    float tuning;        /**< its tuning, in host order */
} sl_jaudio_nas_tuned_sample;

/** An instrument (voicetable): a low, a normal and a high sample by key, and an envelope. */
typedef struct sl_jaudio_nas_instrument {
    uint8_t is_relocated;                                 /**< the console's value */
    uint8_t normal_range_low;                             /**< where the normal sample's keys start; 0: no low sample */
    uint8_t normal_range_high;                            /**< where they end; 0x7F: no high sample */
    uint8_t adsr_decay_idx;                               /**< its ADSR decay index */
    uintptr_t envelope;                                   /**< its envelope, the console's bytes */
    sl_jaudio_nas_tuned_sample low_pitch_tuned_sample;    /**< below normal_range_low */
    sl_jaudio_nas_tuned_sample normal_pitch_tuned_sample; /**< from normal_range_low to normal_range_high */
    sl_jaudio_nas_tuned_sample high_pitch_tuned_sample;   /**< above normal_range_high */
} sl_jaudio_nas_instrument;

/** A drum (perctable): a sample, its pan and its envelope. */
typedef struct sl_jaudio_nas_drum {
    uint8_t adsr_decay_idx;                  /**< its ADSR decay index */
    uint8_t pan;                             /**< its pan */
    uint8_t is_relocated;                    /**< the console's value */
    sl_jaudio_nas_tuned_sample tuned_sample; /**< its sample */
    uintptr_t envelope;                      /**< its envelope, the console's bytes */
} sl_jaudio_nas_drum;

/** A sound effect (percvoicetable): a sample. */
typedef struct sl_jaudio_nas_sound_effect {
    sl_jaudio_nas_tuned_sample tuned_sample; /**< its sample; its wave table 0 when the console's is 0 */
} sl_jaudio_nas_sound_effect;

/** A table entry's fields the layout reads (ArcEntry): its address in its region and size, and for a bank its
    medium, cache type and counts (param1's high and low bytes, and param2). The layout writes addr and size. */
typedef struct sl_jaudio_nas_entry {
    uint32_t addr;          /**< its offset: in the ROM for a data entry, in the bank region for a bank */
    uint32_t size;          /**< its bytes; a bank of 0 is skipped */
    uint8_t medium;         /**< where it is: SL_JAUDIO_NAS_MEDIUM_CART for a bank */
    uint8_t cache_type;     /**< a bank's SL_JAUDIO_NAS_CACHE_* value */
    uint8_t instruments;    /**< a bank's instruments, param1's high byte */
    uint8_t drums;          /**< a bank's drums, param1's low byte */
    uint16_t sound_effects; /**< a bank's sound effects, param2 */
    uint16_t reserved;      /**< not read */
} sl_jaudio_nas_entry;

/** The audio ROM to lay out, its two tables, the caller's build's limits and where the host ROM goes, for
    sl_jaudio_nas_rom_layout. */
typedef struct sl_jaudio_nas_rom_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio_nas_rom_desc); /**< in C: SL_SIZE(sl_jaudio_nas_rom_desc) */
    const uint8_t* rom;                                        /**< the console's audio ROM */
    size_t rom_size;                                           /**< which the data table's regions must end at */
    sl_jaudio_nas_entry* data;                                 /**< the data table, rewritten on success */
    uint32_t data_count;                                       /**< its entries */
    uint32_t bank_region;       /**< the data entry that holds the banks (the engine's BANK_TABLE, 1) */
    sl_jaudio_nas_entry* banks; /**< the bank table, rewritten on success; NULL when bank_count is 0 */
    uint32_t bank_count;        /**< its entries */
    /** The host size no bank may pass, the caller's build's NA_RELOCATED_BASE; 0 refuses every bank. */
    uint32_t relocated_base;
    uint32_t persistent_room; /**< the room a persistent bank has in its cache; 0 for no limit but relocated_base */
    uint32_t temporary_room;  /**< the room a temporary bank has in its cache; 0 for no limit but relocated_base */
    uint32_t max_growth;      /**< the most the banks may grow together, in bytes */
    /** Where the host ROM goes: at least rom_size + max_growth bytes. */
    uint8_t* image;
    size_t image_capacity; /**< the bytes at image */
    /** Where a failure is said, as text; NULL for none. */
    char* error;
    size_t error_size; /**< the bytes at error, its terminating 0 included; 0 for none */
} sl_jaudio_nas_rom_desc;

/** Lays out desc->rom for the host into desc->image, and returns its size, rom_size and what the banks grew, in
    *image_size; only those bytes of the image are written. The regions before and after the banks are the console's
    bytes, those after moved by what the banks grew. The banks are each bank entry of nonzero size, once per console
    address, in their order, each at a multiple of 32 from the region's start and its size rounded up to 32. On
    success each data and bank entry's addr and size are the host image's: a bank's size runs to the next bank's
    start, the bank region's size is the host banks', each region after it moves by what they grew, and a bank entry
    of size 0 is unchanged. On failure the image, the entries and *image_size are unchanged. When desc->error is
    given, it is set to "" first; on SL_ERROR_IO it says what was found, after `bank <n> at 0x<offset>: ` for a
    bank's structure, cut to `error_size - 1` bytes.

    SL_ERROR_INVALID_ARGUMENT for no desc, ROM, data table, image or image_size, no bank table with a bank_count, a
    bank_region past the data table, or an image smaller than rom_size + max_growth.
    SL_ERROR_IO, with desc->error naming the bank, the offset and what was found, for: regions that do not end at
    rom_size, or another region of nonzero size that overlaps the bank region, before or after it; a bank not on
    SL_JAUDIO_NAS_MEDIUM_CART or past its region; more than SL_JAUDIO_NAS_MAX_INSTRUMENTS instruments; a structure
    past its bank, overlapping another, or reached as two kinds; a sample, envelope, loop or book at offset 0, where
    the engine would read the bank's start; a wave table already marked relocated; an envelope with no end; a bank
    past relocated_base or its cache's room; and banks that grow by more than max_growth, or shrink below their
    region's size. Any thread. */
SL_API sl_result sl_jaudio_nas_rom_layout(const sl_jaudio_nas_rom_desc* desc, size_t* image_size);

SL_EXTERN_C_END

#endif
