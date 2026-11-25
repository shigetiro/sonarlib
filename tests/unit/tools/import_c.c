// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: import.h must be valid C, because a port's importer may be a C program. Imports one entry, a copy
   of the disc's last.bin, into a package. */
#include <sonar/import.h>

#include <stddef.h>

int sl_test_import_c(const char* source, const char* output, const char* cache);

static sl_result copy(void* user, const void* const* inputs, const size_t* sizes, sl_import_output* out) {
    (void)user;
    return sl_import_write(out, inputs[0], sizes[0]);
}

int sl_test_import_c(const char* source, const char* output, const char* cache) {
    sl_import* imp = NULL;
    if (sl_import_begin(NULL, &imp) != SL_ERROR_INVALID_ARGUMENT || imp)
        return 1;
    const sl_import_desc desc = {source, output, cache, "sl-test", 3};
    if (sl_import_begin(&desc, &imp) != SL_OK)
        return 2;
    const sl_import_input input = {"last.bin", 0, 0};
    const sl_import_entry entry = {"c/last.bin", &input, 1, "copy", 1, copy, NULL};
    if (sl_import_add(imp, &entry) != SL_OK) {
        sl_import_abort(imp);
        return 3;
    }
    sl_import_stats stats = {0};
    if (sl_import_finish(imp, &stats) != SL_OK)
        return 4;
    if (stats.entries != 1 || stats.converted + stats.reused != 1 || stats.package_size == 0)
        return 5;
    sl_import_abort(NULL);
    return 0;
}
