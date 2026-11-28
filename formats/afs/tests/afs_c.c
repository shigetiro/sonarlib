// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: afs.h must be valid C. */
#include <sonar/fmt/afs/afs.h>

#include <string.h>

int sl_test_afs_c(void);

int sl_test_afs_c(void) {
    static unsigned char archive[2 * SL_AFS_SECTOR];
    static const char text[] = "a member";
    sl_afs_entry entry = {text, sizeof text, NULL};
    sl_afs_layout layout = {SL_SIZE(sl_afs_layout), .data_start = 0};
    sl_afs_archive read = {SL_SIZE(sl_afs_archive)};
    sl_afs_member member;
    size_t size = 0;
    size_t written = 0;
    if (sl_afs_write_size(&layout, &entry, 1, &size) != SL_AFS_OK || size != sizeof archive)
        return 1;
    if (sl_afs_write(&layout, &entry, 1, archive, sizeof archive, &written) != SL_AFS_OK || written != size)
        return 2;
    if (sl_afs_read(archive, written, &read) != SL_AFS_OK || read.count != 1 || read.packed != 1 ||
        read.names != SL_AFS_NAMES_NONE)
        return 3;
    if (sl_afs_get_member(archive, &read, 0, &member) != SL_AFS_OK || member.offset != SL_AFS_SECTOR ||
        member.size != sizeof text)
        return 4;
    if (memcmp(archive + member.offset, text, sizeof text) != 0)
        return 5;
    return strcmp(sl_afs_result_string(SL_AFS_NO_NAMES), "unknown result") != 0 ? 0 : 6;
}
