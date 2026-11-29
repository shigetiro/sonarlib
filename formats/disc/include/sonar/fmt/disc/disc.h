// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Disc images: reading a GameCube disc's header, system files and file system from the player's image, so a port's
   build can verify the image and extract what it needs, and its importer can read files without extracting the disc
   first.

   A GameCube image (GCM, often named .iso) is the disc's bytes in order:

   - the disc header (boot.bin, 0x440 bytes at 0): the game's ID, disc number, revision and name, and where the
     executable and the file system table are;
   - the disc header information (bi2.bin, 0x2000 bytes at 0x440);
   - the apploader (at 0x2440): a 0x20-byte header, then its code and trailer;
   - the executable, a DOL;
   - the file system table (FST): 12-byte entries, then their names;
   - the files.

   An image may be trimmed after its last file, or have unused space zeroed; neither changes what it reads. Every
   range the header and the table name is checked against the image's size when it opens, so later reads of a
   file never run past its end.

   The reader reads through a callback, so the image may be a host file, a file in the virtual file system or
   memory. Wii images, and compressed or container formats (RVZ, WIA, GCZ, CISO, WBFS, TGC), are recognized by
   sl_disc_identify() but cannot be read.

   sl_disc_open() reads the header and the table and keeps the table, allocated through sl_mem; nothing else
   allocates. The functions that take a const sl_disc are thread-safe when the source's read is. */
#ifndef SONAR_FMT_DISC_DISC_H
#define SONAR_FMT_DISC_DISC_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** The result of a disc call: SL_DISC_OK, or the error each function's comment names. sl_disc_result_string
    describes each. */
typedef enum sl_disc_result {
    /** Success. */
    SL_DISC_OK = 0,
    SL_DISC_NOT_A_DISC = 1,  /**< no GameCube or Wii magic number, and no container format recognized */
    SL_DISC_UNSUPPORTED = 2, /**< a Wii image, or a compressed or container format */
    SL_DISC_TRUNCATED = 3,   /**< a range the header or the table names runs past the image's end */
    SL_DISC_BAD_TABLE = 4,   /**< the file system table is malformed */
    SL_DISC_NOT_FOUND = 5,   /**< no entry has that path */
    SL_DISC_READ_FAILED = 6, /**< the source's read failed */
    /** An allocation through sl_mem failed. */
    SL_DISC_OUT_OF_MEMORY = 7,
    SL_DISC_INVALID_ARGUMENT = 8 /**< includes a buffer too small, a source of a size the reader does not know, and
                                      asking a directory for file data */
} sl_disc_result;

/** Reads `size` bytes at `offset` into `buffer`; returns nonzero when it read all of them. Called only for ranges
    within the source's size. */
typedef int (*sl_disc_read_fn)(void* user, uint64_t offset, void* buffer, size_t size);

/** Where sl_disc_identify and sl_disc_open read an image. */
typedef struct sl_disc_source {
    uint32_t struct_size SL_SIZE_INIT(sl_disc_source); /**< in C: SL_SIZE(sl_disc_source) */
    /** Reads the image's bytes; not NULL. */
    sl_disc_read_fn read;
    /** Passed to read as it is. */
    void* user;
    uint64_t size; /**< the image's size in bytes */
} sl_disc_source;

/** What an image is, from its first bytes. */
typedef enum sl_disc_format {
    SL_DISC_FORMAT_UNKNOWN = 0, /**< none the reader recognizes */
    SL_DISC_FORMAT_GCM = 1,     /**< a GameCube disc's bytes; read by sl_disc_open */
    SL_DISC_FORMAT_WII = 2,     /**< a Wii disc's bytes, with encrypted partitions */
    SL_DISC_FORMAT_RVZ = 3,     /**< Dolphin's compressed RVZ format */
    SL_DISC_FORMAT_WIA = 4,     /**< the compressed WIA format, which Dolphin also reads */
    SL_DISC_FORMAT_GCZ = 5,     /**< Dolphin's older compressed GCZ format */
    SL_DISC_FORMAT_CISO = 6,    /**< a compact ISO, which leaves out unused blocks */
    SL_DISC_FORMAT_WBFS = 7,    /**< a Wii Backup File System file */
    SL_DISC_FORMAT_TGC = 8      /**< a TGC file, a disc image held inside a demo disc's file system */
} sl_disc_format;

/** The system areas, in disc order. A later version may add areas after these: sl_disc_get_system ends at the first
    area it does not know. */
typedef enum sl_disc_system {
    SL_DISC_BOOT = 0,      /**< boot.bin, the disc header */
    SL_DISC_BI2 = 1,       /**< bi2.bin, the disc header information */
    SL_DISC_APPLOADER = 2, /**< apploader.img: header, code and trailer */
    SL_DISC_DOL = 3,       /**< main.dol, to the end of its last section */
    SL_DISC_FST = 4        /**< fst.bin, the file system table as the header sizes it */
} sl_disc_system;

/** A range of bytes in the image. */
typedef struct sl_disc_range {
    uint64_t offset; /**< where it starts, in bytes from the image's start */
    uint64_t size;   /**< its length in bytes */
} sl_disc_range;

/** What the disc header says. The disc owns it, and it may gain fields at its end. */
typedef struct sl_disc_info {
    char id[7];          /**< game code and maker code, such as "GAFE01"; NUL-terminated */
    uint8_t disc_number; /**< 0 for the first disc */
    uint8_t revision;    /**< the version byte: 0 for the first release */
    /** The header's audio streaming byte, as stored: nonzero when the game streams audio from the disc. */
    uint8_t audio_streaming;
    /** The header's stream buffer size byte, as stored. */
    uint8_t stream_buffer_size;
    char name[993];       /**< the game's name, NUL-terminated, as the header's 0x3E0 bytes hold it */
    uint32_t entry_count; /**< entries in the file system table, the root included */
} sl_disc_info;

/** An entry of the file system table. Entry 0 is the root directory. A directory's entries follow it in the table,
    up to `next`; a file's data is `size` bytes at `offset` in the image. */
typedef struct sl_disc_entry {
    const char* name; /**< NUL-terminated, in the table sl_disc keeps; "" for the root */
    /** 1 for a directory, 0 for a file. */
    uint32_t is_directory;
    uint32_t parent; /**< the directory that holds it; 0 for the root */
    uint32_t next;   /**< directories: the index after the last entry inside; 0 for files */
    uint64_t offset; /**< files: where the data starts in the image */
    uint64_t size;   /**< files: bytes of data */
} sl_disc_entry;

/** An opened GameCube image: sl_disc_open makes one and sl_disc_close frees it. */
typedef struct sl_disc sl_disc;

/** What the image is, from its first 32 bytes, or all of a shorter image's, into *format. SL_DISC_INVALID_ARGUMENT
    for a NULL source, read or format, SL_DISC_READ_FAILED when the bytes cannot be read, SL_DISC_NOT_A_DISC for an
    image of an unknown format (*format is then SL_DISC_FORMAT_UNKNOWN), and SL_DISC_OK otherwise. Any thread, when
    the source's read is thread-safe. */
SL_API sl_disc_result sl_disc_identify(const sl_disc_source* source, sl_disc_format* format);

/** Opens a GameCube image: reads and checks its header, system areas and file system table. The source is copied
    and its user pointer must stay valid until sl_disc_close. sl_disc_identify's errors; SL_DISC_INVALID_ARGUMENT for
    a NULL disc too; SL_DISC_UNSUPPORTED for a format other than SL_DISC_FORMAT_GCM; SL_DISC_TRUNCATED when the
    image ends within the apploader's header, or the apploader, the DOL, the table or a file runs past its end;
    SL_DISC_BAD_TABLE when the table is malformed: too small for its root, a root that is not a directory, an entry
    count of 0 or more than it holds, an entry neither file nor directory, a name outside its names, or directories
    that do not nest or nest more than 255 deep; SL_DISC_READ_FAILED; SL_DISC_OUT_OF_MEMORY. *disc is NULL on
    failure. Any thread. */
SL_API sl_disc_result sl_disc_open(const sl_disc_source* source, sl_disc** disc);
/** Closes a disc; NULL is ignored. Any thread, but not while another call uses the disc. */
SL_API void sl_disc_close(sl_disc* disc);

/** The disc's header information, valid until sl_disc_close; NULL for a NULL disc. Any thread. */
SL_API const sl_disc_info* sl_disc_get_info(const sl_disc* disc);

/** A system area's range in the image, into *range. SL_DISC_NOT_FOUND for an area after the last the reader knows, so
    a loop from SL_DISC_BOOT ends there, and SL_DISC_INVALID_ARGUMENT for a NULL disc or range. Any thread. */
SL_API sl_disc_result sl_disc_get_system(const sl_disc* disc, sl_disc_system area, sl_disc_range* range);
/** A system area's file name in the sys/ folder Dolphin and decomp-toolkit extract to, such as "boot.bin"; NULL for an
    area the reader does not know. The string is static. Any thread. */
SL_API const char* sl_disc_system_name(sl_disc_system area);

/** The entry at an index of the file system table, below sl_disc_info's entry_count. SL_DISC_INVALID_ARGUMENT for an
    index past it, or a NULL disc or entry. The entry's name stays valid until sl_disc_close. Any thread. */
SL_API sl_disc_result sl_disc_entry_get(const sl_disc* disc, uint32_t index, sl_disc_entry* entry);

/** The entry at a path in the disc's file system, its index into *index: names separated by '/', compared without
    regard to ASCII case as the console's DVD library compared them. A leading '/' is optional; "" and "/" are the
    root. Repeated '/' are skipped, "." is the directory it is in and ".." that directory's parent, the root's
    being the root. SL_DISC_INVALID_ARGUMENT for a NULL disc, path or index; SL_DISC_NOT_FOUND when a name is not
    in its directory or follows a file's. *index is written only on success. Any thread. */
SL_API sl_disc_result sl_disc_find(const sl_disc* disc, const char* path, uint32_t* index);

/** An entry's path from the root, without a leading '/' ("" for the root), into `buffer`, NUL-terminated. Its length
    without the NUL goes to *length when length is not NULL, also when the buffer is too small
    (SL_DISC_INVALID_ARGUMENT), so a NULL buffer with a capacity of 0 asks for the length alone.
    SL_DISC_INVALID_ARGUMENT also for a NULL disc, an index past the table, or a NULL buffer with a capacity. Any
    thread. */
SL_API sl_disc_result sl_disc_entry_path(const sl_disc* disc, uint32_t index, char* buffer, size_t capacity,
                                         size_t* length);

/** Reads up to `size` bytes of a file at `offset` within it. Fewer are read only at the file's end; the count goes to
    *bytes_read when it is not NULL, and is 0 on failure or for an offset at or past the end. SL_DISC_INVALID_ARGUMENT
    for a NULL disc, an index past the table, a directory, or a NULL buffer with a size; SL_DISC_READ_FAILED when
    the source's read fails. Any thread, when the source's read is thread-safe. */
SL_API sl_disc_result sl_disc_read_file(const sl_disc* disc, uint32_t index, uint64_t offset, void* buffer, size_t size,
                                        size_t* bytes_read);

/** Reads `size` bytes at `offset` in the image, all of which must lie within it. SL_DISC_INVALID_ARGUMENT for a NULL
    disc, a NULL buffer with a size, or a range past the image's end; SL_DISC_READ_FAILED when the source's read
    fails. Any thread, when the source's read is thread-safe. */
SL_API sl_disc_result sl_disc_read(const sl_disc* disc, uint64_t offset, void* buffer, size_t size);

/** Whether a path names a system area, the area into *area: "sys/" and the area's sl_disc_system_name, such as
    "sys/main.dol", as Dolphin and decomp-toolkit extract them. Names are compared without regard to ASCII case and
    the path is resolved as sl_disc_find resolves one, so "./SYS/Main.dol" names the DOL. SL_DISC_NOT_FOUND for any
    other path, SL_DISC_INVALID_ARGUMENT for a NULL path or area. *area is written only on success. Any thread. */
SL_API sl_disc_result sl_disc_system_from_path(const char* path, sl_disc_system* area);
/** The bytes of the image a path names, into *range: a system area when sl_disc_system_from_path finds one, even
    where the table holds a file of the same path, and otherwise a file as sl_disc_find finds it. This is how a tool
    names what it reads or checks, sl-disc's verify among them. SL_DISC_NOT_FOUND when the path names neither, or
    names a directory; SL_DISC_INVALID_ARGUMENT for a NULL disc, path or range. *range is written only on success.
    Any thread. */
SL_API sl_disc_result sl_disc_locate(const sl_disc* disc, const char* path, sl_disc_range* range);

/** A short English description of a result, "unknown result" for a value not listed; a static string. Any
    thread. */
SL_API const char* sl_disc_result_string(sl_disc_result result);

SL_EXTERN_C_END

#endif
