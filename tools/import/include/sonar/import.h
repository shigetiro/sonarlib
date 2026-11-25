// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Importing: the generic half of a port's importer. An importer is a host program of the port's, built with sonarlib's
   tools (SONAR_BUILD_TOOLS), that names the entries of its package and the conversions that make them; this library
   reads the player's disc, runs the conversions, reuses what an earlier run made, and writes one package with its
   provenance, which fs mounts (sl_fs_mount, SL_MOUNT_PACKAGE).

   An import is begun, its entries added one by one, and finished, which writes the package; or aborted, which writes
   nothing. Each add reads its inputs from the disc and computes a key from the importer, the recipe and the input
   bytes. A cache file under that key from an earlier run is reused; otherwise the convert runs and its bytes are
   stored under the key. Finish writes the package from the cache files to `<output>.tmp`, flushes it to the disk and
   renames it over the output, so the output is either the old package or the new one. The same source bytes, desc
   and entries, added in any order, give the same package bytes, whether the entries were converted or reused.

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
    const char* cache;    /**< the directory of reusable outputs; created if missing */
    const char* importer; /**< the port importer's id: 1 to 31 characters of a-z, 0-9, '_', '-' and '.' */
    /** The port importer's version: stored in the package's header and part of every entry's key, so another version
        converts every entry again. */
    uint32_t importer_version;
} sl_import_desc;

/** One input of an entry: a byte range of a file on the disc. */
typedef struct sl_import_input {
    const char* path;      /**< a file on the disc, found without regard to ASCII case */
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
    /** The entries in the package, and of them those converted and those reused from the cache. */
    uint32_t entries, converted, reused;
    /** @} */
    uint64_t package_size; /**< the package's size in bytes */
} sl_import_stats;

/** Starts an import: checks the desc, opens the source and creates the cache directory, and puts the import in
    *out. The source is an image when it is a file; otherwise a directory whose sys/boot.bin is the disc header and
    files/ the disc's files. SL_ERROR_INVALID_ARGUMENT for a NULL desc or out, or a bad desc: a NULL or empty source,
    output or cache, or a bad importer. SL_ERROR_NOT_FOUND for a missing source. SL_ERROR_IO for an image that
    cannot be opened or that sl_disc_open refuses, or a directory whose sys/boot.bin cannot be read or is not a
    GameCube disc header. The host's error when the cache directory cannot be created; SL_ERROR_OUT_OF_MEMORY when
    memory runs out. *out is NULL on failure, unless desc or out was refused, which leaves it as it was. Any
    thread. */
SL_API sl_result sl_import_begin(const sl_import_desc* desc, sl_import** out);
/** Adds an entry, converting it or reusing an earlier run's output. SL_ERROR_INVALID_ARGUMENT for a NULL imp or
    entry; a NULL path, a path fs refuses, one equal under ASCII case folding to an earlier entry's path or
    directory, or one with a directory equal so to an earlier entry's path; a path or found input path with a byte
    below 0x20; a missing convert; a bad recipe; NULL inputs with an input_count; an input with a NULL path; an input
    range past its file's end. SL_ERROR_NOT_FOUND for a missing input file, or one that is a directory. SL_ERROR_IO
    when reading an input fails. A failed convert's result, or SL_ERROR_OUT_OF_MEMORY when one of its writes failed
    so and it returned SL_OK. The host's error when the cache file cannot be written; SL_ERROR_OUT_OF_MEMORY when
    memory runs out. The inputs and the output are not kept past the call. Any thread, one call at a time per
    import. */
SL_API sl_result sl_import_add(sl_import* imp, const sl_import_entry* entry);
/** Appends size bytes at data to the entry being converted; data may be NULL when size is 0. Inside a convert, with
    its out. SL_ERROR_INVALID_ARGUMENT for a NULL out, or NULL data with a size. SL_ERROR_OUT_OF_MEMORY when memory
    runs out, and again for every later write to the same out. On the convert's thread. */
SL_API sl_result sl_import_write(sl_import_output* out, const void* data, size_t size);
/** Writes the package and frees imp. stats may be NULL, and is written only on success. On failure the output is
    left as it was, but for a failure to flush the output's directory after the rename: the output is then the new
    package, which the disk may not hold yet. SL_ERROR_INVALID_ARGUMENT for a NULL imp, which frees nothing. An
    earlier add's failure, writing nothing. SL_ERROR_IO when a cache file changed since its add. The host's error when
    the output's directory cannot be created or flushed, a cache file cannot be read, or the package cannot be
    written, flushed or renamed over the output; SL_ERROR_OUT_OF_MEMORY when memory runs out. Any thread, one call at
    a time per import. */
SL_API sl_result sl_import_finish(sl_import* imp, sl_import_stats* stats);
/** Frees imp, writing no package; the cache keeps the outputs its adds stored. NULL is ignored. Any thread, one call
    at a time per import. */
SL_API void sl_import_abort(sl_import* imp);

SL_EXTERN_C_END

#endif
