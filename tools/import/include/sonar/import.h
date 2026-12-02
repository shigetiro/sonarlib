// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Importing: the generic half of a port's importer. An importer is a host program of the port's, built with sonarlib's
   tools (SONAR_BUILD_TOOLS), that names the entries of its package and the conversions that make them; this library
   reads the player's disc, runs the conversions, reuses what an earlier run made, and writes one package with its
   provenance, which fs mounts (sl_fs_mount, SL_MOUNT_PACKAGE).

   An import is begun, its entries added one by one, and finished, which writes the package; or aborted, which writes
   nothing. Between begin and finish, the importer may ask what the source is, list and read its files, and check
   them against the SHA-1s of the release it supports. An entry is either converted (sl_import_add) or a copy of
   source bytes (sl_import_add_copy). A convert may also write entries it derives from the same inputs
   (sl_import_write_entry). A file the port leaves out of the package is recorded with its reason (sl_import_leave).

   Each add reads its inputs from the disc and computes a key from the importer, the recipe, the input bytes and the
   running program's identity, the SHA-1 of its executable file. A cache file under that key from an earlier run is
   reused; otherwise the convert runs and its bytes, and those of the entries it derived, are stored under the key. A
   program built again with other code makes other keys, so its converts run again: what an older build of a convert
   wrote is never reused, whether or not its recipe's version was bumped. Where the host does not name the program's
   file, nothing is reused. A copy is read only by finish, and the cache keeps nothing of it.
   Finish writes the package from the cache files and the copies' source bytes to `<output>.tmp`, flushes it to the disk
   and renames it over the output, so the output is either the old package or the new one. The same source bytes, desc
   and entries, added in any order, give the same package bytes, whether the entries were converted or reused. A
   finish that writes the package then removes the cache files no add of its import used, so the cache holds the last
   import's outputs; a cache directory is used by one import at a time, and by one importer.

   After an add fails, refusals included, finish returns that first failure and writes nothing. Where a host file
   operation fails, a function returns the host's error as sonar/fs.h maps it: SL_ERROR_NOT_FOUND, SL_ERROR_BUSY,
   SL_ERROR_OUT_OF_MEMORY, SL_ERROR_INVALID_ARGUMENT or SL_ERROR_IO. One import is used by one thread at a time. */
#ifndef SONAR_IMPORT_H
#define SONAR_IMPORT_H

#include <sonar/result.h>

SL_EXTERN_C_BEGIN

/** An import in progress: sl_import_begin makes one, and sl_import_finish or sl_import_abort frees it. */
typedef struct sl_import sl_import;
/** The output of the entry being converted, which its convert writes with sl_import_write; valid only during that
    convert's call. */
typedef struct sl_import_output sl_import_output;

/** What an import reads and writes, for sl_import_begin, which copies what it keeps. */
typedef struct sl_import_desc {
    const char* source;   /**< a disc image sl_disc_open opens, or a directory in sl-disc's extracted layout */
    const char* output;   /**< the package to write; its directory is created if missing */
    const char* cache;    /**< the directory of reusable outputs, this import's alone; created if missing */
    const char* importer; /**< the port importer's id: 1 to 31 characters of a-z, 0-9, '_', '-' and '.' */
    /** The port importer's version: stored in the package's header and part of every entry's key, so another version
        converts every entry again. */
    uint32_t importer_version;
} sl_import_desc;

/** One input of an entry: a byte range of a file on the disc. */
typedef struct sl_import_input {
    /** A file on the disc, found without regard to ASCII case, or a system area: "sys/" and its name, such as
        "sys/main.dol" (sl_disc_system_from_path), which a file of the disc's own at that path does not hide. */
    const char* path;
    /** The range's first byte in the file. */
    uint64_t offset, size; /**< the range's bytes; 0: to the file's end */
} sl_import_input;

/** A conversion: writes the entry's bytes to out through sl_import_write. user is the entry's user, and inputs[i]
    holds sizes[i] bytes of input i, valid during the call. Returns SL_OK, or a failure, which sl_import_add returns.
    Runs inside sl_import_add, on its thread. */
typedef sl_result (*sl_import_convert_fn)(void* user, const void* const* inputs, const size_t* sizes,
                                          sl_import_output* out);

/** An entry of the package and how to make it, for sl_import_add, which reads it only during the call. */
typedef struct sl_import_entry {
    const char* path; /**< the entry's path in the package */
    /** The inputs convert reads, input_count of them; may be NULL when input_count is 0. */
    const sl_import_input* inputs;
    /** The number of inputs. */
    uint32_t input_count;
    const char* recipe;      /**< the conversion's name, 1 to 63 characters, as for importer */
    uint32_t recipe_version; /**< bumped whenever the conversion's code changes what it writes */
    /** The conversion that makes the entry's bytes; required even when an earlier run's output is reused. */
    sl_import_convert_fn convert;
    /** Passed to convert as its user. */
    void* user;
} sl_import_entry;

/** What an import wrote, as sl_import_finish reports it. */
typedef struct sl_import_stats {
    /** @name Counts */
    /** @{ */
    /** The entries in the package, those the converts derived among them, a path several derived once; and of the
        adds, those converted and those reused from the cache, each counted once with the entries its convert
        derived. A copy is neither. */
    uint32_t entries, converted, reused;
    /** @} */
    uint64_t package_size; /**< the package's size in bytes */
} sl_import_stats;

/** Starts an import: checks the desc, opens the source and creates the cache directory, and puts the import in
    *out. The source is an image when it is a file; otherwise a directory whose sys/boot.bin is the disc header and
    files/ the disc's files. SL_ERROR_INVALID_ARGUMENT for a NULL desc or out, or a bad desc: a NULL or empty source,
    output or cache, or a bad importer. SL_ERROR_NOT_FOUND for a missing source. SL_ERROR_IO for an image that
    cannot be opened or that sl_disc_open refuses, or a directory whose sys/boot.bin cannot be read or is not a
    GameCube disc header. The host's error when a directory under the source's files/ cannot be listed, or the cache
    directory cannot be created; SL_ERROR_OUT_OF_MEMORY when memory runs out. *out is NULL on failure, unless desc
    or out was refused, which leaves it as it was. Any thread. */
SL_API sl_result sl_import_begin(const sl_import_desc* desc, sl_import** out);
/** Adds an entry, converting it or reusing an earlier run's output. SL_ERROR_INVALID_ARGUMENT for a NULL imp or
    entry; a NULL path, a path fs refuses, one equal under ASCII case folding to an earlier entry's path or
    directory, or one with a directory equal so to an earlier entry's path; a path or found input path with a byte
    below 0x20; a missing convert; a bad recipe; NULL inputs with an input_count; an input with a NULL path; an input
    range past its file's end; an entry an earlier run's convert derived, reused, whose path an earlier entry's
    refuses so, unless an earlier add derived it as sl_import_write_entry keeps once. SL_ERROR_NOT_FOUND for a missing
   input file, or one that is a directory. SL_ERROR_IO when reading an input fails. A failed convert's result, or a
   failed write's when the convert returned SL_OK. The host's error when the cache file cannot be written;
   SL_ERROR_OUT_OF_MEMORY when memory runs out. The inputs and the output are not kept past the call. Any thread, one
   call at a time per import. */
SL_API sl_result sl_import_add(sl_import* imp, const sl_import_entry* entry);
/** Appends size bytes at data to the entry being converted; data may be NULL when size is 0. Inside a convert, with
    its out. SL_ERROR_INVALID_ARGUMENT for a NULL out, or NULL data with a size. SL_ERROR_OUT_OF_MEMORY when memory
    runs out, and again for every later write to the same out. A failed sl_import_write_entry's result. On the
    convert's thread. */
SL_API sl_result sl_import_write(sl_import_output* out, const void* data, size_t size);
/** Writes the package and frees imp. stats may be NULL, and is written only on success. On failure the output is
    left as it was, but for a failure to flush the output's directory after the rename: the output is then the new
    package, which the disk may not hold yet. SL_ERROR_INVALID_ARGUMENT for a NULL imp, which frees nothing. An
    earlier add's failure, writing nothing. SL_ERROR_IO when a cache file changed since its add, or a copy's input
    cannot be read whole. The host's error when the output's directory cannot be created or flushed, a cache file
    cannot be read, or the package cannot be written, flushed or renamed over the output; SL_ERROR_OUT_OF_MEMORY when
    memory runs out. Any thread, one call at a time per import. */
SL_API sl_result sl_import_finish(sl_import* imp, sl_import_stats* stats);
/** Frees imp, writing no package; the cache keeps the outputs its adds stored. NULL is ignored. Any thread, one call
    at a time per import. */
SL_API void sl_import_abort(sl_import* imp);

/** What kind of source an import reads. */
typedef enum sl_import_source_kind {
    SL_IMPORT_SOURCE_IMAGE = 0,     /**< a disc image, which sl_disc_open read */
    SL_IMPORT_SOURCE_DIRECTORY = 1, /**< a directory in sl-disc's extracted layout, sys/ and files/ */
} sl_import_source_kind;

/** The disc an import reads, as its header gives it. */
typedef struct sl_import_source_info {
    char id[7];                 /**< game code and maker code, such as "GPOE8P"; NUL-terminated */
    uint8_t disc_number;        /**< 0 for the first disc */
    uint8_t revision;           /**< the version byte: 0 for the first release */
    sl_import_source_kind kind; /**< an image or a directory */
} sl_import_source_info;

/** A file of the source, as sl_import_source_file gives it. */
typedef struct sl_import_file {
    /** Its path as the source spells it: names separated by '/', with no leading '/'. The system areas are "sys/"
        and their names. Valid until the import is finished or aborted. */
    const char* path;
    uint64_t size; /**< its bytes */
} sl_import_file;

/** A file and the SHA-1 it must have, for sl_import_verify. */
typedef struct sl_import_check {
    const char* path; /**< a source path, found as an input's is */
    const char* sha1; /**< the SHA-1 it must have: 40 hexadecimal digits, of either case */
} sl_import_check;

/** What sl_import_verify found for one check. */
typedef struct sl_import_check_result {
    /** SL_OK when the file has its SHA-1, SL_ERROR_VERSION_MISMATCH when it has another, SL_ERROR_NOT_FOUND when the
        source has no such file, and SL_ERROR_IO when it could not be read. */
    sl_result result;
    char sha1[41]; /**< the file's SHA-1, in lowercase hexadecimal; "" when it was not read */
} sl_import_check_result;

/** The source's disc, into *info. SL_ERROR_INVALID_ARGUMENT for a NULL imp or info, which leaves *info as it was.
    Any thread, one call at a time per import. */
SL_API sl_result sl_import_get_source_info(const sl_import* imp, sl_import_source_info* info);
/** The number of files sl_import_source_file lists; 0 for a NULL imp. They are the source's files and the system
    areas it has, every one, an image's five and those of the five a directory's sys/ holds. A file of the disc's own
    at a system area's path is not listed, as no read reaches it. Any thread, one call at a time per import. */
SL_API uint32_t sl_import_source_count(const sl_import* imp);
/** The file at an index below sl_import_source_count, into *file. The files are in the byte order of their paths,
    so the same disc lists the same as an image and as a directory. SL_ERROR_INVALID_ARGUMENT for a NULL imp or file,
    or an index past the last, which leave *file as it was. Any thread, one call at a time per import. */
SL_API sl_result sl_import_source_file(const sl_import* imp, uint32_t index, sl_import_file* file);
/** The index sl_import_source_file lists a path's file at, into *index: the file an input of that path reads.
    SL_ERROR_INVALID_ARGUMENT for a NULL imp, path or index; SL_ERROR_NOT_FOUND when the path names no file, or a
    directory; SL_ERROR_OUT_OF_MEMORY when memory runs out. *index is written only on success. Any thread, one call
    at a time per import. */
SL_API sl_result sl_import_source_find(const sl_import* imp, const char* path, uint32_t* index);
/** Reads `size` bytes at `offset` in the file a path names, found as an input's is, into buffer, which may be NULL
    when size is 0. SL_ERROR_INVALID_ARGUMENT for a NULL imp or path, a NULL buffer with a size, or a range past the
    file's end; SL_ERROR_NOT_FOUND when the path names no file, or a directory; SL_ERROR_IO when the read fails;
    SL_ERROR_OUT_OF_MEMORY when memory runs out. Any thread, one call at a time per import. */
SL_API sl_result sl_import_source_read(sl_import* imp, const char* path, uint64_t offset, void* buffer, size_t size);
/** Checks `count` files against their SHA-1s, as `sl-disc verify` does, each into results[i] when results is not
    NULL. Every check is made, so results lists each file that differs. Returns SL_OK when every file has its SHA-1,
    and otherwise the first check's failure in the order SL_ERROR_IO, SL_ERROR_NOT_FOUND, SL_ERROR_VERSION_MISMATCH.
    SL_ERROR_INVALID_ARGUMENT, reading nothing and writing no result, for a NULL imp, NULL checks with a count, or a
    check whose path is NULL or whose sha1 is not 40 hexadecimal digits. SL_ERROR_OUT_OF_MEMORY when memory runs out,
    which may leave some results unwritten. Unlike an add's failure, a check's does not fail the finish. Any thread,
    one call at a time per import. */
SL_API sl_result sl_import_verify(sl_import* imp, const sl_import_check* checks, uint32_t count,
                                  sl_import_check_result* results);
/** Adds an entry at `path` whose bytes are an input's, as they are on the disc: the recipe "copy", version 1, in the
    provenance. The path and the input are checked now, with sl_import_add's refusals for an entry's path and an
    input, but the bytes are read only when sl_import_finish writes them to the package, so the cache stores nothing
    for a copy and a disc's largest files cost it nothing. The package is the same bytes as one whose entry
    sl_import_add made with the recipe "copy", version 1, and a convert that writes its one input.
    SL_ERROR_INVALID_ARGUMENT for a NULL imp or input; SL_ERROR_OUT_OF_MEMORY when memory runs out. A failure fails
    the finish, as an add's does. Any thread, one call at a time per import. */
SL_API sl_result sl_import_add_copy(sl_import* imp, const char* path, const sl_import_input* input);

/** Adds an entry at `path`, of `size` bytes at data, beside the one being converted: one the convert derives from
    the same inputs, such as a part of its output that a reader finds by a name of its own. data may be NULL when
    size is 0. Inside a convert, with its out. The entry is cached with the convert's output, so an add that reuses
    the output gives the entry again without running the convert, and the provenance names it with the convert's
    recipe and inputs. A path a derived entry before it holds, spelled the same, with the same bytes, is that entry,
    as with a name a reader finds by the bytes' hash: the package holds it once, with the first one's provenance. An
    earlier add's entry is compared by its size and XXH3-64. The convert's cache keeps it all the same, so an import
    that reuses this add alone gives it too. SL_ERROR_INVALID_ARGUMENT for a NULL out; NULL data with a size; a NULL
    path, or one that sl_import_add refuses for an entry's, the entry being converted and those its convert derived
    before counting as earlier entries. SL_ERROR_OUT_OF_MEMORY when memory runs out. A failure fails the add, and every
   later write to the same out, by this function or sl_import_write, returns it again. On the convert's thread. */
SL_API sl_result sl_import_write_entry(sl_import_output* out, const char* path, const void* data, size_t size);

/** Why an import leaves a file out of its package, for sl_import_leave. */
typedef enum sl_import_left {
    /** The port does not convert the file yet: a game that asks for it cannot go on as the original did. */
    SL_IMPORT_LEFT_PENDING = 0,
    /** The port has no use for the file, such as the console's executable or a file only code the port replaced
        read: a game that asks for it is told it does not exist, as the port means. */
    SL_IMPORT_LEFT_UNUSED = 1,
    /** The port does not convert the file yet either, but the game asks for it ahead of its use, such as a table a
        stage loads for a counter the player may never visit: the game is told it does not exist and goes on until
        what uses the file, which fails. For a file whose absence would otherwise stop every run of a port that
        works without it; SL_IMPORT_LEFT_PENDING is the kind for any other. */
    SL_IMPORT_LEFT_DEFERRED = 2
} sl_import_left;

/** Longest reason sl_import_leave takes, including the terminating NUL. */
#define SL_IMPORT_REASON_SIZE 256

/** Records that the package holds no entry at `path`, and why, so a missing file is told from a file the import left
    out: the package's provenance lists each such path with its kind and reason, sl_fs_left_out answers for it on the
    mounted package, and a kit that opens files for the game, such as the Dolphin SDK's DVD library, names the reason
    when the game asks for one. `path` is where the entry would be in the package, checked as sl_import_add checks an
    entry's, and it counts as an earlier entry's path for every later add, so no entry can be both written and left
    out. `reason` is 1 to SL_IMPORT_REASON_SIZE - 1 bytes of UTF-8 with none below 0x20. The package is the same
    bytes in whatever order the paths were left and the entries added. SL_ERROR_INVALID_ARGUMENT for a NULL imp, a
    path sl_import_add would refuse for an entry's, a kind that is no sl_import_left, or a bad reason;
    SL_ERROR_OUT_OF_MEMORY when memory runs out. A failure fails the finish, as an add's does. Any thread, one call at
    a time per import. */
SL_API sl_result sl_import_leave(sl_import* imp, const char* path, sl_import_left kind, const char* reason);

SL_EXTERN_C_END

#endif
