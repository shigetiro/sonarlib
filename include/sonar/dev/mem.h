// SPDX-License-Identifier: GPL-3.0-or-later
/* The arena directory a state dump reads, outside the stable API. Not installed. */
#ifndef SONAR_DEV_MEM_H
#define SONAR_DEV_MEM_H

#include <sonar/mem.h>

SL_EXTERN_C_BEGIN

/* Where state dumps find the game's arenas: a tool looks sl_mem_arena_directory up in the build's symbol table and
   reads the table it points to. Changed only under the arenas' lock. */
#define SL_MEM_DIRECTORY_MAGIC 0x534c4152u /* "SLAR" */
#define SL_MEM_DIRECTORY_MAX 8

typedef struct sl_mem_directory_entry {
    void* base;
    uint64_t size;
    uint32_t kind; /* sl_mem_arena_kind */
    uint32_t id;   /* the sl_mem_arena handle, 0 for an empty entry */
    char name[32];
} sl_mem_directory_entry;

typedef struct sl_mem_directory {
    uint32_t magic;
    uint32_t version; /* 1 */
    uint32_t count;   /* entries in use, at the front */
    uint32_t reserved;
    sl_mem_directory_entry entries[SL_MEM_DIRECTORY_MAX];
} sl_mem_directory;

SL_DEV_API extern sl_mem_directory sl_mem_arena_directory;

SL_EXTERN_C_END

#endif
