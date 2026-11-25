// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   GameCube memory card formats: the card's directory entries, the GCI files that carry one card file, and whole card
   images, so saves move between sonarlib's save store, Dolphin and the save tools that reach a console.

   A card is a run of 8 KB blocks. The first five are the system area:

   - block 0, the header: a 32-byte serial area (the serial proper, the format time, and the console's SRAM bias,
     language and video settings at format time), the device ID, the size in megabits and the character encoding,
     with a checksum of its first 0x1FC bytes at 0x1FC;
   - blocks 1 and 2, the directory and its backup: 127 entries of 64 bytes, then an update counter and a checksum;
   - blocks 3 and 4, the block table and its backup: a checksum, an update counter, the free block count, the last
     block allocated, then one 16-bit link per data block (0 free, 0xFFFF a file's last block, else the next).

   A card writes a changed directory or table over the older copy, with the counter one past the newer one's, so
   the copy whose checksum holds and whose counter is newer is the current one. Every number is big-endian.

   A GCI file is one card file: its 64-byte directory entry, then its blocks in order. Dolphin keeps a card as a
   folder of them, named "<maker>-<game>-<file name>.gci". GCS and SAV files, which older save tools and Dolphin's
   card manager write, carry the same entry and blocks after a header of their own.

   sl_card_image_open() allocates the opened image through sl_mem; nothing else allocates. Card images are worked
   on in the caller's memory; the largest card is 16 MB. No function keeps state of its own: calls on different
   images may run on any threads at once, as may calls that only read the same one. */
#ifndef SONAR_FMT_CARD_CARD_H
#define SONAR_FMT_CARD_CARD_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

#define SL_CARD_BLOCK_SIZE 8192u         /**< bytes in a card block */
#define SL_CARD_SYSTEM_BLOCKS 5u         /**< the system area's blocks: the header, two directories, two tables */
#define SL_CARD_MAX_FILES 127u           /**< directory slots, 0 to 126 */
#define SL_CARD_DIR_ENTRY_SIZE 64u       /**< a directory entry's stored bytes */
#define SL_CARD_NAME_MAX_LEN 32u         /**< a file name's bytes, without a NUL when it uses all 32 */
#define SL_CARD_ADDRESS_NONE 0xFFFFFFFFu /**< an icon or comment address the file does not use */
#define SL_CARD_MBIT_BYTES 0x20000u      /**< bytes per megabit of card size */
#define SL_CARD_MAX_MBITS 128u           /**< the largest card, 16 MB and 2043 data blocks */
#define SL_CARD_ICON_MAX 8u              /**< the most icons a file has, the frames of its animation */

/** @name Permission bits of a directory entry, as the card library names them. */
/** @{ */
#define SL_CARD_PERM_PUBLIC 0x04u  /**< other games may read it */
#define SL_CARD_PERM_NO_COPY 0x08u /**< the console's card manager will not copy it */
#define SL_CARD_PERM_NO_MOVE 0x10u /**< nor move it */
#define SL_CARD_PERM_GLOBAL 0x20u  /**< every game may write it when its codes are zero bytes, as the SDK checks */
#define SL_CARD_PERM_COMPANY 0x40u /**< its maker's games may write it when its game code is zero bytes (SDK) */
/** @} */

/** @name Banner and icon pixel formats: two bits each, in banner_format and icon_formats */
/** @{ */
#define SL_CARD_GRAPHIC_NONE 0u   /**< no picture: the file has no banner, or no icon n */
#define SL_CARD_GRAPHIC_C8 1u     /**< 8-bit indices into a 256-entry RGB5A3 palette */
#define SL_CARD_GRAPHIC_RGB5A3 2u /**< 16-bit pixels */
/** @} */
#define SL_CARD_ANIM_BOUNCE 0x04u /**< banner_format: the icons play forward then back, not in a loop */

/** The result of a card format call: SL_CARD_OK, or the error each function's comment names. sl_card_result_string
    describes each. */
typedef enum sl_card_result {
    SL_CARD_OK = 0,               /**< success */
    SL_CARD_INVALID_ARGUMENT = 1, /**< includes a desc of a size the format does not know */
    SL_CARD_TRUNCATED = 2,        /**< the data is shorter than its header says, or than a card of its size */
    SL_CARD_BAD_HEADER = 3,       /**< the card header's checksum fails, or its size is not a card's */
    SL_CARD_BAD_DIRECTORY = 4,    /**< neither directory copy's checksum holds */
    SL_CARD_BAD_BLOCK_TABLE = 5,  /**< neither block table copy's checksum holds */
    SL_CARD_BAD_FILE = 6,         /**< an entry's blocks are not a chain of its length within the card */
    SL_CARD_NOT_FOUND = 7,        /**< no file in that directory slot */
    SL_CARD_EXISTS = 8,           /**< a file of that game, maker and name is on the card */
    SL_CARD_NO_ENTRY = 9,         /**< all 127 directory slots are in use */
    SL_CARD_NO_SPACE = 10,        /**< not enough free blocks */
    SL_CARD_OUT_OF_MEMORY = 11    /**< an allocation through sl_mem failed */
} sl_card_result;

/* ---- Directory entries ---- */

/** A directory entry, field for field. Text fields are bytes as stored, not NUL-terminated. */
typedef struct sl_card_dir_entry {
    uint8_t game_code[4]; /**< 0xFF in the first byte marks a free slot */
    /** The maker code, two ASCII characters as the disc header holds them. */
    uint8_t maker_code[2];
    uint8_t reserved0;     /**< 0xFF as the card library writes it */
    uint8_t banner_format; /**< SL_CARD_GRAPHIC_* in bits 0-1, SL_CARD_ANIM_BOUNCE */
    /** The file's name, which the game chooses: its bytes up to the first NUL, or all 32. */
    uint8_t file_name[SL_CARD_NAME_MAX_LEN];
    uint32_t time;            /**< the last change, in seconds since 2000-01-01 00:00 */
    uint32_t icon_address;    /**< where the banner and icons start in the file, or SL_CARD_ADDRESS_NONE */
    uint16_t icon_formats;    /**< SL_CARD_GRAPHIC_* at bits 2n for icon n */
    uint16_t icon_speeds;     /**< two bits per icon; 0 ends the animation */
    uint8_t permissions;      /**< SL_CARD_PERM_* */
    uint8_t copy_count;       /**< incremented by the card manager on each copy */
    uint16_t first_block;     /**< the file's first block on the card */
    uint16_t block_count;     /**< the file's length in blocks */
    uint16_t reserved1;       /**< 0xFFFF as the card library writes it */
    uint32_t comment_address; /**< where the file's two 32-byte comment lines are, or SL_CARD_ADDRESS_NONE */
} sl_card_dir_entry;

/** Reads 64 stored bytes into *entry. Neither pointer may be NULL. Any thread. */
SL_API void sl_card_dir_entry_decode(const void* bytes, sl_card_dir_entry* entry);
/** Writes *entry as its 64 stored bytes. Neither pointer may be NULL. Any thread. */
SL_API void sl_card_dir_entry_encode(const sl_card_dir_entry* entry, void* bytes);
/** Nonzero when the entry is a free slot: 0xFF in its game code's first byte. entry may not be NULL. Any thread. */
SL_API int sl_card_dir_entry_is_free(const sl_card_dir_entry* entry);
/** Nonzero when two entries name the same file: the same game code, maker code and name, as the card library
    compares them (the name's bytes up to its first NUL or all 32, case included). Neither may be NULL. Any
    thread. */
SL_API int sl_card_dir_entry_same_file(const sl_card_dir_entry* a, const sl_card_dir_entry* b);

/** Where a file keeps its banner, icons and palettes, from its entry: offsets in the file, or SL_CARD_ADDRESS_NONE
    for what it lacks. The banner comes first at icon_address, then its palette when it is C8, then each icon in
    order; the icons in C8 share one palette after the last icon. data is the first byte after them all: 0 when the
    file has no icon address. */
typedef struct sl_card_graphics {
    uint32_t banner;                  /**< the banner's pixels, 96 x 32 */
    uint32_t banner_palette;          /**< a C8 banner's palette, 256 RGB5A3 colors */
    uint32_t icons[SL_CARD_ICON_MAX]; /**< each icon's pixels, 32 x 32 */
    uint32_t icon_palette;            /**< the palette the C8 icons share, 256 RGB5A3 colors */
    uint32_t data;                    /**< the first byte after the banner, icons and palettes */
} sl_card_graphics;

/** Fills *out with where the entry's file keeps its banner, icons and palettes, from its icon_address, banner_format
    and icon_formats. Neither pointer may be NULL. Any thread. */
SL_API void sl_card_graphics_layout(const sl_card_dir_entry* entry, sl_card_graphics* out);

/** The card's two 16-bit sums over `size` bytes of big-endian words: their sum, and the sum of their complements.
    A sum of 0xFFFF is stored as 0, as the card library stores it. `size` must be even: an odd last byte is
    ignored. No pointer may be NULL. Any thread. */
SL_API void sl_card_checksum(const void* data, size_t size, uint16_t* sum, uint16_t* inverse);

/* ---- GCI files ---- */

#define SL_CARD_GCI_HEADER_SIZE SL_CARD_DIR_ENTRY_SIZE /**< a GCI file's header: its directory entry */

/** Reads a GCI file's entry. SL_CARD_INVALID_ARGUMENT for a NULL data or entry, SL_CARD_TRUNCATED unless `size` is
    exactly the entry and its block_count blocks, SL_CARD_BAD_FILE for a free entry or one of no blocks. The file's
    data starts SL_CARD_GCI_HEADER_SIZE bytes in. *entry is written only on success. Any thread. */
SL_API sl_card_result sl_card_gci_read(const void* data, size_t size, sl_card_dir_entry* entry);

/** The longest name sl_card_gci_file_name gives, its NUL included: 38 bytes of codes and name at 6 bytes each, two
    dashes and ".gci". */
#define SL_CARD_GCI_NAME_SIZE 235u

/** The name Dolphin's GCI folder gives a new file (GenerateDefaultGCIFilename), "<maker>-<game>-<file name>.gci" in
    UTF-8, NUL-terminated in `buffer`. The codes and the name are each cut at their first NUL and decoded by the
    card's encoding:

    - on an ANSI card (0), from CP1252; the five bytes CP1252 leaves undefined (0x81, 0x8D, 0x8F, 0x90 and 0x9D)
      become "__xx__", where Dolphin on Linux and macOS drops them;
    - on a Shift JIS card (any other encoding, as Dolphin reads it), every byte from 0x80 becomes "__xx__", where
      Dolphin decodes it. The bytes below stay ASCII, so '\\' (0x5C) is escaped as on an ANSI card, and '~' (0x7E) is
      kept, where Dolphin on Linux and macOS decodes them as U+00A5 and U+203E (iconv's "SJIS", StringUtil.cpp) and on
      Windows keeps them (code page 932). A name of ASCII is Dolphin's name for it on an ANSI card, and on a Shift JIS
      card only without those two.

    Then the decoded text is escaped as Dolphin's EscapeFileName escapes it: each "__" becomes "__5f____5f__", taken
    left to right, then each '"', '*', '/', ':', '<', '>', '?', '\\', '|', 0x7F and byte up to 0x1F becomes "__xx__".
    xx is the byte in lowercase hexadecimal, and an escape is never escaped again. So a name never loses a byte. Two
    files can still take one name, as in Dolphin: a code or name cut at a NUL leaves out the bytes after it, and a
    dash can move between the codes and the name (game "CD-E" with name "x", and game "CD" cut at a NUL with name
    "E-x", both give "<maker>-CD-E-x.gci"); sl-card's extract refuses the second. The length without the NUL goes to
    *length when length is not NULL, also when the buffer is too small (SL_CARD_INVALID_ARGUMENT). A NULL entry
    or buffer is SL_CARD_INVALID_ARGUMENT too, so a NULL buffer asks for the length alone. Any thread. */
SL_API sl_card_result sl_card_gci_file_name(const sl_card_dir_entry* entry, uint16_t encoding, char* buffer,
                                            size_t capacity, size_t* length);

/** Reads a GCI, GCS or SAV file's entry as Dolphin's ReadSavefile reads it, telling them apart by `size` modulo
    SL_CARD_BLOCK_SIZE: 64 for a GCI, 0x150 for a GCS (the magic "GCSAVE", the entry at 0x110) and 0xC0 for a SAV
    (the magic "DATELGC_SAVE", the entry at 0x80 with the bytes of its 16-bit pairs at 0x06 and from 0x2C to 0x3E
    swapped). A GCS stores no block count of its own, so the entry's comes from `size`; a SAV's pairs are swapped
    back. The file's blocks start *blocks_offset bytes in. Any other size, a free entry or one of no blocks is
    SL_CARD_BAD_FILE, a wrong magic SL_CARD_BAD_HEADER, and a GCI or SAV whose size is not its blocks'
    SL_CARD_TRUNCATED. A NULL data, entry or blocks_offset is SL_CARD_INVALID_ARGUMENT. *entry and *blocks_offset
    are written only on success. Any thread. */
SL_API sl_card_result sl_card_savefile_read(const void* data, size_t size, sl_card_dir_entry* entry,
                                            size_t* blocks_offset);

/* ---- Card images ---- */

/** What a card image's header and current block table say: sl_card_image_get_info. */
typedef struct sl_card_image_info {
    uint8_t serial[32];   /**< the header's serial area, as stored */
    uint16_t device_id;   /**< the header's device ID, as stored */
    uint16_t size_mbits;  /**< 4, 8, 16, 32, 64 or 128 */
    uint16_t encoding;    /**< 0 ANSI, 1 Shift JIS */
    uint16_t blocks;      /**< data blocks: the card's blocks less the system area */
    uint16_t free_blocks; /**< as the current block table counts them */
    uint16_t file_count;  /**< the files in the current directory */
} sl_card_image_info;

/** A card image opened in the caller's memory, which must stay unchanged and alive until sl_card_image_close:
    sl_card_image_open makes one and sl_card_image_close frees it. */
typedef struct sl_card_image sl_card_image;

/** Opens a card image: checks its header, picks the current directory and block table, and follows every file's
    chain of blocks. data is read in place, not copied. SL_CARD_INVALID_ARGUMENT for a NULL data or image;
    SL_CARD_TRUNCATED when `size` is less than the system area or the header's card size, bytes past it being
    ignored; SL_CARD_BAD_HEADER when the header's checksum fails or its size is not 4, 8, 16, 32, 64 or 128
    megabits; SL_CARD_BAD_DIRECTORY or SL_CARD_BAD_BLOCK_TABLE when neither copy's checksum holds; SL_CARD_BAD_FILE
    when a file has no blocks, or its chain leaves the data blocks, ends early or late, or shares a block with
    another file's; SL_CARD_OUT_OF_MEMORY. *image is NULL on failure. Any thread. */
SL_API sl_card_result sl_card_image_open(const void* data, size_t size, sl_card_image** image);
/** Closes an opened image, leaving its data as it is; NULL is ignored. Any thread, but not while another call
    uses the image. */
SL_API void sl_card_image_close(sl_card_image* image);

/** What the image's header and current block table say, valid until sl_card_image_close; NULL for a NULL image.
    Any thread. */
SL_API const sl_card_image_info* sl_card_image_get_info(const sl_card_image* image);

/** The entry in a directory slot, 0 to 126. SL_CARD_INVALID_ARGUMENT for a NULL image or entry or a slot past 126,
    SL_CARD_NOT_FOUND for a free slot. *entry is written only on success. Any thread. */
SL_API sl_card_result sl_card_image_entry(const sl_card_image* image, uint32_t slot, sl_card_dir_entry* entry);

/** Copies a file's blocks in order into `buffer`, which holds at least block_count * SL_CARD_BLOCK_SIZE bytes.
    sl_card_image_entry's errors, and SL_CARD_INVALID_ARGUMENT for a NULL buffer or a `capacity` short of the
    blocks. Any thread. */
SL_API sl_card_result sl_card_image_read_file(const sl_card_image* image, uint32_t slot, void* buffer, size_t capacity);

/** How sl_card_image_format formats a card. */
typedef struct sl_card_format_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_card_format_desc); /**< in C: SL_SIZE(sl_card_format_desc) */
    uint16_t size_mbits; /**< 4, 8, 16, 32, 64 or 128; 0 means 16, the 251-block card */
    uint16_t encoding;   /**< 0 ANSI, 1 Shift JIS */
    uint16_t device_id;  /**< written as given */
    uint8_t serial[32];  /**< written as given */
} sl_card_format_desc;

/** Formats an empty card of desc->size_mbits into `data`, which holds at least size_mbits * SL_CARD_MBIT_BYTES
    bytes; the data blocks are filled with 0xFF. The header holds the desc's serial area, device ID, size and
    encoding; both directories are empty and both block tables free, their copies counted 0 and 1. Bytes past the
    card are left as they are. SL_CARD_INVALID_ARGUMENT for a NULL data or desc or a size_mbits not listed,
    SL_CARD_TRUNCATED when `size` is less than the card's. Any thread; no other call may use data meanwhile. */
SL_API sl_card_result sl_card_image_format(void* data, size_t size, const sl_card_format_desc* desc);

/** Writes a file onto a card image: its blocks from `blocks` (entry->block_count of them), and its entry with
    first_block set to where they went. The card's allocation starts after the last block it allocated, as the
    card library's did. The directory and the block table go to their older copies with newer counters, as the
    card writes them. It takes the first free directory slot, which goes to *slot when slot is not NULL.
    entry->first_block is ignored. An sl_card_image opened on data must be closed first, as it needs data unchanged.

    SL_CARD_INVALID_ARGUMENT for a NULL data, entry or blocks, a free entry or one of no blocks; SL_CARD_TRUNCATED,
    SL_CARD_BAD_HEADER, SL_CARD_BAD_DIRECTORY, SL_CARD_BAD_BLOCK_TABLE or SL_CARD_BAD_FILE for a card
    sl_card_image_open refuses; SL_CARD_EXISTS when the card holds the same file (sl_card_dir_entry_same_file);
    SL_CARD_NO_ENTRY when every slot is in use; SL_CARD_NO_SPACE when the card has too few free blocks. data is
    unchanged on failure. Any thread; no other call may use data meanwhile. */
SL_API sl_card_result sl_card_image_add_file(void* data, size_t size, const sl_card_dir_entry* entry,
                                             const void* blocks, uint32_t* slot);
/** sl_card_image_add_file at the directory slot given, 0 to 126, which must be free (SL_CARD_EXISTS otherwise), so
    a card's files keep their slots when copied to another card. Its errors are sl_card_image_add_file's, with
    SL_CARD_INVALID_ARGUMENT for a slot past 126 too, and without SL_CARD_NO_ENTRY. Any thread; no other call may
    use data meanwhile. */
SL_API sl_card_result sl_card_image_add_file_at(void* data, size_t size, const sl_card_dir_entry* entry,
                                                const void* blocks, uint32_t slot);

/** Removes the file in a directory slot and frees its blocks, writing the older copies the same way. An
    sl_card_image opened on data must be closed first. SL_CARD_INVALID_ARGUMENT for a NULL data or a slot past 126;
    SL_CARD_TRUNCATED, SL_CARD_BAD_HEADER, SL_CARD_BAD_DIRECTORY, SL_CARD_BAD_BLOCK_TABLE or SL_CARD_BAD_FILE for a
    card sl_card_image_open refuses; SL_CARD_NOT_FOUND for a free slot. data is unchanged on failure. Any thread;
    no other call may use data meanwhile. */
SL_API sl_card_result sl_card_image_remove_file(void* data, size_t size, uint32_t slot);

/** A short English description of a result, "unknown result" for a value not listed; a static string. Any
    thread. */
SL_API const char* sl_card_result_string(sl_card_result result);

SL_EXTERN_C_END

#endif
