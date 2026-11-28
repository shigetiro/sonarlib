// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   AFS: CRI Middleware's archive, in which games built on CRI's ADX keep files they read by index, such as Phantasy
   Star Online's music and its classes' textures and models. Its words are little-endian on every console:

   - "AFS" and a zero byte, then the members' count, a 32-bit word;
   - each member's offset from the archive's start and its size, two 32-bit words, in index order;
   - when the archive has a name table, its offset and size: right after the last member's, or in the last 8 bytes
     before the first member, where some tools write them, Phantasy Star Online's sound.bin's among them;
   - zeros elsewhere, up to the first member;
   - the members, each at a multiple of SL_AFS_SECTOR bytes, a disc's sector, with zeros between them;
   - the name table, at the first sector after the last member: a record of SL_AFS_NAME_RECORD bytes a member, its
     name in SL_AFS_NAME_SIZE bytes padded with zeros, the time it was written as six 16-bit words (year, month, day,
     hour, minute, second), and its size again;
   - zeros, up to a sector's end.

   CRI's file reader, ADXF, keeps each member's size in sectors and finds a member at the first member's sector plus
   the sectors of those before it, so it reads an archive right only when the members are packed: each starts at the
   first sector after the one before it ends. sl_afs_write always packs them. An archive the disc's tools wrote reads
   and writes back to the same bytes, given the first member's offset and where its name table's offset and size are.

   Nothing allocates, and every function is thread-safe. */
#ifndef SONAR_FMT_AFS_AFS_H
#define SONAR_FMT_AFS_AFS_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** The alignment of every member and of the name table, and the unit an archive's size is a multiple of: a disc's
    sector. */
#define SL_AFS_SECTOR 0x800u
/** The bytes of a name in a name table's record. */
#define SL_AFS_NAME_SIZE 32u
/** The bytes of a name table's record. */
#define SL_AFS_NAME_RECORD 0x30u

/** The result of an AFS call: SL_AFS_OK, or the error each function's comment names. sl_afs_result_string describes
    each. */
typedef enum sl_afs_result {
    /** Success. */
    SL_AFS_OK = 0,
    SL_AFS_NOT_AFS = 1,   /**< the bytes do not start with "AFS" and a zero byte */
    SL_AFS_TRUNCATED = 2, /**< the table, a member or the name table runs past the archive's end */
    /** A member starts inside the table, or the words that would hold the name table's offset and size are neither
        zero nor a name table's. */
    SL_AFS_BAD_TABLE = 3,
    SL_AFS_NO_NAMES = 4,         /**< the archive has no name table */
    SL_AFS_BUFFER_TOO_SMALL = 5, /**< the archive does not fit in the buffer */
    SL_AFS_TOO_LARGE = 6,        /**< an offset or a size of the archive written would pass 32 bits */
    /** A NULL pointer that is not optional, a sized struct of a size the library does not know, an index past the
        members, or a layout's first member that is not a sector's start after the table. */
    SL_AFS_INVALID_ARGUMENT = 7
} sl_afs_result;

/** Where an archive keeps its name table's offset and size. */
typedef enum sl_afs_names {
    SL_AFS_NAMES_NONE = 0,        /**< it has no name table */
    SL_AFS_NAMES_AFTER_TABLE = 1, /**< right after the last member's offset and size */
    /** In the last 8 bytes before the first member. When those are the 8 bytes after the last member's offset and
        size, sl_afs_read says SL_AFS_NAMES_AFTER_TABLE. */
    SL_AFS_NAMES_BEFORE_MEMBERS = 2
} sl_afs_names;

/** What sl_afs_read finds in an archive. */
typedef struct sl_afs_archive {
    uint32_t struct_size SL_SIZE_INIT(sl_afs_archive); /**< in C: SL_SIZE(sl_afs_archive) */
    uint32_t count;                                    /**< the members */
    uint32_t data_start;                               /**< the first member's offset; 0 with no members */
    uint32_t names_offset;                             /**< the name table's offset; 0 without one */
    uint32_t names_size;                               /**< its bytes, SL_AFS_NAME_RECORD a member; 0 without one */
    uint32_t names;                                    /**< where its offset and size are, an sl_afs_names */
    /** 1 when the first member starts a sector and each other starts at the first sector after the one before it
        ends, as ADXF reads them; else 0. */
    uint32_t packed;
} sl_afs_archive;

/** Where a member's bytes are in its archive. */
typedef struct sl_afs_member {
    uint32_t offset; /**< from the archive's start */
    uint32_t size;   /**< its bytes */
} sl_afs_member;

/** A member's record in a name table. */
typedef struct sl_afs_name {
    /** NUL-terminated; the record holds up to SL_AFS_NAME_SIZE bytes of it and pads the rest with zeros. */
    char name[SL_AFS_NAME_SIZE + 1];
    uint16_t time[6]; /**< year, month, day, hour, minute and second, as stored */
    uint32_t size;    /**< the member's size, as the record repeats it */
} sl_afs_name;

/** Reads the table of the archive in the `size` bytes at `data` into *archive, and checks that the table, every
    member and the name table lie inside those bytes. SL_AFS_NOT_AFS for bytes that do not start with "AFS" and a
    zero byte; SL_AFS_TRUNCATED for a table, member or name table past the end; SL_AFS_BAD_TABLE for a member that
    starts inside the table, or for words after the members' that are not zero and do not describe a name table after
    them of a record a member, or, when those are zero, for such words in the last 8 bytes before the first member;
    SL_AFS_INVALID_ARGUMENT for a NULL data with a size, a NULL archive or one of a struct_size the library does not
    know. *archive is written only on success. */
SL_API sl_afs_result sl_afs_read(const void* data, size_t size, sl_afs_archive* archive);

/** Where the member `index` is, in the archive at `data` that sl_afs_read read into *archive.
    SL_AFS_INVALID_ARGUMENT for an index of archive->count or more, or a NULL pointer. */
SL_API sl_afs_result sl_afs_get_member(const void* data, const sl_afs_archive* archive, uint32_t index,
                                       sl_afs_member* member);

/** The name table's record of the member `index`, in the archive at `data` that sl_afs_read read into *archive.
    SL_AFS_NO_NAMES when the archive has no name table; SL_AFS_INVALID_ARGUMENT as sl_afs_get_member. */
SL_API sl_afs_result sl_afs_get_name(const void* data, const sl_afs_archive* archive, uint32_t index,
                                     sl_afs_name* name);

/** A member to write: its bytes, and its name table's record when the archive has one. An array element, so its
    layout is frozen. */
typedef struct sl_afs_entry {
    const void* data; /**< its bytes; NULL only when size is 0 */
    size_t size;      /**< its bytes */
    /** Its record, read when the layout writes a name table, and not NULL then: its name, up to SL_AFS_NAME_SIZE
        bytes, and its time. The record's size is written as `size`, not name->size. */
    const sl_afs_name* name;
} sl_afs_entry;

/** How sl_afs_write lays an archive out. */
typedef struct sl_afs_layout {
    uint32_t struct_size SL_SIZE_INIT(sl_afs_layout); /**< in C: SL_SIZE(sl_afs_layout) */
    /** The first member's offset: a multiple of SL_AFS_SECTOR at or after the table's end, the name table's offset
        and size included, such as the sl_afs_archive's of the archive being written again, 0x80000 for Phantasy Star
        Online's class archives; 0 for the first sector after the table. */
    uint32_t data_start;
    /** Where to write the name table's offset and size, an sl_afs_names, such as the sl_afs_archive's of the archive
        being written again; SL_AFS_NAMES_NONE to write no name table. The records are each entry's name. */
    uint32_t names;
} sl_afs_layout;

/** The bytes sl_afs_write writes for the `count` entries, a multiple of SL_AFS_SECTOR, into *size. Errors as
    sl_afs_write's, but for SL_AFS_BUFFER_TOO_SMALL. */
SL_API sl_afs_result sl_afs_write_size(const sl_afs_layout* layout, const sl_afs_entry* entries, uint32_t count,
                                       size_t* size);

/** Writes an archive of the `count` entries, in their order and packed from layout->data_start, into the `capacity`
    bytes at `out`, and puts its size in *written. Every byte the format leaves unused is zero, so the same entries
    always give the same bytes. SL_AFS_BUFFER_TOO_SMALL when the archive does not fit, which sl_afs_write_size says;
    SL_AFS_TOO_LARGE when an offset or a size passes 32 bits; SL_AFS_INVALID_ARGUMENT for a NULL layout, entries
    with a count, out with a capacity or written, a layout of a struct_size the library does not know, a data_start
    that is not a multiple of SL_AFS_SECTOR at or after the table's end, a names that is not an sl_afs_names or is
    SL_AFS_NAMES_BEFORE_MEMBERS with no entries, an entry's NULL data with a size, or a NULL name where the layout
    writes names. On failure, out's bytes are unspecified and *written is unchanged. */
SL_API sl_afs_result sl_afs_write(const sl_afs_layout* layout, const sl_afs_entry* entries, uint32_t count, void* out,
                                  size_t capacity, size_t* written);

/** A short English description of a result, "unknown result" for a value not listed; a static string. Any
    thread. */
SL_API const char* sl_afs_result_string(sl_afs_result result);

SL_EXTERN_C_END

#endif
