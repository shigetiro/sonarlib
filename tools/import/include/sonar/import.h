// SPDX-License-Identifier: GPL-3.0-or-later
/* Importing: the generic half of a port's importer. An importer is a host program of the port's, built with sonarlib's
   tools (SONAR_BUILD_TOOLS), that names the entries of its package and the conversions that make them; this library
   reads the player's disc, runs the conversions, reuses what an earlier run made, and writes one package with its
   provenance, which fs mounts (sl_fs_mount, SL_MOUNT_PACKAGE).

   An import is begun, its entries added one by one, and finished, which writes the package; or aborted, which writes
   nothing. Each add reads its inputs from the disc and computes a key from the importer, the recipe and the input
   bytes. A cache file under that key from an earlier run is reused; otherwise the convert runs and its bytes are
   stored under the key. Finish writes the package from the cache files to "<output>.tmp", flushes it to the disk and
   renames it over the output, so the output is either the old package or the new one. The same source bytes, desc
   and entries, added in any order, give the same package bytes, whether the entries were converted or reused.

   After an add fails, refusals included, finish returns that first failure and writes nothing. One import is used
   by one thread at a time. */
#ifndef SONAR_IMPORT_H
#define SONAR_IMPORT_H

#include <sonar/base/result.h>

SL_EXTERN_C_BEGIN

typedef struct sl_import sl_import;
typedef struct sl_import_output sl_import_output;

typedef struct sl_import_desc {
    const char* source;   /* a disc image formats/disc opens, or a directory in sl-disc's extracted layout */
    const char* output;   /* the package to write; its directory is created if missing */
    const char* cache;    /* the directory of reusable outputs; created if missing */
    const char* importer; /* the port importer's id: 1 to 31 characters of a-z, 0-9, '_', '-' and '.' */
    uint32_t importer_version;
} sl_import_desc;

typedef struct sl_import_input {
    const char* path;      /* a file on the disc, found without regard to ASCII case */
    uint64_t offset, size; /* size 0: to the file's end */
} sl_import_input;

/* Writes the entry's bytes through sl_import_write. inputs[i] holds sizes[i] bytes of input i. */
typedef sl_result (*sl_import_convert_fn)(void* user, const void* const* inputs, const size_t* sizes,
                                          sl_import_output* out);

typedef struct sl_import_entry {
    const char* path; /* the entry's path in the package */
    const sl_import_input* inputs;
    uint32_t input_count;
    const char* recipe;      /* the conversion's name, 1 to 63 characters, as for importer */
    uint32_t recipe_version; /* bumped whenever the conversion's code changes what it writes */
    sl_import_convert_fn convert;
    void* user;
} sl_import_entry;

typedef struct sl_import_stats {
    uint32_t entries, converted, reused;
    uint64_t package_size;
} sl_import_stats;

/* Starts an import: checks the desc, opens the source and creates the cache directory. The source is an image when
   it is a file; otherwise a directory whose sys/boot.bin is the disc header and files/ the disc's files.
   SL_ERROR_INVALID_ARGUMENT for a bad desc, SL_ERROR_NOT_FOUND for a missing source, SL_ERROR_IO for an image
   formats/disc refuses or a directory without a disc header in sys/boot.bin. */
SL_API sl_result sl_import_begin(const sl_import_desc* desc, sl_import** out);
/* Adds an entry, converting it or reusing an earlier run's output. SL_ERROR_INVALID_ARGUMENT for a path fs refuses,
   one equal under ASCII case folding to an earlier entry's path or directory, or one with a directory equal so to
   an earlier entry's path; a path or found input path with a byte below 0x20; a missing convert; a bad recipe; an
   input range past its file's end. SL_ERROR_NOT_FOUND for a missing input file. A failed convert's result, or
   SL_ERROR_OUT_OF_MEMORY when it wrote after a write failed so. The inputs and the output are not kept past the
   call. */
SL_API sl_result sl_import_add(sl_import* imp, const sl_import_entry* entry);
/* Appends bytes to the entry being converted. Inside a convert. */
SL_API sl_result sl_import_write(sl_import_output* out, const void* data, size_t size);
/* Writes the package and frees imp. stats may be NULL. On failure the output is left as it was. */
SL_API sl_result sl_import_finish(sl_import* imp, sl_import_stats* stats);
/* Frees imp, writing nothing. NULL is ignored. */
SL_API void sl_import_abort(sl_import* imp);

SL_EXTERN_C_END

#endif
