// SPDX-License-Identifier: GPL-3.0-or-later
/* The port's structures for schema_walk.schema, which tools_schema walks (schema_walk_test.cpp): each ptr member a
   pointer, pointer-wide on any host, holding a host offset until the test relocates it. C, because the converters and
   visitors build as C and as C++. */
#ifndef SONAR_TEST_SCHEMA_WALK_H
#define SONAR_TEST_SCHEMA_WALK_H

#include <stdint.h>

typedef struct walk_leaf {
    uint32_t id;
    uint16_t value;
} walk_leaf;

typedef struct walk_node {
    uint32_t id;
    struct walk_node* next;
    walk_leaf* leaf;
    const char* name;
    void* owner;
} walk_node;

typedef struct walk_counts {
    uint16_t count;
    walk_leaf* items;
    uint16_t* pair;
    uint8_t* bytes;
    uint32_t* rest;
    void* raw;
} walk_counts;

typedef struct walk_link {
    int16_t id;
    uint16_t value;
    uint8_t last;
    uint8_t kind;
} walk_link;

typedef struct walk_lists {
    walk_link* links;
    walk_link* flagged;
    uint16_t* words;
    walk_leaf** table;
} walk_lists;

typedef struct walk_deep {
    uint32_t n;
    uint32_t*** grid;
} walk_deep;

typedef struct walk_little {
    uint16_t count;
    uint16_t* values;
    walk_leaf* more;
} walk_little;

typedef struct walk_shape {
    uint8_t kind;
    union {
        struct {
            walk_leaf* center;
            uint32_t radius;
        } circle;
        struct {
            uint32_t count;
            int16_t* points;
        } poly;
    } u;
} walk_shape;

typedef struct walk_pair {
    walk_leaf* first;
    walk_leaf* second;
} walk_pair;

typedef struct walk_holder {
    walk_leaf* slots[2];
    walk_pair pair;
    const char** names;
    uint32_t tag;
} walk_holder;

typedef struct walk_extents {
    walk_leaf* leaves;
    walk_node* nodes;
} walk_extents;

typedef struct walk_inside {
    walk_leaf* middle;
    uint16_t count;
    walk_leaf* all;
} walk_inside;

typedef struct walk_block {
    uint8_t bytes[16];
} walk_block;

typedef struct walk_blocks {
    uint32_t count;
    walk_block* blocks;
} walk_blocks;

#endif
