// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11 with optimization and _FORTIFY_SOURCE=3, as some toolchains build by default, before
   sonar/legacy/compiler.h, which sonar::legacy forces in as into a port's game units. */
#include <stddef.h>
#include <string.h>

int sl_test_legacy_fortify_c(void);

/* A name the game copies past, into the bytes after it, as the console did. */
struct sl_test_fortify_mail {
    char name[4];
    char rest[8];
};

static struct sl_test_fortify_mail sl_test_fortify_mail_box;

__attribute__((noinline)) static void sl_test_fortify_fill(struct sl_test_fortify_mail* mail, const char* name,
                                                           size_t count) {
    strncpy(mail->name, name, count);
}

int sl_test_legacy_fortify_c(void) {
    /* Read at run time, so the compiler checks the copy then, not at build time. */
    volatile size_t count = 6;
    sl_test_fortify_fill(&sl_test_fortify_mail_box, "abcdef", count);
    if (memcmp(sl_test_fortify_mail_box.name, "abcd", 4) != 0 || sl_test_fortify_mail_box.rest[0] != 'e' ||
        sl_test_fortify_mail_box.rest[1] != 'f' || sl_test_fortify_mail_box.rest[2] != 0)
        return 1;
    return 0;
}
