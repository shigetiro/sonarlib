// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/kit.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

struct Trace {
    std::vector<std::string> events;
};

struct KitCtx {
    Trace* trace;
    const char* name;
};

void on_begin(void* user, sl_frame*) {
    auto* ctx = static_cast<KitCtx*>(user);
    ctx->trace->events.push_back(std::string("begin:") + ctx->name);
}

void on_end(void* user, sl_frame*) {
    auto* ctx = static_cast<KitCtx*>(user);
    ctx->trace->events.push_back(std::string("end:") + ctx->name);
}

void on_shutdown(void* user) {
    auto* ctx = static_cast<KitCtx*>(user);
    ctx->trace->events.push_back(std::string("shutdown:") + ctx->name);
}

size_t on_stats(void* user, char* buf, size_t buf_size) {
    auto* ctx = static_cast<KitCtx*>(user);
    int n = std::snprintf(buf, buf_size, "%s:ok", ctx->name);
    return n > 0 ? static_cast<size_t>(n) : 0;
}

} // namespace

TEST_CASE("kit registry: register, query, frame hooks, stats, and reverse shutdown") {
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    init.flags = SL_INIT_NO_LOG_FILE | SL_INIT_NO_CRASH_HANDLER;
    REQUIRE_EQ(sl_init(&init), SL_OK);

    Trace trace;
    KitCtx a{&trace, "first"};
    KitCtx b{&trace, "thirdparty.second"};

    sl_kit_desc desc_a{};
    desc_a.name = "first";
    desc_a.version = "1.0.0";
    desc_a.description = "Built-in test kit";
    desc_a.flags = SL_KIT_FLAG_RENDER;
    desc_a.user = &a;
    desc_a.on_frame_begin = on_begin;
    desc_a.on_frame_end = on_end;
    desc_a.on_shutdown = on_shutdown;
    desc_a.on_stats = on_stats;

    sl_kit_desc desc_b{};
    desc_b.name = "thirdparty.second";
    desc_b.version = "0.2.0";
    desc_b.description = "External third-party kit";
    desc_b.flags = SL_KIT_FLAG_RENDER | SL_KIT_FLAG_THIRD_PARTY;
    desc_b.user = &b;
    desc_b.on_frame_begin = on_begin;
    desc_b.on_frame_end = on_end;
    desc_b.on_shutdown = on_shutdown;

    CHECK_EQ(sl_kit_count(), 0u);
    CHECK_EQ(sl_kit_register(&desc_a), SL_OK);
    CHECK_EQ(sl_kit_register(&desc_a), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_kit_register(&desc_b), SL_OK);
    CHECK_EQ(sl_kit_count(), 2u);
    CHECK(sl_kit_is_registered("first"));
    CHECK(sl_kit_is_registered("thirdparty.second"));
    CHECK_EQ(sl_kit_get_user("first"), static_cast<void*>(&a));

    sl_kit_info info{};
    REQUIRE_EQ(sl_kit_get_info("thirdparty.second", &info), SL_OK);
    CHECK(std::strcmp(info.name, "thirdparty.second") == 0);
    CHECK(std::strcmp(info.version, "0.2.0") == 0);
    CHECK_EQ(info.flags, SL_KIT_FLAG_RENDER | SL_KIT_FLAG_THIRD_PARTY);
    CHECK_EQ(info.sonar_version, SL_VERSION);

    sl_kit_info list[4]{};
    uint32_t total = 0;
    REQUIRE_EQ(sl_kit_list(list, 4, &total), SL_OK);
    CHECK_EQ(total, 2u);
    CHECK(std::strcmp(list[0].name, "first") == 0);
    CHECK(std::strcmp(list[1].name, "thirdparty.second") == 0);

    char stats_buf[64]{};
    REQUIRE_EQ(sl_kit_format_stats("first", stats_buf, sizeof(stats_buf)), SL_OK);
    CHECK(std::strcmp(stats_buf, "first:ok") == 0);
    REQUIRE_EQ(sl_kit_format_stats("thirdparty.second", stats_buf, sizeof(stats_buf)), SL_OK);
    CHECK(stats_buf[0] == '\0');

    sl_kit_notify_frame_begin(nullptr);
    sl_kit_notify_frame_end(nullptr);
    REQUIRE_EQ(trace.events.size(), 4u);
    CHECK_EQ(trace.events[0], "begin:first");
    CHECK_EQ(trace.events[1], "begin:thirdparty.second");
    CHECK_EQ(trace.events[2], "end:thirdparty.second");
    CHECK_EQ(trace.events[3], "end:first");

    sl_shutdown();
    CHECK_EQ(sl_kit_count(), 0u);
    REQUIRE_EQ(trace.events.size(), 6u);
    CHECK_EQ(trace.events[4], "shutdown:thirdparty.second");
    CHECK_EQ(trace.events[5], "shutdown:first");
}

TEST_CASE("kit registry: rejects bad version, invalid names, and unknown flags") {
    sl_kit_desc desc{};
    desc.name = "bad_ver";
    CHECK_EQ(sl_kit_register_versioned(&desc, SL_MAKE_VERSION(99, 0, 0)), SL_ERROR_VERSION_MISMATCH);

    desc.name = "";
    CHECK_EQ(sl_kit_register(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.name = "bad name with spaces";
    CHECK_EQ(sl_kit_register(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.name = "bad_flags";
    desc.flags = 0x100u;
    CHECK_EQ(sl_kit_register(&desc), SL_ERROR_INVALID_ARGUMENT);

    desc.name = "temp_kit";
    desc.flags = SL_KIT_FLAG_THIRD_PARTY;
    REQUIRE_EQ(sl_kit_register(&desc), SL_OK);
    CHECK_EQ(sl_kit_unregister("temp_kit"), SL_OK);
    CHECK_EQ(sl_kit_unregister("temp_kit"), SL_ERROR_NOT_FOUND);
}
