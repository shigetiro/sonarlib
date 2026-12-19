// SPDX-License-Identifier: GPL-3.0-or-later
// MSL's string copies for the host (sonar/legacy/libc.h), written from the behavior the console's library has: each
// copies its bytes first to last, so a source after its destination in the same bytes moves as memmove would. No code
// of the console's.
#if defined(__GNUC__) || defined(__clang__)
#include <sonar/legacy/libc.h>
#endif

#include <cstddef>

extern "C" {

char* sl_legacy_strcpy(char* dst, const char* src) {
    char* q = dst;
    while ((*q++ = *src++) != '\0') {}
    return dst;
}

char* sl_legacy_strncpy(char* dst, const char* src, std::size_t n) {
    char* q = dst;
    for (; n > 0; --n)
        if ((*q++ = *src++) == '\0')
            break;
    // MSL's fills the rest of the n with zeros, as the standard's does.
    for (; n > 1; --n)
        *q++ = '\0';
    return dst;
}

char* sl_legacy_strcat(char* dst, const char* src) {
    char* q = dst;
    while (*q != '\0')
        ++q;
    while ((*q++ = *src++) != '\0') {}
    return dst;
}

char* sl_legacy_strncat(char* dst, const char* src, std::size_t n) {
    char* q = dst;
    while (*q != '\0')
        ++q;
    for (; n > 0 && *src != '\0'; --n)
        *q++ = *src++;
    *q = '\0';
    return dst;
}
}
