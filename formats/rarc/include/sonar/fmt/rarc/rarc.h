// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Nintendo JSystem RARC ("RARC") archive reader: reads big-endian JSystem archive headers, directory nodes,
   file entries, and string tables in place without allocation. Used by Twilight Princess, Wind Waker, Super Mario
   Sunshine, and other JSystem games.

   All functions are pure, thread-safe, and allocate nothing. */
#ifndef SONAR_FMT_RARC_RARC_H
#define SONAR_FMT_RARC_RARC_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Size of an on-disc RARC header (SArcHeader) in bytes. */
#define SL_RARC_HEADER_SIZE 32u
/** Size of an on-disc RARC directory node (SDIDirEntry) in bytes. */
#define SL_RARC_NODE_SIZE 16u
/** Size of an on-disc RARC file entry (SDIFileEntry) in bytes. */
#define SL_RARC_ENTRY_SIZE 20u

/** @name sl_rarc_entry.flags */
/** @{ */
#define SL_RARC_ATTR_FILE 0x01u       /**< entry is a file */
#define SL_RARC_ATTR_DIR 0x02u        /**< entry is a directory */
#define SL_RARC_ATTR_COMPRESSED 0x04u /**< file data is compressed */
#define SL_RARC_ATTR_MRAM 0x10u       /**< preload into main RAM */
#define SL_RARC_ATTR_ARAM 0x20u       /**< preload into ARAM */
#define SL_RARC_ATTR_DVD 0x40u        /**< stream from DVD */
#define SL_RARC_ATTR_YAZ0 0x80u       /**< file data uses Yaz0 compression */
/** @} */

/** Parsed view over an uncompressed big-endian RARC buffer in memory. */
typedef struct sl_rarc_view {
    const uint8_t* base;          /**< start of the RARC archive buffer */
    size_t size;                  /**< total byte size of the archive buffer */
    uint32_t header_length;       /**< byte size of the SArcHeader block */
    uint32_t data_offset;         /**< byte offset from archive start to file data block */
    uint32_t data_length;         /**< byte size of the file data block */
    uint32_t node_count;          /**< number of directory nodes */
    uint32_t node_offset;         /**< byte offset from archive start to directory node table */
    uint32_t entry_count;         /**< number of file and subdirectory entries */
    uint32_t entry_offset;        /**< byte offset from archive start to file entry table */
    uint32_t string_table_offset; /**< byte offset from archive start to name string table */
    uint32_t string_table_length; /**< byte size of the name string table */
    uint16_t next_free_file_id;   /**< next unassigned file ID stored in header */
    uint8_t sync_ids;             /**< nonzero if file IDs match entry indices */
} sl_rarc_view;

/** One directory node (SDIDirEntry) in a RARC archive. */
typedef struct sl_rarc_node {
    uint32_t type;        /**< four-character directory tag, e.g. 'ROOT', 'BMDR' */
    const char* name;     /**< NUL-terminated directory name in the string table */
    uint16_t name_hash;   /**< JKRArchive::CArcName hash of name */
    uint16_t entry_count; /**< entries belonging to this directory */
    uint32_t first_entry; /**< starting index into the archive's entry table */
} sl_rarc_node;

/** One file or subdirectory entry (SDIFileEntry) in a RARC archive. */
typedef struct sl_rarc_entry {
    uint16_t file_id;     /**< file ID, or 0xFFFF for subdirectories */
    uint16_t name_hash;   /**< JKRArchive::CArcName hash */
    uint8_t flags;        /**< SL_RARC_ATTR_* */
    const char* name;     /**< NUL-terminated entry name */
    uint32_t data_offset; /**< byte offset from archive data block (for files) or node index (for dirs) */
    uint32_t data_size;   /**< file byte size */
    const uint8_t* data;  /**< pointer to raw file bytes (NULL for directories) */
} sl_rarc_entry;

/** Computes JSystem's 16-bit case-insensitive archive name hash (sum = sum * 3 + ch). Pure; any thread. */
SL_API uint16_t sl_rarc_hash_name(const char* name);

/** Parses and bounds-checks a big-endian RARC archive in memory. Pure; any thread. */
SL_API sl_result sl_rarc_parse(const void* data, size_t size, sl_rarc_view* out);

/** Reads directory node at index [0, view->node_count). Pure; any thread. */
SL_API sl_result sl_rarc_get_node(const sl_rarc_view* view, uint32_t index, sl_rarc_node* out);

/** Reads file/directory entry at index [0, view->entry_count). Pure; any thread. */
SL_API sl_result sl_rarc_get_entry(const sl_rarc_view* view, uint32_t index, sl_rarc_entry* out);

/** Finds a file entry by path relative to root (e.g. "bmdr/al.bmd" or "/bmdr/al.bmd", case-insensitive).
    Returns SL_OK or SL_ERROR_NOT_FOUND. Pure; any thread. */
SL_API sl_result sl_rarc_find_file(const sl_rarc_view* view, const char* path, sl_rarc_entry* out);

/** Finds a file entry by its 16-bit file_id. Returns SL_OK or SL_ERROR_NOT_FOUND. Pure; any thread. */
SL_API sl_result sl_rarc_find_by_id(const sl_rarc_view* view, uint16_t file_id, sl_rarc_entry* out);

SL_EXTERN_C_END

#endif
