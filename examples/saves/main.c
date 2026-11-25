// SPDX-License-Identifier: GPL-3.0-or-later
/* saves: the file system and the save store (docs/files-and-saves.md). It writes a file and reads it back, then
   writes a save whose port section an older build of the port wrote, and loads it with this build's versions, which
   migrates that section.

   saves      keeps its files in the platform's user directories, in example-org/saves
   saves DIR  keeps them in DIR instead, as the tests run it

   It exits 1 when a step fails. */
#include <sonar/fs.h>
#include <sonar/save.h>
#include <sonar/sonar.h>

#include <stdio.h>
#include <string.h>

/* The game's data, as the game keeps it. */
typedef struct game_data {
    uint32_t stage;
    uint32_t hearts;
} game_data;

/* The port's additions. Version 1 held the volume alone; version 2 adds the camera speed. */
typedef struct port_data {
    uint32_t volume;
    uint32_t camera_speed;
} port_data;

/* Upgrades a version 1 port section to version 2: the camera speed starts at 4. */
static sl_result migrate_port_v1(void* user, const void* data, size_t size, sl_save_buffer* out) {
    (void)user;
    if (size != sizeof(uint32_t))
        return SL_ERROR_INVALID_ARGUMENT;
    port_data upgraded = {0, 4};
    memcpy(&upgraded.volume, data, sizeof upgraded.volume);
    void* bytes = sl_save_buffer_resize(out, sizeof upgraded);
    if (!bytes)
        return SL_ERROR_OUT_OF_MEMORY;
    memcpy(bytes, &upgraded, sizeof upgraded);
    return SL_OK;
}

/* Writes user:notes.txt and reads it back. */
static int files(void) {
    static const char text[] = "a note in the player's data directory\n";
    if (sl_fs_write_atomic("user:notes.txt", text, sizeof text - 1) != SL_OK)
        return 0;
    char buffer[64] = {0};
    sl_file file;
    if (sl_fs_open("user:notes.txt", 0, &file) != SL_OK)
        return 0;
    uint64_t size = 0;
    size_t bytes_read = 0;
    const int ok = sl_fs_size(file, &size) == SL_OK && size == sizeof text - 1 &&
                   sl_fs_read(file, 0, buffer, (size_t)size, &bytes_read) == SL_OK && bytes_read == size &&
                   memcmp(buffer, text, bytes_read) == 0;
    (void)sl_fs_close(file);
    return ok;
}

/* Writes slot-1, then loads it and checks what came back. */
static int saves(sl_save_store store) {
    const game_data game = {3, 12};
    const uint32_t old_port = 80; /* an older build's port section: version 1, the volume alone */
    const sl_save_section sections[] = {
        {"game", 1, &game, sizeof game},
        {"port", 1, &old_port, sizeof old_port},
    };
    sl_save_metadata meta = {SL_SIZE(sl_save_metadata)};
    meta.port_id = "example-port";
    meta.build = "1.0.0";
    meta.play_time_ms = 90000;
    sl_save_write_desc write = {SL_SIZE(sl_save_write_desc)};
    write.name = "slot-1";
    write.metadata = &meta;
    write.sections = sections;
    write.section_count = 2;
    if (sl_save_write(store, &write) != SL_OK)
        return 0;

    sl_save save;
    sl_save_info info = {SL_SIZE(sl_save_info)};
    if (sl_save_load(store, "slot-1", &save, &info) != SL_OK)
        return 0;
    sl_save_section loaded_game, loaded_port;
    game_data game_back;
    port_data port_back;
    int ok = info.migrated_sections == 1 && sl_save_find_section(save, "game", &loaded_game) == SL_OK &&
             loaded_game.size == sizeof game_back && sl_save_find_section(save, "port", &loaded_port) == SL_OK &&
             loaded_port.version == 2 && loaded_port.size == sizeof port_back;
    if (ok) {
        memcpy(&game_back, loaded_game.data, sizeof game_back);
        memcpy(&port_back, loaded_port.data, sizeof port_back);
        ok = game_back.stage == 3 && game_back.hearts == 12 && port_back.volume == 80 && port_back.camera_speed == 4;
        printf("slot-1, write %llu: stage %u, %u hearts, volume %u, camera speed %u\n",
               (unsigned long long)info.sequence, (unsigned)game_back.stage, (unsigned)game_back.hearts,
               (unsigned)port_back.volume, (unsigned)port_back.camera_speed);
    }
    sl_save_release(save);
    return ok;
}

int main(int argc, char** argv) {
    sl_init_desc init = {SL_SIZE(sl_init_desc)};
    init.app_name = "saves";
    if (sl_init(&init) != SL_OK)
        return 1;
    sl_fs_desc fs = {SL_SIZE(sl_fs_desc)};
    fs.org_name = "example-org";
    fs.app_name = "saves";
    fs.user_root = argc > 1 ? argv[1] : NULL; /* NULL: the platform's user directories */
    if (sl_fs_init(&fs) != SL_OK) {
        sl_shutdown();
        return 1;
    }

    /* This build writes version 1 of the game's section and version 2 of the port's, and migrates version 1 of the
       port's to 2. */
    static const sl_save_schema schemas[] = {{"game", 1}, {"port", 2}};
    static const sl_save_migration migrations[] = {{"port", 1, migrate_port_v1, NULL}};
    sl_save_store_desc desc = {SL_SIZE(sl_save_store_desc)}; /* in user:saves */
    desc.schemas = schemas;
    desc.schema_count = 2;
    desc.migrations = migrations;
    desc.migration_count = 1;
    sl_save_store store;
    int ok = files();
    if (ok && sl_save_store_open(&desc, &store) == SL_OK) {
        ok = saves(store);
        sl_save_store_close(store);
    } else {
        ok = 0;
    }
    sl_shutdown(); /* stops the file system */
    if (!ok)
        fprintf(stderr, "saves: a step failed\n");
    return ok ? 0 : 1;
}
