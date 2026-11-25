// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fs.h>
#include <sonar/os.h>
#include <sonar/sonar.h>

#include "runtime/runtime.hpp"
#include "sl_test.hpp"

#include <cstdio>
#include <string>
#include <string_view>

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

TEST_CASE("init refuses an unknown flag and takes an app ID, or logs and drops an invalid one") {
    sl_init_desc desc{};
    desc.log_level = SL_LOG_OFF;
    desc.flags = SL_INIT_NO_LOG_FILE | 0x80u;
    CHECK_EQ(sl_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    CHECK(!sl_is_initialized());
    desc.flags = SL_INIT_NO_LOG_FILE;
    desc.app_id = "org.example.Test";
    REQUIRE_EQ(sl_init(&desc), SL_OK);
    sl_shutdown();
    desc.app_id = "not an id";
    REQUIRE_EQ(sl_init(&desc), SL_OK);
    sl_shutdown();
}

TEST_CASE("the app ID rule: dot-separated parts of letters, digits, '_' and '-', none empty or led by a digit") {
    using sonar::app_id_valid;
    CHECK(app_id_valid("org.example.Game"));
    CHECK(app_id_valid("io.github.some_one.Game-2"));
    CHECK(app_id_valid("a.b"));
    CHECK(!app_id_valid(""));
    CHECK(!app_id_valid("Game"));
    CHECK(!app_id_valid(".org.example"));
    CHECK(!app_id_valid("org.example."));
    CHECK(!app_id_valid("org..example"));
    CHECK(!app_id_valid("org.2example"));
    CHECK(!app_id_valid("org.exa mple"));
    CHECK(!app_id_valid("org.ex\xc3\xa4mple"));
    std::string longest = "a." + std::string(253, 'b');
    CHECK(app_id_valid(longest.c_str()));
    longest += 'b';
    CHECK(!app_id_valid(longest.c_str()));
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

TEST_CASE("versions pack in order and unpack") {
    CHECK_EQ(SL_MAKE_VERSION(1, 2, 3), (1u << 22) | (2u << 12) | 3u);
    CHECK_EQ(SL_VERSION_GET_MAJOR(SL_MAKE_VERSION(1023, 1023, 4095)), 1023u);
    CHECK_EQ(SL_VERSION_GET_MINOR(SL_MAKE_VERSION(1023, 1023, 4095)), 1023u);
    CHECK_EQ(SL_VERSION_GET_PATCH(SL_MAKE_VERSION(1023, 1023, 4095)), 4095u);
    CHECK(SL_MAKE_VERSION(0, 1, 4095) < SL_MAKE_VERSION(0, 2, 0));
    CHECK(SL_MAKE_VERSION(0, 1023, 0) < SL_MAKE_VERSION(1, 0, 0));
    CHECK(SL_VERSION_AT_LEAST(SL_VERSION_MAJOR, SL_VERSION_MINOR, SL_VERSION_PATCH));
    CHECK(!SL_VERSION_AT_LEAST(SL_VERSION_MAJOR + 1, 0, 0));
    char text[32];
    std::snprintf(text, sizeof text, "%u.%u.%u", unsigned{SL_VERSION_MAJOR}, unsigned{SL_VERSION_MINOR},
                  unsigned{SL_VERSION_PATCH});
    CHECK_EQ(std::string_view{SL_VERSION_STRING}, std::string_view{text});
}

TEST_CASE("the library reports the version it was built as") {
    CHECK_EQ(sl_get_version(), uint32_t{SL_VERSION});
    CHECK_EQ(std::string_view{sl_get_version_string()}, std::string_view{SL_VERSION_STRING});
}

TEST_CASE("the version rule: same major, same minor before 1.0, no newer minor from 1.0, any patch") {
    using sonar::version_compatible;
    CHECK(version_compatible(SL_MAKE_VERSION(0, 2, 0), SL_MAKE_VERSION(0, 2, 0)));
    CHECK(version_compatible(SL_MAKE_VERSION(0, 2, 7), SL_MAKE_VERSION(0, 2, 1)));
    CHECK(!version_compatible(SL_MAKE_VERSION(0, 1, 0), SL_MAKE_VERSION(0, 2, 0)));
    CHECK(!version_compatible(SL_MAKE_VERSION(0, 3, 0), SL_MAKE_VERSION(0, 2, 0)));
    CHECK(!version_compatible(SL_MAKE_VERSION(1, 0, 0), SL_MAKE_VERSION(0, 2, 0)));
    CHECK(version_compatible(SL_MAKE_VERSION(1, 0, 0), SL_MAKE_VERSION(1, 3, 0)));
    CHECK(version_compatible(SL_MAKE_VERSION(1, 3, 9), SL_MAKE_VERSION(1, 3, 0)));
    CHECK(!version_compatible(SL_MAKE_VERSION(1, 4, 0), SL_MAKE_VERSION(1, 3, 0)));
    CHECK(!version_compatible(SL_MAKE_VERSION(2, 0, 0), SL_MAKE_VERSION(1, 3, 0)));
    CHECK(!version_compatible(SL_MAKE_VERSION(1, 3, 0), SL_MAKE_VERSION(2, 3, 0)));
}

TEST_CASE("init refuses headers of an incompatible version, with or without a desc") {
    sl_init_desc desc{};
    desc.flags = SL_INIT_NO_LOG_FILE;
    desc.log_level = SL_LOG_OFF;
    CHECK_EQ(sl_init_versioned(&desc, SL_MAKE_VERSION(SL_VERSION_MAJOR + 1, 0, 0)), SL_ERROR_VERSION_MISMATCH);
    CHECK_EQ(sl_init_versioned(nullptr, SL_MAKE_VERSION(SL_VERSION_MAJOR + 1, 0, 0)), SL_ERROR_VERSION_MISMATCH);
    CHECK_EQ(sl_init_versioned(&desc, SL_MAKE_VERSION(SL_VERSION_MAJOR, SL_VERSION_MINOR + 1, 0)),
             SL_ERROR_VERSION_MISMATCH);
    CHECK(!sl_is_initialized());
    CHECK_EQ(sl_init_versioned(&desc, SL_MAKE_VERSION(SL_VERSION_MAJOR, SL_VERSION_MINOR, SL_VERSION_PATCH + 1)),
             SL_OK);
    sl_shutdown();
    CHECK_EQ(sl_init(&desc), SL_OK);
    sl_shutdown();
}

TEST_CASE("results have descriptions") {
    CHECK_EQ(sl_result_string(SL_OK), "ok");
    CHECK_EQ(sl_result_string(SL_ERROR_OUT_OF_MEMORY), "out of memory");
}
