// SPDX-License-Identifier: GPL-3.0-or-later
/* Built by the package test with only the flags pkg-config gives for sonarlib, in a shared build: starts libsonar
   headless, checks that it is the version its headers name, and shuts it down. */
#include <sonar/sonar.h>
#include <sonar/version.h>

#include <stdio.h>
#include <string.h>

int main(void) {
    sl_init_desc init = {SL_SIZE(sl_init_desc)};
    init.app_name = "package-test-pkgconfig";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    if (sl_init(&init) != SL_OK) {
        fprintf(stderr, "package test: libsonar did not start\n");
        return 1;
    }
    const int failed = sl_get_version() != SL_VERSION || strcmp(sl_get_version_string(), SL_VERSION_STRING) != 0;
    if (failed)
        fprintf(stderr, "package test: libsonar is %s, its headers %s\n", sl_get_version_string(), SL_VERSION_STRING);
    sl_shutdown();
    return failed;
}
