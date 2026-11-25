// SPDX-License-Identifier: GPL-3.0-or-later
/* The save store: a game's saves, each a set of named sections with metadata, kept on a writable mount (sonar/fs.h)
   or in memory.

   Each save is one file, "<name>.slsave", in the store's directory, holding the save's sections and metadata in
   sonarlib's save container. A write goes to "<name>.slsave.tmp", is flushed to the disk and renamed over the save;
   the save it replaces becomes "<name>.slsave.1" and older backups move up to "<name>.slsave.<backups>". Loading
   takes the newest copy whose checksums hold, so a damaged save falls back to its newest good backup. A memory store
   keeps the same files in memory (deterministic mode and tests) and behaves the same way. */
#ifndef SONAR_SAVE_H
#define SONAR_SAVE_H

#include <sonar/fs.h>

SL_EXTERN_C_BEGIN

typedef struct sl_save_store {
    uint32_t id;
} sl_save_store;
typedef struct sl_save {
    uint32_t id;
} sl_save;

/* A section's data being migrated; see sl_save_buffer_resize. */
typedef struct sl_save_buffer sl_save_buffer;

/* Upgrades one section from version `from_version` to from_version + 1: reads `data` and writes the new data
   through sl_save_buffer_resize(out, ...). Returns SL_OK, or an error that fails the load. */
typedef sl_result (*sl_save_migrate_fn)(void* user, const void* data, size_t size, sl_save_buffer* out);

typedef struct sl_save_migration {
    const char* section;
    uint32_t from_version;
    sl_save_migrate_fn migrate;
    void* user;
} sl_save_migration;

/* The version of a section the running build writes. Loading migrates older sections step by step and refuses
   newer ones (SL_ERROR_VERSION_MISMATCH). Sections without a schema load as stored. */
typedef struct sl_save_schema {
    const char* section;
    uint32_t version;
} sl_save_schema;

/* sl_save_store_desc.flags */
#define SL_SAVE_STORE_MEMORY 0x1u     /* keep saves in memory, never on the disk */
#define SL_SAVE_STORE_NO_BACKUPS 0x2u /* keep no backups */

#define SL_SAVE_MAX_BACKUPS 16
#define SL_SAVE_NAME_MAX_LEN 64    /* save names: 1 to 64 characters of a-z, 0-9, '_' and '-' */
#define SL_SAVE_SECTION_MAX_LEN 63 /* section ids: 1 to 63 characters of a-z, 0-9, '_', '-' and '.' */
#define SL_SAVE_MAX_SECTIONS 1024

typedef struct sl_save_store_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_save_store_desc); /* in C: SL_SIZE(sl_save_store_desc) */
    /* A directory on a writable mount of a host directory; NULL means "user:saves". Created if missing. One whose
       newest writable layer is a port's own backend (sl_fs_mount_backend) is SL_ERROR_UNSUPPORTED. Unused by
       memory stores. */
    const char* path;
    /* SL_SAVE_STORE_* */
    uint32_t flags;
    /* Backups kept per save; 0 means 2, at most SL_SAVE_MAX_BACKUPS. */
    uint32_t backups;
    /* Copied; the strings need not outlive the call. */
    const sl_save_schema* schemas;
    uint32_t schema_count;
    const sl_save_migration* migrations;
    uint32_t migration_count;
} sl_save_store_desc;

typedef struct sl_save_section {
    /* "game" for the game's data, "port" for the port's additions, "mod.<id>" for a mod's. Ids starting with
       "sonar." are reserved. */
    const char* id;
    uint32_t version;
    const void* data;
    size_t size;
} sl_save_section;

typedef struct sl_save_metadata {
    uint32_t struct_size SL_SIZE_INIT(sl_save_metadata); /* in C: SL_SIZE(sl_save_metadata) */
    const char* port_id; /* NULL means "" */
    const char* build;   /* NULL means "" */
    const char* const* mods;
    uint32_t mod_count;
    uint64_t play_time_ms;
    /* Wall-clock time of the save, chosen by the caller (virtual time in deterministic mode). */
    int64_t saved_at_unix_ms;
    /* An RGBA8 image for the save manager, rows top first; NULL or zero size means none. */
    const void* image_rgba8;
    uint32_t image_width;
    uint32_t image_height;
} sl_save_metadata;

typedef struct sl_save_write_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_save_write_desc); /* in C: SL_SIZE(sl_save_write_desc) */
    const char* name;
    const sl_save_metadata* metadata; /* copied by sl_save_write; NULL: none, as a zeroed one */
    const sl_save_section* sections;
    uint32_t section_count;
} sl_save_write_desc;

typedef struct sl_save_info {
    uint32_t struct_size SL_SIZE_INIT(sl_save_info); /* in C: SL_SIZE(sl_save_info) */
    /* 0 when the save itself loaded, n when its n-th backup did because newer copies were damaged. */
    uint32_t source;
    /* Damaged copies skipped. */
    uint32_t damaged_copies;
    /* Sections that ran at least one migration. */
    uint32_t migrated_sections;
    /* Counts the save's writes. */
    uint64_t sequence;
} sl_save_info;

/* Opens a store. Any thread. */
SL_API sl_result sl_save_store_open(const sl_save_store_desc* desc, sl_save_store* out);
/* Closes a store; saves loaded from it stay valid. Any thread. */
SL_API void sl_save_store_close(sl_save_store store);

/* Writes a save atomically, keeping the copy it replaces as a backup when that copy is good. Calls on one store
   are serialized. Any thread. */
SL_API sl_result sl_save_write(sl_save_store store, const sl_save_write_desc* desc);
/* Loads the newest good copy of a save and migrates its sections. SL_ERROR_NOT_FOUND when there is none,
   SL_ERROR_IO when every copy is damaged, SL_ERROR_VERSION_MISMATCH when the save is from a newer build. info
   may be NULL. Any thread. */
SL_API sl_result sl_save_load(sl_save_store store, const char* name, sl_save* out, sl_save_info* info);
/* Removes a save with its backups. Any thread. */
SL_API sl_result sl_save_remove(sl_save_store store, const char* name);
/* Receives one save's name; returns nonzero to stop the listing. */
typedef int (*sl_save_list_fn)(void* user, const char* name);

/* Calls fn for each save name in byte-wise order. Any thread; fn must not call into the same store. */
SL_API sl_result sl_save_list(sl_save_store store, sl_save_list_fn fn, void* user);

/* The container bytes of a save's newest good copy, for replays and copying between stores. Writes at most
   `capacity` bytes; *size receives the full size. SL_ERROR_INVALID_ARGUMENT when the buffer is too small (a NULL
   buffer asks for the size). Any thread. */
SL_API sl_result sl_save_export(sl_save_store store, const char* name, void* buffer, size_t capacity, size_t* size);
/* Checks container bytes and writes them as a save, atomically and with a backup like sl_save_write. Seeds the
   memory store of a replay from the save recorded with it. Any thread. */
SL_API sl_result sl_save_import(sl_save_store store, const char* name, const void* data, size_t size);

/* A loaded save's metadata. Strings and the image point into the save. Any thread. */
SL_API sl_result sl_save_get_metadata(sl_save save, sl_save_metadata* out);
/* Sections other than the reserved "sonar." ones, in stored order. Data is 16-byte aligned and lives as long as
   the save. Any thread. */
SL_API uint32_t sl_save_section_count(sl_save save);
SL_API sl_result sl_save_section_at(sl_save save, uint32_t index, sl_save_section* out);
SL_API sl_result sl_save_find_section(sl_save save, const char* id, sl_save_section* out);
/* Frees a loaded save. Any thread. */
SL_API void sl_save_release(sl_save save);

/* Resizes the migration output to `size` bytes, keeping its first bytes, and returns it (16-byte aligned), or
   NULL when out of memory. Inside a migration, on the thread running it. */
SL_API void* sl_save_buffer_resize(sl_save_buffer* buffer, size_t size);

SL_EXTERN_C_END

#endif
