// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/sfd/sfd.h>
#include <sonar/fs.h>
#include <sonar/sonar.h>
#include "sl_test.hpp"

extern "C" int sl_test_sfd_c(void);

TEST_CASE("sfd.h compiles as C") { REQUIRE_EQ(sl_test_sfd_c(), 0); }

TEST_CASE("empty SFD playlist ends cleanly") {
    REQUIRE_EQ(sl_init(nullptr), SL_OK);
    sl_fs_desc fs{};
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    sl_sfd_player* p = sl_sfd_open(nullptr);
    if (p) {
        int32_t ended = 0;
        REQUIRE_EQ(sl_sfd_next_frame(p, nullptr, 0, 0, nullptr, nullptr, &ended), SL_OK);
        CHECK_EQ(ended, 1);
        CHECK_EQ(sl_sfd_queue(p, ""), SL_ERROR_INVALID_ARGUMENT);
        sl_sfd_close(p);
    }
    sl_shutdown();
}
