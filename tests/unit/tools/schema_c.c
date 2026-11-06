/* Compiled as C11: the converters sl-schema writes build as C, and a C port calls them through the generated header.
   Converts a structure of arrays and structures from its console bytes and back, and pointers in. */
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
    return 0;
}
