// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the visitors and type descriptions sl-schema writes build as C, and a C port walks a region with
   sl_schema_walk and sl_schema_walk_gaps (sonar/import_walk.h) through them. Two nodes sharing a leaf, each pointer
   widened, then relocated. */
#include "schema_walk.schema.h"

#include <string.h>

int sl_test_schema_walk_c(void);

static int count_ptrs(void* user, const sl_schema_ptr* ptr) {
    (void)ptr;
    ++*(int*)user;
    return 1;
}

int sl_test_schema_walk_c(void) {
    static const unsigned char console[0x30] = {
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x00, /* A */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x28, /* A, B */
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x07, 0x00, 0x09, 0x00, 0x00, /* B, leaf */
    };
    static const uint32_t slots[] = {0x04, 0x08, 0x1C};

    walk_node node;
    walk_Node_from_console(&node, console);
    if (node.id != 1 || (uintptr_t)node.next != 0x14 || (uintptr_t)node.leaf != 0x28 || node.name || node.owner)
        return 1;
    int ptrs = 0;
    if (!walk_Node_visit(&node, count_ptrs, &ptrs) || ptrs != 4)
        return 2;

    sl_schema_target root;
    memset(&root, 0, sizeof root);
    root.kind = SL_SCHEMA_TARGET_STRUCT;
    root.type = &walk_Node_type;
    root.count.kind = SL_SCHEMA_COUNT_CONSTANT;
    root.count.value = 1;
    sl_schema_walk_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.console = console;
    desc.console_size = sizeof console;
    desc.slots = slots;
    desc.slot_count = sizeof slots / sizeof slots[0];
    desc.root_target = &root;
    desc.end_alignment = 4;
    sl_schema_walk_out out;
    if (sl_schema_walk(&desc, &out) != SL_SCHEMA_WALK_OK || out.slot_count != 3 || out.root != 0)
        return 3;
    if (out.host_size != 2 * sizeof(walk_node) + sizeof(walk_leaf))
        return 4;
    unsigned char* host = (unsigned char*)out.host;
    for (size_t i = 0; i < out.slot_count; ++i) {
        uintptr_t value;
        memcpy(&value, host + out.slots[i], sizeof value);
        value += (uintptr_t)host;
        memcpy(host + out.slots[i], &value, sizeof value);
    }
    const walk_node* a = (const walk_node*)(host + out.root);
    const walk_node* b = a->next;
    int bad = b != a + 1 || b->id != 2 || b->next || !a->leaf || a->leaf != b->leaf || a->leaf->id != 7 ||
              a->leaf->value != 9 || a->name || b->name || a->owner;
    sl_schema_walk_free(&out);
    if (bad)
        return 5;
    if (out.host || out.slots || out.slot_count)
        return 6;
    sl_schema_walk_gap* gaps = NULL;
    size_t gap_count = 1;
    if (sl_schema_walk_gaps(&desc, 0xDD, &out, &gaps, &gap_count) != SL_SCHEMA_WALK_OK || gaps || gap_count != 0)
        return 8;
    if (out.host_size != 2 * sizeof(walk_node) + sizeof(walk_leaf))
        return 9;
    sl_schema_walk_gaps_free(gaps, gap_count);
    sl_schema_walk_free(&out);
    /* A value past the last result has a description too. */
    if (strcmp(sl_schema_walk_result_string((sl_schema_walk_result)(SL_SCHEMA_WALK_GAP_EXTENT + 1)), "unknown result"))
        return 10;
    return strcmp(sl_schema_walk_result_string(SL_SCHEMA_WALK_OK), "ok") == 0 ? 0 : 7;
}
