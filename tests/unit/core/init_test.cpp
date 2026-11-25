// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fs.h>
#include <sonar/os.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

extern "C" int sl_test_c_headers(void);

TEST_CASE("public headers compile and work as C") { CHECK_EQ(sl_test_c_headers(), 0); }

TEST_CASE("init with defaults, once, then shutdown") {
    CHECK(!sl_is_initialized());
    CHECK_EQ(sl_init(nullptr), SL_OK);
    CHECK(sl_is_initialized());
    CHECK_EQ(sl_init(nullptr), SL_ERROR_ALREADY_INITIALIZED);
    sl_shutdown();
    CHECK(!sl_is_initialized());
    sl_shutdown();
}

TEST_CASE("shutdown stops the CPU model and the file system") {
    REQUIRE_EQ(sl_init(nullptr), SL_OK);
    sl_os_desc os{};
    os.deterministic = 1;
    REQUIRE_EQ(sl_os_start(&os), SL_OK);
    sl_fs_desc fs{};
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    sl_shutdown();
    CHECK(!sl_os_is_started());
    CHECK_EQ(sl_fs_init(&fs), SL_OK); // stopped, so it starts again
    sl_fs_shutdown();
}

TEST_CASE("init refuses headers from another API version") {
    sl_init_desc desc{};
    desc.api_version = ((SL_API_VERSION_MAJOR + 1) << 22);
    CHECK_EQ(sl_init(&desc), SL_ERROR_VERSION_MISMATCH);
    desc.api_version = (SL_API_VERSION_MAJOR << 22) | ((SL_API_VERSION_MINOR + 1) << 12);
    CHECK_EQ(sl_init(&desc), SL_ERROR_VERSION_MISMATCH);
    CHECK(!sl_is_initialized());
    desc.api_version = SL_API_VERSION;
    CHECK_EQ(sl_init(&desc), SL_OK);
    sl_shutdown();
}

TEST_CASE("results have descriptions") {
    CHECK_EQ(sl_result_string(SL_OK), "ok");
    CHECK_EQ(sl_result_string(SL_ERROR_OUT_OF_MEMORY), "out of memory");
    CHECK_EQ(sl_api_version(), uint32_t{SL_API_VERSION});
}
