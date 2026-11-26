// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11 with sonar::legacy, declaring the runtime's names as a game's units do, not from its header. */
#include <stdint.h>
#include <string.h>

typedef uint32_t u32;

int sl_test_legacy_runtime_c(void);
void* __construct_array(void* array, void* ctor, void* dtor, u32 size, u32 n);
void __destroy_arr(void* array, void* dtor, u32 size, u32 n);
u32 __cvt_fp2unsigned(float value);
void __copy(void* to, const void* from, u32 size);

static int sl_test_made;

static void sl_test_ctor(void* object, int argument) {
    *(int*)object = argument;
    ++sl_test_made;
}

static void sl_test_dtor(void* object, int argument) {
    *(int*)object = argument;
    --sl_test_made;
}

int sl_test_legacy_runtime_c(void) {
    void (*ctor)(void*, int) = sl_test_ctor;
    void (*dtor)(void*, int) = sl_test_dtor;
    void* ctor_pointer;
    void* dtor_pointer;
    memcpy(&ctor_pointer, &ctor, sizeof ctor_pointer);
    memcpy(&dtor_pointer, &dtor, sizeof dtor_pointer);
    int array[3] = {0, 0, 0};
    if (__construct_array(array, ctor_pointer, dtor_pointer, sizeof array[0], 3) != array || sl_test_made != 3 ||
        array[2] != 1)
        return 1;
    __destroy_arr(array, dtor_pointer, sizeof array[0], 3);
    if (sl_test_made != 0 || array[0] != -1)
        return 2;
    if (__cvt_fp2unsigned(3000000000.0f) != 3000000000u || __cvt_fp2unsigned(-2.0f) != 0)
        return 3;
    char to[4] = {0};
    __copy(to, "abc", 4);
    if (strcmp(to, "abc") != 0)
        return 4;
    return 0;
}
