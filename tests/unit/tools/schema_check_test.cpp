// SPDX-License-Identifier: GPL-3.0-or-later
// sl-schema's coverage check: tools/schema/dwarf_check.py on schema_check.schema and its faults (schema_faults/)
// against schema_check.h's structures in this test's own DWARF, and sl-schema --describe of schema_test.schema against
// the description worked out by hand.
#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <cstdlib>
#include <string>

#ifndef SL_TEST_GDB
#error "SL_TEST_GDB must name gdb, with Python"
#endif
#ifndef SL_TEST_DWARF_CHECK
#error "SL_TEST_DWARF_CHECK must name tools/schema/dwarf_check.py"
#endif
#ifndef SL_TEST_SCHEMA_TOOL
#error "SL_TEST_SCHEMA_TOOL must name the sl-schema executable"
#endif
#ifndef SL_TEST_SELF
#error "SL_TEST_SELF must name this test's executable"
#endif
#ifndef SL_TEST_SCHEMA_DIR
#error "SL_TEST_SCHEMA_DIR must name tests/unit/tools"
#endif

using sonar::test::read_host_file;
using sonar::test::TempDir;

namespace {

std::string quoted(const std::string& text) { return "\"" + text + "\""; }

// sl-schema --describe of a schema in tests/unit/tools, into <tmp>/<name>.describe.
std::string describe(const TempDir& tmp, const std::string& schema, const std::string& name) {
    const std::string out = (tmp.path() / (name + ".describe")).string();
    const std::string command = quoted(SL_TEST_SCHEMA_TOOL) + " --describe " +
                                quoted(std::string(SL_TEST_SCHEMA_DIR) + "/" + schema) + " -o " + quoted(out);
    REQUIRE_EQ(std::system(command.c_str()), 0);
    return out;
}

struct Run {
    int status = 0;
    std::string out; // the check's standard output: its failures and the count of structures checked
};

// The check on this test's own file, as sonar_add_schema_check runs it, with `converts` as its PORT_CONVERTS.
Run check(const TempDir& tmp, const std::string& description, const std::string& converts = "") {
    const std::string out = tmp / "check.out";
    const std::string command = quoted(SL_TEST_GDB) + " -batch -nx -iex \"set debuginfod enabled off\" -x " +
                                quoted(SL_TEST_DWARF_CHECK) + " --args " + quoted(SL_TEST_SELF) + " " +
                                quoted(description) + " " + converts + " > " + quoted(out) + " 2> " +
                                quoted(tmp / "check.err");
    Run run;
    run.status = std::system(command.c_str());
    run.out = read_host_file(out);
    return run;
}

} // namespace

TEST_CASE("the check passes on a schema naming every member of its same structures") {
    TempDir tmp("pass");
    const Run run = check(tmp, describe(tmp, "schema_check.schema", "check"));
    CHECK_EQ(run.status, 0);
    CHECK_EQ(run.out, std::string("dwarf_check: 3 structures checked, 0 failures\n"));
}

TEST_CASE("each fault fails, naming its line and the C member") {
    const struct {
        const char* schema;
        const char* failure;
    } faults[] = {
        {"left_out", "line 12: check_record.mark: is named by no line"},
        {"unnamed_left_out", "line 12: check_record.delta: is named by no line"},
        {"width", "line 32: check_record.tail: element size 2 in C, 4 in the schema"},
        {"count", "line 31: check_record.values: [2] in C, [1] in the schema"},
        {"order", "line 28: check_record.high: does not follow low in C's bit-fields"},
        {"bit_width", "line 30: check_record.shape: 3 bits wide in C, 2 in the schema"},
        {"signed", "line 30: check_record.wide: signed in C, unsigned in the schema"},
        {"struct_type", "line 16: check_record.origin: is check_point in C, but the schema's Pair is check_pair"},
    };
    TempDir tmp("faults");
    for (const auto& fault : faults) {
        const Run run =
            check(tmp, describe(tmp, std::string("schema_faults/") + fault.schema + ".schema", fault.schema));
        CHECK(run.status != 0);
        CHECK_EQ(run.out, std::string(fault.failure) + "\ndwarf_check: 3 structures checked, 1 failure\n");
    }
}

TEST_CASE("PORT_CONVERTS skips a member the port converts, and fails on one the type does not have") {
    TempDir tmp("converts");
    const std::string left_out = describe(tmp, "schema_faults/left_out.schema", "left_out");
    const Run skipped = check(tmp, left_out, "check_record.mark");
    CHECK_EQ(skipped.status, 0);
    CHECK_EQ(skipped.out, std::string("dwarf_check: 3 structures checked, 0 failures\n"));

    const Run missing = check(tmp, describe(tmp, "schema_check.schema", "check"), "check_record.marks");
    CHECK(missing.status != 0);
    CHECK_EQ(missing.out, std::string("PORT_CONVERTS check_record.marks: the type has no such member\n"
                                      "dwarf_check: 3 structures checked, 1 failure\n"));
}

TEST_CASE("a schema with no same structure fails") {
    TempDir tmp("none_same");
    const std::string description = describe(tmp, "schema_faults/none_same.schema", "none_same");
    const Run run = check(tmp, description);
    CHECK(run.status != 0);
    CHECK_EQ(run.out, description + ": no structure is same, so none is checked\n"
                                    "dwarf_check: 0 structures checked, 1 failure\n");
}

TEST_CASE("sl-schema --describe writes schema_test.schema as worked out by hand") {
    TempDir tmp("describe");
    const std::string description = describe(tmp, "schema_test.schema", "schema_test");
    CHECK_EQ(read_host_file(description), read_host_file(std::string(SL_TEST_SCHEMA_DIR) + "/schema_test.describe"));
}
