// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: import.h must be valid C, because a port's importer may be a C program. Looks at the source, then
   imports three entries into a package: a convert's copy of the disc's last.bin, which derives an entry of its
   first two bytes, and a copy of it; and leaves one path out. */
#include <sonar/import.h>

#include <stddef.h>
#include <string.h>

int sl_test_import_c(const char* source, const char* output, const char* cache);

static sl_result copy(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    (void)user;
    const sl_result result = sl_import_write(out, inputs[0], sizes[0]);
    return result != SL_OK ? result : sl_import_write_entry(out, "c/derived.bin", inputs[0], 2);
}

// The source's info, its listing, a find, a read and a verify; 0 when each gives what the disc holds.
static int look(sl_import* imp) {
    sl_import_source_info info;
    if (sl_import_get_source_info(imp, &info) != SL_OK || strcmp(info.id, "SLTE01") != 0 ||
        info.kind != SL_IMPORT_SOURCE_IMAGE)
        return 1;
    if (sl_import_source_count(imp) != 9)
        return 2;
    uint32_t index = 0;
    sl_import_file file;
    if (sl_import_source_find(imp, "LAST.BIN", &index) != SL_OK || sl_import_source_file(imp, index, &file) != SL_OK ||
        strcmp(file.path, "last.bin") != 0 || file.size != 0x10)
        return 3;
    unsigned char bytes[2];
    if (sl_import_source_read(imp, "last.bin", 0xe, bytes, 2) != SL_OK || bytes[0] != 0xfe || bytes[1] != 0xff)
        return 4;
    const sl_import_check check = {"last.bin", "0000000000000000000000000000000000000000"};
    sl_import_check_result result;
    if (sl_import_verify(imp, &check, 1, &result) != SL_ERROR_VERSION_MISMATCH ||
        result.result != SL_ERROR_VERSION_MISMATCH || strlen(result.sha1) != 40)
        return 5;
    return 0;
}

int sl_test_import_c(const char* source, const char* output, const char* cache) {
    sl_import* imp = NULL;
    if (sl_import_begin(NULL, &imp) != SL_ERROR_INVALID_ARGUMENT || imp)
        return 1;
    const sl_import_desc desc = {source, output, cache, "sl-test", 3};
    if (sl_import_begin(&desc, &imp) != SL_OK)
        return 2;
    const int looked = look(imp);
    if (looked != 0) {
        sl_import_abort(imp);
        return 10 + looked;
    }
    const sl_import_input input = {"last.bin", 0, 0};
    const sl_import_entry entry = {"c/last.bin", &input, 1, "copy", 1, copy, NULL};
    if (sl_import_add(imp, &entry) != SL_OK || sl_import_add_copy(imp, "c/copy.bin", &input) != SL_OK ||
        sl_import_leave(imp, "c/left.bin", SL_IMPORT_LEFT_UNUSED, "nothing reads it") != SL_OK) {
        sl_import_abort(imp);
        return 3;
    }
    sl_import_stats stats = {0};
    if (sl_import_finish(imp, &stats) != SL_OK)
        return 4;
    if (stats.entries != 3 || stats.converted + stats.reused != 1 || stats.package_size == 0)
        return 5;
    sl_import_abort(NULL);
    return 0;
}
