// SPDX-License-Identifier: GPL-3.0-or-later
/* A port's MSL rand.c, as the decompilation writes it: under sonar/legacy/libc.h it defines sl_legacy_rand and
   sl_legacy_srand. */
static unsigned long int next = 1;

int rand(void) {
    next = next * 1103515245 + 12345;
    return (next >> 16) & 0x7fff;
}

void srand(unsigned int seed) { next = seed; }
