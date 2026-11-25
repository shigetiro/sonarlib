// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: fs.h and save.h must be valid C, because C game code calls the API directly. Drives the global file
   system and a memory save store through the C API. */
#include "fs/dispatch.h"

#include <sonar/fs.h>
#include <sonar/save.h>

#include <string.h>

int sl_test_fs_c(const char* root);

static int count_names(void* user, const char* name) {
    (void)name;
    ++*(int*)user;
    return 0;
}

static int count_entries(void* user, const char* name, int is_directory) {
    (void)name;
    (void)is_directory;
    ++*(int*)user;
    return 0;
}

/* A port's own mount, serving one file from memory. */
typedef struct mem_file {
    const char* data;
    size_t size;
} mem_file;
static const char hello[] = "hi there";
static mem_file hello_file = {hello, sizeof hello - 1};

static sl_result mem_open(void* user, const char* path, uint32_t flags, void** file) {
    (void)user;
    if (flags || strcmp(path, "hello.txt") != 0)
        return SL_ERROR_NOT_FOUND;
    *file = &hello_file;
    return SL_OK;
}
static sl_result mem_read(void* user, void* file, uint64_t offset, void* buffer, size_t size, size_t* bytes_read) {
    const mem_file* f = (const mem_file*)file;
    size_t count = offset < f->size ? f->size - (size_t)offset : 0;
    (void)user;
    if (count > size)
        count = size;
    if (count)
        memcpy(buffer, f->data + offset, count);
    *bytes_read = count;
    return SL_OK;
}
static sl_result mem_size(void* user, void* file, uint64_t* size) {
    (void)user;
    *size = ((const mem_file*)file)->size;
    return SL_OK;
}
static void mem_close(void* user, void* file) {
    (void)user;
    (void)file;
}
static sl_result mem_stat(void* user, const char* path, sl_file_info* info) {
    (void)user;
    if (path[0] == '\0') {
        info->size = 0;
        info->is_directory = 1;
        return SL_OK;
    }
    if (strcmp(path, "hello.txt") != 0)
        return SL_ERROR_NOT_FOUND;
    info->size = hello_file.size;
    info->is_directory = 0;
    return SL_OK;
}
static sl_result mem_list(void* user, const char* path, sl_fs_list_fn fn, void* fn_user) {
    (void)user;
    if (path[0] != '\0')
        return SL_ERROR_NOT_FOUND;
    fn(fn_user, "hello.txt", 0);
    return SL_OK;
}
static sl_result mem_create_directory(void* user, const char* path) {
    (void)user;
    (void)path;
    return SL_OK;
}
static void mem_destroy(void* user) { ++*(int*)user; }

static int run_backend(void) {
    int destroys = 0;
    sl_mount_backend backend = {SL_SIZE(sl_mount_backend), .user = &destroys, .open = mem_open,
                                .read = mem_read,          .size = mem_size,  .close = mem_close,
                                .stat = mem_stat,          .list = mem_list,  .create_directory = mem_create_directory,
                                .destroy = mem_destroy};
    sl_mount mount = {0};
    if (sl_fs_mount_backend("memc", &backend, SL_MOUNT_CREATE, &mount) != SL_ERROR_INVALID_ARGUMENT)
        return 30;
    if (sl_fs_mount_backend("memc", &backend, SL_MOUNT_WRITABLE, &mount) != SL_OK)
        return 31;
    sl_file file = {0};
    char buffer[16] = {0};
    size_t bytes = 0;
    if (sl_fs_open("memc:hello.txt", 0, &file) != SL_OK ||
        sl_fs_read(file, 3, buffer, sizeof buffer, &bytes) != SL_OK || bytes != 5 || memcmp(buffer, "there", 5) != 0 ||
        sl_fs_close(file) != SL_OK)
        return 32;
    sl_file_info info = {SL_SIZE(sl_file_info)};
    if (sl_fs_stat("memc:hello.txt", &info) != SL_OK || info.size != 8 || info.is_directory)
        return 33;
    int entries = 0;
    if (sl_fs_list("memc:", count_entries, &entries) != SL_OK || entries != 1)
        return 34;
    /* A save store needs a host directory. */
    sl_save_store_desc store_desc = {SL_SIZE(sl_save_store_desc), .path = "memc:saves"};
    sl_save_store store = {0};
    if (sl_save_store_open(&store_desc, &store) != SL_ERROR_UNSUPPORTED)
        return 35;
    if (destroys != 0 || sl_fs_unmount(mount) != SL_OK || destroys != 1)
        return 36;
    return 0;
}

static int run(void) {
    char dir[SL_FS_PATH_SIZE];
    size_t length = 0;
    if (sl_fs_user_dir(SL_USER_DIR_SAVES, dir, sizeof dir, &length) != SL_OK || length == 0 || strlen(dir) != length)
        return 10;
    if (sl_fs_user_dir(SL_USER_DIR_SAVES, dir, 2, &length) != SL_ERROR_INVALID_ARGUMENT)
        return 11;

    static const char text[] = "volume = 7\n";
    if (sl_fs_write_atomic("user:settings.toml", text, sizeof text - 1) != SL_OK)
        return 12;
    sl_file file = {0};
    if (sl_fs_open("user:settings.toml", 0, &file) != SL_OK)
        return 13;
    char buffer[32] = {0};
    size_t bytes = 0;
    if (sl_fs_read(file, 0, buffer, sizeof buffer, &bytes) != SL_OK || bytes != sizeof text - 1 ||
        memcmp(buffer, text, bytes) != 0)
        return 14;

    char async_buffer[6] = {0};
    sl_read_desc read = {SL_SIZE(sl_read_desc), .file = file, .offset = 0, .buffer = async_buffer, .size = 6};
    sl_read_request handle = {0};
    if (sl_fs_read_async(&read, &handle) != SL_OK)
        return 15;
    sl_read_result result = {SL_SIZE(sl_read_result)};
    int tries = 0;
    while (sl_fs_read_poll(handle, &result) == SL_ERROR_BUSY && tries++ < 10000000)
        sl_fs_dispatch();
    if (result.result != SL_OK || result.bytes_read != 6 || memcmp(async_buffer, "volume", 6) != 0)
        return 16;
    if (sl_fs_read_release(handle) != SL_OK || sl_fs_close(file) != SL_OK)
        return 17;

    sl_save_store_desc store_desc = {SL_SIZE(sl_save_store_desc), .flags = SL_SAVE_STORE_MEMORY};
    sl_save_store store = {0};
    if (sl_save_store_open(&store_desc, &store) != SL_OK)
        return 20;
    static const char game[] = "progress";
    sl_save_section section = {.id = "game", .version = 1, .data = game, .size = sizeof game};
    const sl_save_metadata written = {SL_SIZE(sl_save_metadata), .port_id = "c-port", .play_time_ms = 1234};
    sl_save_write_desc write = {SL_SIZE(sl_save_write_desc), .name = "slot0", .metadata = &written,
                                .sections = &section, .section_count = 1};
    if (sl_save_write(store, &write) != SL_OK)
        return 21;
    sl_save save = {0};
    sl_save_info info = {SL_SIZE(sl_save_info)};
    if (sl_save_load(store, "slot0", &save, &info) != SL_OK || info.sequence != 1)
        return 22;
    sl_save_metadata metadata = {SL_SIZE(sl_save_metadata)};
    sl_save_section loaded = {0};
    if (sl_save_get_metadata(save, &metadata) != SL_OK || strcmp(metadata.port_id, "c-port") != 0 ||
        metadata.play_time_ms != 1234 || sl_save_section_count(save) != 1 ||
        sl_save_find_section(save, "game", &loaded) != SL_OK || loaded.size != sizeof game ||
        memcmp(loaded.data, game, sizeof game) != 0)
        return 23;
    sl_save_release(save);
    int names = 0;
    if (sl_save_list(store, count_names, &names) != SL_OK || names != 1)
        return 24;
    sl_save_store_close(store);
    return 0;
}

int sl_test_fs_c(const char* root) {
    sl_fs_desc desc = {SL_SIZE(sl_fs_desc), .app_name = "c-test", .user_root = root, .io_threads = 1};
    if (sl_fs_init(&desc) != SL_OK)
        return 1;
    int result = run();
    if (result == 0)
        result = run_backend();
    sl_fs_shutdown();
    return result;
}
