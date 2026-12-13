// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/kit/j3d/j3d.h>

int sl_test_j3d_c(void) {
    sl_j3d_desc desc = {SL_SIZE(sl_j3d_desc), .frame_width = 608, .frame_height = 448};
    return desc.frame_width == 608 ? 0 : 1;
}
