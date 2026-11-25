// SPDX-License-Identifier: GPL-3.0-or-later
/* The port's structures for tools_schema (schema_test.schema): laid out by the host's compiler, with members the
   schema does not name, which the converters leave 0. C, because the converters build as C and as C++. */
#ifndef SONAR_TEST_SCHEMA_TEST_H
#define SONAR_TEST_SCHEMA_TEST_H

#include <stdint.h>

typedef enum test_kind { TEST_KIND_NONE = 0, TEST_KIND_TREE = 0x8001 } test_kind;

typedef struct test_scalars {
    uint8_t a_u8;
    int8_t a_s8;
    uint16_t a_u16;
    int16_t a_s16;
    uint32_t a_u32;
    int32_t a_s32;
    uint64_t a_u64;
    int64_t a_s64;
    float a_f32;
    double a_f64;
    test_kind kind;
    uint32_t widened;
    int unnamed; /* the port's own */
} test_scalars;

typedef struct test_point {
    int16_t x, y;
} test_point;

typedef struct test_arrays {
    uint16_t values[3];
    int8_t grid[2][3];
    test_point points[2];
    test_point lines[2][2];
    uint8_t name[8];
    int8_t tag[4];
    double unnamed;
} test_arrays;

typedef struct test_bits {
    uint8_t kind;
    uint16_t count, index;
    uint8_t high, low;
    uint8_t top;
    uint64_t rest;
} test_bits;

typedef struct test_pointers {
    const void* data;
    uintptr_t table;
    void* owner;
    uint32_t count;
} test_pointers;

typedef struct test_node {
    void* unnamed;
    test_point origin;
    test_pointers links;
    test_bits flags;
    uint16_t id;
} test_node;

typedef struct test_paths {
    uint16_t id;
    struct {
        uint8_t a;
        int16_t b;
    } inner;
    union {
        struct {
            uint32_t used;
            uint16_t count;
        } chain;
        float ratio;
    } info;
} test_paths;

typedef struct test_memory {
    uint8_t kind;
    union {
        struct {
            uint16_t land_id;
            uint8_t name[4];
        } land;
        struct {
            uint32_t furniture;
        } island;
    } place;
} test_memory;

typedef struct test_choice {
    uint8_t kind;
    union {
        struct {
            uint16_t x, y;
        } point;
        uint32_t word;
        uint8_t raw[8];
    } u;
    uint16_t tail;
} test_choice;

typedef struct test_signed_choice {
    int8_t mode;
    uint8_t flag;
    union {
        int16_t value;
        uint8_t bytes[4];
        uint16_t halves[2];
    } u;
} test_signed_choice;

typedef struct test_quest_base {
    uint8_t kind, level;
} test_quest_base;

typedef struct test_quest {
    test_quest_base base;
    union {
        struct {
            uint16_t item;
        } deliver;
        struct {
            uint32_t target;
        } find;
        test_signed_choice nested;
    } info;
} test_quest;

typedef struct test_signed_bits {
    int8_t s3, s5, s1;
    int16_t s12;
    int32_t s32;
    int64_t s63, s64;
} test_signed_bits;

typedef enum test_shape { TEST_SHAPE_ROUND = 0, TEST_SHAPE_SQUARE = 5 } test_shape;

/* C bit-fields of the types C allows them, and an enum member. */
typedef struct test_packed {
    unsigned int high : 3;
    signed int delta : 5;
    unsigned int flag : 1;
    test_shape shape;
    signed int wide : 12;
    unsigned int index : 16;
} test_packed;

typedef union test_month_day {
    struct {
        uint8_t month, day;
    } md;
    uint16_t packed;
} test_month_day;

typedef struct test_calendar {
    test_month_day days[3];
    uint16_t year;
} test_calendar;

/* Laid out as the console does: the schema's `same` asserts it. */
typedef struct test_same {
    uint16_t id;
    uint8_t kind;
    uint8_t level;
    test_point origin;
    union {
        struct {
            uint16_t a, b;
        } pair;
        uint32_t word;
    } u;
    uint8_t name[4];
} test_same;

#endif
