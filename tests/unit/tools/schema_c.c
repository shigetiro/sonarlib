// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the converters sl-schema writes build as C, and a C port calls them through the generated header.
   Converts a structure of arrays and structures from its console bytes and back, pointers in, C bit-fields and an
   enum both ways, and a union. */
#include "schema_test.schema.h"

#include <string.h>

int sl_test_schema_c(void);

int sl_test_schema_c(void) {
    static const unsigned char console[TEST_ARRAYS_CONSOLE_SIZE] = {
        0x00, 0x01, 0x00, 0x02, 0x00, 0x03,             /* values */
        0x01, 0x02, 0x03, 0xFD, 0xFE, 0xFF,             /* grid */
        0x00, 0x01, 0xFF, 0xFF, 0x00, 0x02, 0xFF, 0xFE, /* points */
        0x00, 0x03, 0x00, 0x04, 0x00, 0x05, 0x00, 0x06, /* lines[0] */
        0x00, 0x07, 0x00, 0x08, 0x00, 0x09, 0x00, 0x0A, /* lines[1] */
        'B',  'e',  'a',  'c',  'h',  0x00, 0x00, 0x00, /* name */
        0x01, 0x02, 0x03, 0x04,                         /* tag */
        0x00, 0x00, 0x00, 0x00,                         /* padding */
    };
    test_arrays arrays;
    memset(&arrays, 0xCD, sizeof arrays);
    test_Arrays_from_console(&arrays, console);
    if (arrays.values[2] != 3 || arrays.grid[1][2] != -1 || arrays.points[1].y != -2 || arrays.lines[1][1].y != 10)
        return 1;
    if (memcmp(arrays.name, "Beach", 6) != 0 || arrays.tag[3] != 4 || arrays.unnamed != 0.0)
        return 2;
    unsigned char back[TEST_ARRAYS_CONSOLE_SIZE];
    if (!test_Arrays_to_console(back, &arrays) || memcmp(back, console, sizeof back) != 0)
        return 3;

    static const unsigned char console_pointers[TEST_POINTERS_CONSOLE_SIZE] = {
        0x00, 0x00, 0x00, 0x20, 0x00, 0x00, 0x00, 0x30, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00, 0x50,
    };
    test_pointers pointers;
    test_Pointers_from_console(&pointers, console_pointers);
    if ((uintptr_t)pointers.data != 0x20 || pointers.table != 0x30 || pointers.owner || pointers.count != 0x50)
        return 4;

    /* C bit-fields, signed and not, and an enum: high 5, delta -3, flag 1, shape 5, wide -2, index 0xBEEF. */
    static const unsigned char console_packed[TEST_PACKED_CONSOLE_SIZE] = {0xBD, 0x00, 0xDF, 0xFE,
                                                                           0xBE, 0xEF, 0x00, 0x00};
    test_packed packed;
    memset(&packed, 0xCD, sizeof packed);
    test_Packed_from_console(&packed, console_packed);
    if (packed.high != 5 || packed.delta != -3 || packed.flag != 1 || packed.shape != TEST_SHAPE_SQUARE ||
        packed.wide != -2 || packed.index != 0xBEEF)
        return 5;
    unsigned char back_packed[TEST_PACKED_CONSOLE_SIZE];
    if (!test_Packed_to_console(back_packed, &packed) || memcmp(back_packed, console_packed, sizeof back_packed) != 0)
        return 6;
    packed.delta = -16;
    packed.wide = 2047;
    memset(back_packed, 0xA5, sizeof back_packed);
    if (!test_Packed_update_console(back_packed, &packed) || back_packed[0] != 0xB0 || back_packed[1] != 0xA5 ||
        back_packed[2] != 0xD7 || back_packed[3] != 0xFF || back_packed[6] != 0xA5)
        return 7;

    /* A union a signed bits member decides: mode -1 reads an s16. */
    static const unsigned char console_choice[TEST_SIGNEDCHOICE_CONSOLE_SIZE] = {0xF3, 0x00, 0x00, 0x00,
                                                                                 0x12, 0x34, 0xFF, 0xFE};
    test_signed_choice choice;
    test_SignedChoice_from_console(&choice, console_choice);
    if (choice.mode != -1 || choice.flag != 3 || choice.u.value != -2)
        return 8;
    unsigned char back_choice[TEST_SIGNEDCHOICE_CONSOLE_SIZE];
    if (!test_SignedChoice_to_console(back_choice, &choice) || back_choice[0] != 0xF3 || back_choice[4] != 0 ||
        back_choice[6] != 0xFF || back_choice[7] != 0xFE)
        return 9;
    return 0;
}
