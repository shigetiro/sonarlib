// sl-seam-audit (roadmap.md, M6 step 6h): its scan of each translation unit's own text and of the sources it
// includes, its policy's entries and errors, and its report, on files written below the build directory with a
// compile_commands.json of absolute and relative entries.
#include "audit.hpp"

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <string>
#include <vector>

using sonar::test::TempDir;
using sonar::test::write_host_file;

namespace {

struct Result {
    int status = -1;
    std::string out, err;
};

Result audit(const std::vector<std::string>& args) {
    std::vector<const char*> argv;
    for (const std::string& arg : args)
        argv.push_back(arg.c_str());
    Result r;
    r.status = sonar::seam_audit::run(static_cast<int>(argv.size()), argv.data(), r.out, r.err);
    return r;
}

// The policy's category and the entries every case shares: a transitional file, a directory of the SDK with a
// transitional file inside it, and the glue's directory.
const std::string policy_head = "# the port's seam\n"
                                "[category.GX]\n"
                                "names = \"GX\"\n"
                                "headers = \"dolphin/gx.h dolphin/gx/\"\n"
                                "\n"
                                "[file.a]\n"
                                "path = \"src/a.c\"\n"
                                "category = \"GX\"\n"
                                "kind = \"transitional\"\n"
                                "note = \"draws a quad\"\n"
                                "\n"
                                "[file.sdk]\n"
                                "path = \"sdk/\"\n"
                                "category = \"GX\"\n"
                                "kind = \"sdk\"\n"
                                "\n"
                                "[file.special]\n"
                                "path = \"sdk/gx/GXSpecial.c\"\n"
                                "category = \"GX\"\n"
                                "kind = \"transitional\"\n"
                                "\n"
                                "[file.glue]\n"
                                "path = \"glue/\"\n"
                                "category = \"GX\"\n"
                                "kind = \"glue\"\n";

const std::string c_entry = "\n[file.c]\npath = \"src/c.cpp\"\ncategory = \"GX\"\nkind = \"transitional\"\n";
const std::string b_entry = "\n[file.b]\npath = \"src/b.c\"\ncategory = \"GX\"\nkind = \"transitional\"\n";

// A JSON string's contents for a path.
std::string json_text(const std::string& path) {
    std::string out;
    for (char c : path) {
        if (c == '\\' || c == '"')
            out += '\\';
        out += c;
    }
    return out;
}

// The tree under root, a file outside it, and compile_commands.json naming them all.
struct Tree {
    TempDir dir;
    std::string root, policy, commands;

    explicit Tree(const char* name)
        : dir(name), root(dir / "root"), policy(dir / "policy.toml"), commands(dir / "compile_commands.json") {
        // Two calls, an include and a type name; a constant, a comment and a string that do not count.
        write_host_file(root + "/src/a.c", "#include <dolphin/gx.h>\n"
                                           "/* GXBegin( in a comment */\n"
                                           "void f(void) {\n"
                                           "    const char* s = \"GXEnd()\";\n"
                                           "    GXBegin(GX_QUADS, GX_VTXFMT0, 4); // GX_QUADS is no name\n"
                                           "    GXColor c = {0};\n"
                                           "    GXEnd ();\n"
                                           "}\n");
        // Uses nothing: constants, comments, literals and a header that only starts like the category's.
        write_host_file(root + "/src/b.c", "#include \"dolphin/gxsomething.h\"\n"
                                           "// GXSetFoo(1);\n"
                                           "int g = GX_TRUE; char k = 'G'; const char* t = \"GXColor\";\n"
                                           "int sGXNotOne;\n");
        // A digit separator and a raw string over two lines, then a type name on line 2.
        write_host_file(root + "/src/c.cpp", "int n = 1'000; const char* r = R\"x(GXBegin()\n"
                                             ")x\"; GXColor c;\n");
        // An SDK unit, under the directory entry; a transitional one under the longer path; a glue file.
        write_host_file(root + "/sdk/gx/GXInit.c", "void GXInit(void) { GXSetCopyClear(); }\n");
        write_host_file(root + "/sdk/gx/GXSpecial.c", "void GXSpecial(void) {\n    GXSetFoo(1);\n}\n");
        write_host_file(root + "/glue/x.c", "#include \"dolphin/gx/GXStruct.h\"\n");
        write_host_file(dir / "outside/o.c", "void o(void) { GXBegin(); }\n");
        // src/a.c is named twice: absolute, then relative to root with an escaped '/'.
        write_host_file(commands, "[\n"
                                  "  {\"directory\": \"" +
                                      json_text(root) + "\", \"file\": \"" + json_text(root) +
                                      "/src/a.c\", \"arguments\": [\"cc\", \"-c\"], \"output\": \"a.o\"},\n"
                                      "  {\"directory\": \"" +
                                      json_text(root) +
                                      "\", \"file\": \"src\\/a.c\", \"x\": [1, -2.5e3, true, false, null, "
                                      "{\"y\": \"\\u0041\\n\\ud83d\\ude00\"}]},\n"
                                      "  {\"directory\": \"" +
                                      json_text(root) +
                                      "/src\", \"file\": \"b.c\"},\n"
                                      "  {\"directory\": \"" +
                                      json_text(root) +
                                      "\", \"file\": \"src/c.cpp\"},\n"
                                      "  {\"directory\": \"" +
                                      json_text(root) +
                                      "/glue\", \"file\": \"../sdk/gx/GXInit.c\"},\n"
                                      "  {\"directory\": \"/\", \"file\": \"" +
                                      json_text(root) +
                                      "/sdk/gx/GXSpecial.c\"},\n"
                                      "  {\"directory\": \"" +
                                      json_text(root) +
                                      "\", \"file\": \"glue/x.c\"},\n"
                                      "  {\"directory\": \"" +
                                      json_text(root) +
                                      "\", \"file\": \"../outside/o.c\"}\n"
                                      "]\n");
    }

    Result run(const std::string& policy_text) const {
        write_host_file(policy, policy_text);
        return audit({"--policy", policy, "--commands", commands, "--root", root});
    }
};

} // namespace

TEST_CASE("seam audit: an unlisted use is reported at its first line, and the counts are the files'") {
    const Tree tree("unlisted");
    const Result r = tree.run(policy_head);
    // a.c: GXBegin and GXEnd are calls, GXColor a name. GXSpecial.c: its definition and GXSetFoo are calls.
    // GXInit.c is the SDK's, x.c the glue's (by include), b.c uses nothing, o.c is outside the root and a.c counts
    // once. c.cpp's first use is GXColor on line 2: its raw string's GXBegin does not count.
    CHECK_EQ(r.out, std::string("unlisted src/c.cpp:2 GXColor\n"
                                "seam GX transitional 2 calls 4 sdk 1 glue 1 unlisted 1 stale 0 skipped 1\n"));
    CHECK_EQ(r.err, std::string());
    CHECK_EQ(r.status, 1);
}

TEST_CASE("seam audit: a listed tree passes, and a transitional entry with no use is stale") {
    const Tree tree("stale");
    Result r = tree.run(policy_head + c_entry);
    CHECK_EQ(r.out, std::string("seam GX transitional 3 calls 4 sdk 1 glue 1 unlisted 0 stale 0 skipped 1\n"));
    CHECK_EQ(r.status, 0);

    // b.c names GX only in comments, literals and constants.
    r = tree.run(policy_head + c_entry + b_entry);
    CHECK_EQ(r.out, std::string("stale b src/b.c\n"
                                "seam GX transitional 3 calls 4 sdk 1 glue 1 unlisted 0 stale 1 skipped 1\n"));
    CHECK_EQ(r.status, 1);

    // An entry for a file the build does not compile is stale too.
    r = tree.run(policy_head + c_entry +
                 "\n[file.gone]\npath = \"src/gone.c\"\ncategory = \"GX\"\nkind = \"transitional\"\n");
    CHECK_EQ(r.out, std::string("stale gone src/gone.c\n"
                                "seam GX transitional 3 calls 4 sdk 1 glue 1 unlisted 0 stale 1 skipped 1\n"));
    CHECK_EQ(r.status, 1);
}

TEST_CASE("seam audit: an include alone uses the category, and the longest path decides") {
    const Tree tree("include");
    // With the glue's directory entry gone, x.c's include is unlisted at line 1.
    std::string policy = policy_head + c_entry;
    policy.erase(policy.find("[file.glue]"), std::string("[file.glue]\npath = \"glue/\"\ncategory = \"GX\"\n"
                                                         "kind = \"glue\"\n")
                                                 .size());
    Result r = tree.run(policy);
    CHECK_EQ(r.out, std::string("unlisted glue/x.c:1 dolphin/gx/GXStruct.h\n"
                                "seam GX transitional 3 calls 4 sdk 1 glue 0 unlisted 1 stale 0 skipped 1\n"));
    CHECK_EQ(r.status, 1);

    // A longer directory entry under sdk/ takes GXInit.c from it, and the file entry still wins inside that.
    r = tree.run(policy_head + c_entry + "\n[file.sdk_gx]\npath = \"sdk/gx/\"\ncategory = \"GX\"\nkind = \"glue\"\n");
    CHECK_EQ(r.out, std::string("seam GX transitional 3 calls 4 sdk 0 glue 2 unlisted 0 stale 0 skipped 1\n"));
    CHECK_EQ(r.status, 0);
}

TEST_CASE("seam audit: a quoted include of a source is scanned as a file of its own, once") {
    const TempDir dir("included");
    const std::string root = dir / "root", policy = dir / "policy.toml", commands = dir / "compile_commands.json";
    // d.c uses nothing itself. It includes a listed source beside it, which includes an unlisted one; a source
    // found through -I; a header, which is not followed; a source found nowhere; and one outside the root.
    write_host_file(root + "/src/d.c", "#include \"d_main.c_inc\"\n"
                                       "#include \"e.cpp\"\n"
                                       "#include \"gxwrap.h\"\n"
                                       "#include \"nowhere.c\"\n"
                                       "#include \"../../outside/f.c\"\n"
                                       "void d(void) {}\n");
    write_host_file(root + "/src/d_main.c_inc", "#include \"deep.c\"\nvoid m(void) { GXBegin(); }\n");
    write_host_file(root + "/src/deep.c", "int deep;\n\nGXColor c;\n");
    write_host_file(root + "/src/gxwrap.h", "void w(void) { GXFlush(); }\n");
    write_host_file(root + "/inc/e.cpp", "void e(void) { GXEnd(); }\n");
    write_host_file(dir / "outside/f.c", "void f(void) { GXBegin(); }\n");
    // g.c includes e.cpp again, h.c, which -iquote finds before -I, and e2.cpp in a quoted directory with a blank.
    write_host_file(root + "/src/g.c", "#include \"e.cpp\"\n#include \"h.c\"\n#include \"e2.cpp\"\n");
    write_host_file(root + "/inc/h.c", "int h;\n");
    write_host_file(root + "/quote/h.c", "void h(void) { GXInit(); }\n");
    write_host_file(root + "/in c/e2.cpp", "void e2(void) { GXSetFoo(1); }\n");
    write_host_file(commands, "[\n"
                              "  {\"directory\": \"" +
                                  json_text(root) +
                                  "\", \"file\": \"src/d.c\", \"arguments\": [\"cc\", \"-I\", \"inc\", \"-c\", "
                                  "\"src/d.c\"]},\n"
                                  "  {\"directory\": \"" +
                                  json_text(root) +
                                  "\", \"file\": \"src/g.c\", \"command\": \"cc -Iinc -iquote quote "
                                  "-iquote\\\"in c\\\" -c src/g.c\"}\n"
                                  "]\n");
    const std::string listed =
        "[category.GX]\nnames = \"GX\"\nheaders = \"dolphin/gx.h\"\n"
        "[file.d_main]\npath = \"src/d_main.c_inc\"\ncategory = \"GX\"\nkind = \"transitional\"\n"
        "[file.e]\npath = \"inc/e.cpp\"\ncategory = \"GX\"\nkind = \"transitional\"\n"
        "[file.e2]\npath = \"in c/e2.cpp\"\ncategory = \"GX\"\nkind = \"transitional\"\n"
        "[file.h]\npath = \"quote/h.c\"\ncategory = \"GX\"\nkind = \"transitional\"\n";

    // deep.c is unlisted, at its own path and line. Each listed included file is neither unlisted nor stale; e.cpp
    // counts once though two units include it; nowhere.c and f.c are skipped.
    write_host_file(policy, listed);
    Result r = audit({"--policy", policy, "--commands", commands, "--root", root});
    CHECK_EQ(r.out, std::string("unlisted src/deep.c:3 GXColor\n"
                                "seam GX transitional 4 calls 4 sdk 0 glue 0 unlisted 1 stale 0 skipped 2\n"));
    CHECK_EQ(r.err, std::string());
    CHECK_EQ(r.status, 1);

    write_host_file(policy,
                    listed + "[file.deep]\npath = \"src/deep.c\"\ncategory = \"GX\"\nkind = \"transitional\"\n");
    r = audit({"--policy", policy, "--commands", commands, "--root", root});
    CHECK_EQ(r.out, std::string("seam GX transitional 5 calls 4 sdk 0 glue 0 unlisted 0 stale 0 skipped 2\n"));
    CHECK_EQ(r.status, 0);
}

TEST_CASE("seam audit: wrong arguments and inputs it cannot read or parse exit 2, naming the file and line") {
    const Tree tree("errors");
    // An unknown key, on line 7.
    Result r = tree.run("[category.GX]\nnames = \"GX\"\n\n[file.a]\npath = \"src/a.c\"\ncategory = \"GX\"\n"
                        "colour = \"red\"\n");
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find(tree.policy + ":7: unknown key file.a.colour") != std::string::npos);
    CHECK_EQ(r.out, std::string());

    r = tree.run("[category.GX]\nnames = \"GX\"\n[file.a]\npath = \"src/a.c\"\ncategory = \"GX\"\nkind = \"seam\"\n");
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find(tree.policy + ":6: unknown kind seam") != std::string::npos);

    r = tree.run("[stage]\nname = \"GX\"\n");
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find(":2: unknown key stage.name") != std::string::npos);

    // TOML outside the subset, such as an array.
    r = tree.run("[category.GX]\nnames = [\"GX\"]\n");
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find(tree.policy + ":2: ") != std::string::npos);

    // Malformed JSON: a comma before the object's end, on line 2.
    const std::string bad = tree.dir / "bad.json";
    write_host_file(bad, "[\n  {\"file\": \"a.c\",}\n]\n");
    write_host_file(tree.policy, policy_head);
    r = audit({"--policy", tree.policy, "--commands", bad, "--root", tree.root});
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find(bad + ":2: expected a member's name") != std::string::npos);
    write_host_file(bad, "[{\"file\": \"a.c\"}] x");
    r = audit({"--policy", tree.policy, "--commands", bad, "--root", tree.root});
    CHECK_EQ(r.status, 2);
    write_host_file(bad, "{\"file\": \"a.c\"}");
    r = audit({"--policy", tree.policy, "--commands", bad, "--root", tree.root});
    CHECK_EQ(r.status, 2);
    write_host_file(bad, "[{\"file\": \"a.c\\q\"}]");
    r = audit({"--policy", tree.policy, "--commands", bad, "--root", tree.root});
    CHECK_EQ(r.status, 2);

    // A file the build names that cannot be read.
    write_host_file(bad, "[{\"directory\": \"" + json_text(tree.root) + "\", \"file\": \"src/missing.c\"}]");
    r = audit({"--policy", tree.policy, "--commands", bad, "--root", tree.root});
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find("missing.c: cannot read the file") != std::string::npos);

    // Wrong arguments.
    CHECK_EQ(audit({"--policy", tree.policy, "--commands", tree.commands}).status, 2);
    CHECK_EQ(audit({"--policy", tree.policy, "--commands", tree.commands, "--root"}).status, 2);
    CHECK_EQ(audit({"--policy", tree.policy, "--policy", tree.policy, "--commands", tree.commands, "--root", tree.root})
                 .status,
             2);
    r = audit({"--verbose"});
    CHECK_EQ(r.status, 2);
    CHECK(r.err.find("usage: sl-seam-audit") != std::string::npos);
    CHECK_EQ(audit({"--policy", tree.dir / "none.toml", "--commands", tree.commands, "--root", tree.root}).status, 2);
}
