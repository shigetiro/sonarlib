// SPDX-License-Identifier: GPL-3.0-or-later
/* Runs a function, then ends by _Exit, or by _exit when its argument says so: a profile-generating build's run that
 * leaves by either must still write its counts (profile_exit_check.cmake). */
#define _POSIX_C_SOURCE 200809L
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int sl_probe_sum(int n) {
    int sum = 0;
    for (int i = 0; i < n; i++)
        sum += i;
    return sum;
}

int main(int argc, char** argv) {
    int code = sl_probe_sum(argc * 10) > 0 ? 0 : 1;
    if (argc > 1 && strcmp(argv[1], "_exit") == 0)
        _exit(code);
    _Exit(code);
}
