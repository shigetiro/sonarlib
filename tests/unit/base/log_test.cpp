// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/log.h>

#include "sl_test.hpp"

#include <string>
#include <vector>

namespace {

struct Captured {
    sl_log_level level;
    std::string module;
    std::string message;
    int line;
};

void capture(void* user, const sl_log_record* record) {
    static_cast<std::vector<Captured>*>(user)->push_back(
        {record->level, record->module ? record->module : "", record->message, record->line});
}

struct Capture {
    std::vector<Captured> records;
    sl_log_sink sink{};
    Capture() {
        REQUIRE_EQ(sl_log_add_sink(capture, &records, &sink), SL_OK);
        sl_log_set_console(0);
    }
    ~Capture() {
        sl_log_remove_sink(sink);
        sl_log_set_console(1);
        sl_log_set_level(nullptr, SL_LOG_DEFAULT);
    }
};

} // namespace

TEST_CASE("records reach sinks formatted, with module and line") {
    Capture c;
    REQUIRE(c.sink.id != 0);
    SL_WARN("render", "pipeline %d took %s", 7, "long");
    REQUIRE_EQ(c.records.size(), size_t{1});
    CHECK_EQ(c.records[0].level, SL_LOG_WARN);
    CHECK_EQ(c.records[0].module.c_str(), "render");
    CHECK_EQ(c.records[0].message.c_str(), "pipeline 7 took long");
    CHECK(c.records[0].line > 0);
}

TEST_CASE("the default level filters, and SL_LOG_DEFAULT restores info") {
    Capture c;
    SL_DEBUG("os", "hidden");
    CHECK_EQ(c.records.size(), size_t{0});
    sl_log_set_level(nullptr, SL_LOG_TRACE);
    SL_TRACE("os", "shown");
    CHECK_EQ(c.records.size(), size_t{1});
    sl_log_set_level(nullptr, SL_LOG_DEFAULT);
    CHECK_EQ(sl_log_get_level(nullptr), SL_LOG_INFO);
}

TEST_CASE("module levels override the default in both directions") {
    Capture c;
    sl_log_set_level("audio", SL_LOG_ERROR);
    sl_log_set_level("input", SL_LOG_TRACE);
    SL_INFO("audio", "quiet");
    SL_TRACE("input", "loud");
    SL_INFO("render", "default");
    REQUIRE_EQ(c.records.size(), size_t{2});
    CHECK_EQ(c.records[0].module.c_str(), "input");
    CHECK_EQ(c.records[1].module.c_str(), "render");
    sl_log_set_level("audio", SL_LOG_DEFAULT);
    sl_log_set_level("input", SL_LOG_DEFAULT);
    CHECK_EQ(sl_log_get_level("audio"), SL_LOG_INFO);
    CHECK(!sl_log_is_enabled("input", SL_LOG_TRACE));
}

TEST_CASE("trailing newlines are trimmed and long messages truncate safely") {
    Capture c;
    SL_INFO("fs", "line\n\n");
    std::string longer(4000, 'x');
    SL_INFO("fs", "%s", longer.c_str());
    REQUIRE_EQ(c.records.size(), size_t{2});
    CHECK_EQ(c.records[0].message.c_str(), "line");
    CHECK_EQ(c.records[1].message.size(), size_t{1023});
}

TEST_CASE("off disables everything") {
    Capture c;
    sl_log_set_level(nullptr, SL_LOG_OFF);
    SL_ERROR("os", "nothing");
    CHECK_EQ(c.records.size(), size_t{0});
    CHECK(!sl_log_is_enabled(nullptr, SL_LOG_OFF));
}

TEST_CASE("sinks: handles, a full table and a removed handle") {
    std::vector<Captured> records;
    sl_log_sink none{};
    CHECK_EQ(sl_log_add_sink(nullptr, &records, &none), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_log_add_sink(capture, &records, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(none.id, 0u);
    sl_log_sink sinks[SL_LOG_MAX_SINKS]{};
    for (sl_log_sink& sink : sinks)
        REQUIRE_EQ(sl_log_add_sink(capture, &records, &sink), SL_OK);
    CHECK_EQ(sl_log_add_sink(capture, &records, &none), SL_ERROR_BUSY);
    sl_log_set_console(0);
    SL_WARN("test", "to all");
    CHECK_EQ(records.size(), size_t{SL_LOG_MAX_SINKS});
    for (sl_log_sink& sink : sinks)
        sl_log_remove_sink(sink);

    // A slot taken again gets a new id, so the old handle removes nothing.
    sl_log_sink again{};
    REQUIRE_EQ(sl_log_add_sink(capture, &records, &again), SL_OK);
    CHECK(again.id != sinks[0].id);
    sl_log_remove_sink(sinks[0]);
    sl_log_remove_sink(none);
    records.clear();
    SL_WARN("test", "to one");
    CHECK_EQ(records.size(), size_t{1});
    sl_log_remove_sink(again);
    sl_log_set_console(1);
}
