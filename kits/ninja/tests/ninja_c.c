// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the kit's header must be valid C. */
#include <sonar/kit/ninja/ninja.h>

int sl_test_ninja_c(void);

int sl_test_ninja_c(void) {
    static const unsigned char data[12] = {'N', 'J', 'C', 'M', 4, 0, 0, 0, 1, 2, 3, 4};
    sl_ninja_chunk chunk;
    sl_ninja_buffer buffer = {data, sizeof data, 0x100};
    sl_ninja_source source = {SL_SIZE(sl_ninja_source), .memory = sl_ninja_buffer_memory, .user = &buffer};
    sl_ninja_object object;
    sl_ninja_node node = {.flags = SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL};
    sl_mat34 m;
    float s = 0.0f, c = 0.0f;
    if (!sl_ninja_find_chunk(data, sizeof data, "NJCM", &chunk) || chunk.size != 4 || chunk.next != 12)
        return 1;
    if (sl_ninja_read_object(&source, 0x100, &object) != SL_ERROR_NOT_FOUND)
        return 2;
    sl_ninja_node_transform(&node, NULL, NULL, &m);
    if (m.m[0][0] != 1.0f || m.m[1][1] != 1.0f || m.m[2][2] != 1.0f || m.m[0][3] != 0.0f)
        return 3;
    sl_ninja_sin_cos(0x4000, &s, &c);
    return s == 1.0f ? 0 : 4;
}
