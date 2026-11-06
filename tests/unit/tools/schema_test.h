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

#endif
