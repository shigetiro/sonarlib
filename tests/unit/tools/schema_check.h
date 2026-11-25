// SPDX-License-Identifier: GPL-3.0-or-later
/* The port's structures for tools_schema_check (schema_check.schema), each laid out as the console does, which the
   schema's `same` asserts and tools/schema/dwarf_check.py checks member by member in the test's own DWARF. */
#ifndef SONAR_TEST_SCHEMA_CHECK_H
#define SONAR_TEST_SCHEMA_CHECK_H

#include <stdint.h>

typedef struct check_point {
    int16_t x, y;
} check_point;

typedef struct check_pair {
    uint16_t a, b;
} check_pair;

typedef struct check_record {
    uint16_t id;
    uint8_t kind;
    uint8_t level;
    check_point origin;
    union {
        check_pair pair;
        uint32_t word;
    } u;
    uint8_t name[4];
    struct {
        uint16_t count;
        int16_t delta;
    };
    union {
        struct {
            uint16_t lo, hi;
        } halves;
        uint32_t whole;
    } info;
    unsigned int high : 3;
    unsigned int low : 5;
    uint8_t mark;
    unsigned int flag : 1;
    unsigned int shape : 3;
    signed int wide : 12;
    int16_t values[2];
    uint16_t tail;
} check_record;

#endif
