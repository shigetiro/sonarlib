// SPDX-License-Identifier: GPL-3.0-or-later
// Dolphin's texture packs in the render module: the DDS reader, the folders a game's ID picks, the files indexed, the
// loads and their checks, and the replacements' delivery at each submit, through the null sink, from a user directory
// each case makes below the build directory.
#include "render/dds.hpp"

#include <sonar/dev/render.h>
#include <sonar/log.h>
#include <sonar/fs.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "fs_test_util.hpp"
#include "sl_test.hpp"
#include "texture_pack_files.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using sonar::render::DdsLevels;
using sonar::render::read_dds;
using sonar::test::dds_fourcc;
using sonar::test::DdsFile;
using sonar::test::rgba_dds;
using sonar::test::rgba_texels;

// ---- The DDS reader --------------------------------------------------------------------------------------------

bool read(const std::string& file, bool first_only, DdsLevels* out, const char** why = nullptr) {
    return read_dds(reinterpret_cast<const uint8_t*>(file.data()), file.size(), first_only, out, why);
}

std::string bytes_of(const DdsLevels& levels) {
    return std::string(reinterpret_cast<const char*>(levels.bytes.data()), levels.bytes.size());
}

std::string blocks(size_t count, size_t bytes, uint8_t salt = 0) {
    std::string s(count * bytes, '\0');
    for (size_t i = 0; i < s.size(); ++i)
        s[i] = static_cast<char>(i * 7 + salt);
    return s;
}

DdsFile block_file(uint32_t width, uint32_t height, const char (&fourcc)[5], uint32_t dxgi = 0) {
    DdsFile f;
    f.width = width;
    f.height = height;
    f.fourcc = dds_fourcc(fourcc);
    f.dxgi = dxgi;
    return f;
}

TEST_CASE("texture packs: DDS files of each block format are read as they are") {
    struct Form {
        uint32_t fourcc, dxgi;
        sl_texture_format format;
        size_t block;
    };
    const Form forms[] = {{dds_fourcc("DXT1"), 0, SL_TEXTURE_BC1, 8},   {dds_fourcc("DXT3"), 0, SL_TEXTURE_BC2, 16},
                          {dds_fourcc("DXT5"), 0, SL_TEXTURE_BC3, 16},  {dds_fourcc("DX10"), 71, SL_TEXTURE_BC1, 8},
                          {dds_fourcc("DX10"), 74, SL_TEXTURE_BC2, 16}, {dds_fourcc("DX10"), 77, SL_TEXTURE_BC3, 16},
                          {dds_fourcc("DX10"), 98, SL_TEXTURE_BC7, 16}};
    for (const Form& form : forms) {
        DdsFile f = block_file(8, 8, "DXT1");
        f.fourcc = form.fourcc;
        f.dxgi = form.dxgi;
        f.mips = 4; // 8 x 8, 4 x 4, 2 x 2 and 1 x 1: 4, 1, 1 and 1 blocks
        f.texels = blocks(7, form.block, static_cast<uint8_t>(form.dxgi));
        DdsLevels levels;
        REQUIRE(read(f.bytes(), false, &levels));
        CHECK_EQ(levels.format, form.format);
        CHECK_EQ(levels.width, 8u);
        CHECK_EQ(levels.height, 8u);
        CHECK_EQ(levels.count, 4u);
        CHECK_EQ(levels.read, 4u);
        CHECK(bytes_of(levels) == f.texels);
    }
}

TEST_CASE("texture packs: DDS files of 8-bit RGB layouts become RGBA8") {
    struct Layout {
        uint32_t flags, bits, r, g, b, a;
        std::string in, out; // two texels
    };
    const Layout layouts[] = {
        // A8R8G8B8 and X8R8G8B8: B, G, R, A in memory.
        {0x41, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0xff000000, "\x01\x02\x03\x04\x05\x06\x07\x08",
         "\x03\x02\x01\x04\x07\x06\x05\x08"},
        {0x40, 32, 0x00ff0000, 0x0000ff00, 0x000000ff, 0, "\x01\x02\x03\x04\x05\x06\x07\x08",
         "\x03\x02\x01\xff\x07\x06\x05\xff"},
        // X8B8G8R8 and A8B8G8R8: R, G, B, A.
        {0x40, 32, 0x000000ff, 0x0000ff00, 0x00ff0000, 0, "\x01\x02\x03\x04\x05\x06\x07\x08",
         "\x01\x02\x03\xff\x05\x06\x07\xff"},
        {0x41, 32, 0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000, "\x01\x02\x03\x04\x05\x06\x07\x08",
         "\x01\x02\x03\x04\x05\x06\x07\x08"},
        // R8G8B8: B, G, R, three bytes a texel.
        {0x40, 24, 0x00ff0000, 0x0000ff00, 0x000000ff, 0, "\x01\x02\x03\x04\x05\x06",
         "\x03\x02\x01\xff\x06\x05\x04\xff"},
    };
    for (const Layout& l : layouts) {
        DdsFile f;
        f.width = 2;
        f.height = 1;
        f.pf_flags = l.flags;
        f.bits = l.bits;
        f.r = l.r;
        f.g = l.g;
        f.b = l.b;
        f.a = l.a;
        f.texels = l.in;
        DdsLevels levels;
        REQUIRE(read(f.bytes(), false, &levels));
        CHECK_EQ(levels.format, SL_TEXTURE_RGBA8);
        CHECK_EQ(levels.count, 1u);
        CHECK(bytes_of(levels) == l.out);
    }

    // Another layout, R5G6B5, is refused.
    DdsFile f;
    f.width = 2;
    f.height = 1;
    f.pf_flags = 0x40;
    f.bits = 16;
    f.r = 0xf800;
    f.g = 0x07e0;
    f.b = 0x001f;
    f.a = 0;
    f.texels = "\x01\x02\x03\x04";
    DdsLevels levels;
    const char* why = nullptr;
    CHECK(!read(f.bytes(), false, &levels, &why));
    CHECK(why && std::strstr(why, "8-bit RGB"));
}

TEST_CASE("texture packs: a DDS file's pitch, its levels past 1 x 1, a short level and _mip files' first level") {
    // A pitch with the linear-size flag pads the first level's rows, which come back packed.
    DdsFile f;
    f.width = 2;
    f.height = 2;
    f.flags |= 0x8 | 0x80000;
    f.pitch = 12;
    f.texels = std::string("\x01\x02\x03\x04\x05\x06\x07\x08pad.", 12) +
               std::string("\x11\x12\x13\x14\x15\x16\x17\x18pad.", 12);
    DdsLevels levels;
    REQUIRE(read(f.bytes(), false, &levels));
    CHECK(bytes_of(levels) == std::string("\x01\x02\x03\x04\x05\x06\x07\x08\x11\x12\x13\x14\x15\x16\x17\x18", 16));
    f.pitch = 4; // shorter than a row of 8 bytes
    const char* why = nullptr;
    CHECK(!read(f.bytes(), false, &levels, &why));
    CHECK(why && std::strstr(why, "pitch"));

    // Levels past the first 1 x 1, which Dolphin reads and drops, count in read alone.
    DdsFile past = block_file(4, 4, "DXT1");
    past.mips = 5; // 4 x 4, 2 x 2, 1 x 1, then two more
    past.texels = blocks(5, 8);
    REQUIRE(read(past.bytes(), false, &levels));
    CHECK_EQ(levels.count, 3u);
    CHECK_EQ(levels.read, 5u);
    CHECK_EQ(levels.bytes.size(), 24u);
    past.texels = blocks(4, 8);
    REQUIRE(read(past.bytes(), false, &levels));
    CHECK_EQ(levels.count, 3u);
    CHECK_EQ(levels.read, 4u);

    // A level the file is too short for ends them.
    DdsFile short_levels = block_file(8, 8, "DXT1");
    short_levels.mips = 4;
    short_levels.texels = blocks(5, 8); // the 8 x 8 level and the 4 x 4
    REQUIRE(read(short_levels.bytes(), false, &levels));
    CHECK_EQ(levels.count, 2u);
    CHECK(bytes_of(levels) == short_levels.texels);

    // A _mip<N> file's first level is of any sides, and alone.
    DdsFile odd = block_file(6, 6, "DXT1");
    odd.mips = 3;
    odd.texels = blocks(4 + 1 + 1, 8);
    CHECK(!read(odd.bytes(), false, &levels, &why));
    CHECK(why && std::strstr(why, "whole blocks"));
    REQUIRE(read(odd.bytes(), true, &levels));
    CHECK_EQ(levels.count, 1u);
    CHECK_EQ(levels.width, 6u);
    CHECK_EQ(levels.bytes.size(), 32u);
}

TEST_CASE("texture packs: DDS files Dolphin refuses are refused") {
    const auto refused = [](const std::string& file, const char* reason) {
        DdsLevels levels;
        const char* why = nullptr;
        CHECK(!read(file, false, &levels, &why));
        CHECK(why && std::strstr(why, reason));
        CHECK(levels.bytes.empty());
    };
    const std::string good = rgba_dds(4, 4);
    refused(good.substr(0, 100), "not a DDS file");
    refused("XDDS" + good.substr(4), "not a DDS file");
    DdsFile f;
    f.texels = rgba_texels(4, 4);
    f.header_size = 100;
    refused(f.bytes(), "incomplete");
    f.header_size = 124;
    f.flags = 0x1006; // no caps
    refused(f.bytes(), "incomplete");
    f.flags = 0x1007 | 0x800000;
    refused(f.bytes(), "3D");
    f.flags = 0x1007;
    f.width = 0;
    refused(f.bytes(), "no width or height");
    f.width = 4;
    f.caps2 = 0x200;
    refused(f.bytes(), "one 2D texture");
    DdsFile cube = block_file(4, 4, "DXT1");
    cube.caps2 = 0x200;
    cube.texels = blocks(6, 8);
    refused(cube.bytes(), "one 2D texture");
    DdsFile array = block_file(4, 4, "DX10", 98);
    array.array_size = 2;
    array.texels = blocks(2, 16);
    refused(array.bytes(), "one 2D texture");
    DdsFile ati2 = block_file(4, 4, "ATI2");
    ati2.texels = blocks(1, 16);
    refused(ati2.bytes(), "not BC1, BC2, BC3 or BC7");
    DdsFile bc6 = block_file(4, 4, "DX10", 95);
    bc6.texels = blocks(1, 16);
    refused(bc6.bytes(), "not BC1, BC2, BC3 or BC7");
    DdsFile empty = block_file(4, 4, "DXT1");
    refused(empty.bytes(), "no texels");
    DdsFile short_first = block_file(8, 8, "DXT1");
    short_first.texels = blocks(3, 8);
    refused(short_first.bytes(), "shorter than its first level");
}

// ---- Packs in a user directory ---------------------------------------------------------------------------------

// The render module's texture pack lines, as the log gives them.
struct Lines {
    std::mutex mutex;
    std::vector<std::string> lines;

    static void sink(void* user, const sl_log_record* record) {
        auto& self = *static_cast<Lines*>(user);
        if (std::strcmp(record->module, "render") != 0 || std::strncmp(record->message, "texture packs", 13) != 0)
            return;
        std::lock_guard lock(self.mutex);
        self.lines.emplace_back(record->message);
    }
    void clear() {
        std::lock_guard lock(mutex);
        lines.clear();
    }
    bool has(std::string_view text) {
        std::lock_guard lock(mutex);
        for (const std::string& line : lines)
            if (line.find(text) != std::string::npos)
                return true;
        return false;
    }
};

sl_render_stats stats() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s;
}

// sl_init with a game's ID, the file system with a user directory below the build directory, and the null sink's
// render module, for one case; sl_shutdown at its end.
class Packs {
  public:
    Packs(const char* name, const char* game_id) : dir_(name) {
        sl_init_desc init{};
        init.app_name = "texture-pack-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        init.game_id = game_id;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        const std::string root = dir_.str();
        sl_fs_desc fs{};
        fs.user_root = root.c_str();
        fs.io_threads = 1;
        REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
        sl_log_set_console(0);
        sl_log_set_level("render", SL_LOG_INFO);
        REQUIRE_EQ(sl_log_add_sink(&Lines::sink, &lines, &sink_), SL_OK);
        REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    }
    ~Packs() {
        sl_shutdown();
        sl_log_remove_sink(sink_);
        sl_log_set_level("render", SL_LOG_DEFAULT);
        sl_log_set_console(1);
    }
    Packs(const Packs&) = delete;
    Packs& operator=(const Packs&) = delete;

    // Writes a file below user:textures.
    void file(const std::string& path, const std::string& bytes) const {
        sonar::test::write_host_file(dir_ / ("textures/" + path).c_str(), bytes);
    }
    void remove(const std::string& path) const { std::filesystem::remove(dir_ / ("textures/" + path).c_str()); }

    // Turns packs on and waits for the index: whether a pack is in use.
    bool on() {
        REQUIRE_EQ(sl_render_set_texture_packs(1), SL_OK);
        static const char* const ends[] = {"indexed for", "holds no pack of", "hold no texture", "gave no ID"};
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        for (;;) {
            for (const char* end : ends)
                if (lines.has(end))
                    return sl_texture_get_pack_generation() != 0;
            REQUIRE(std::chrono::steady_clock::now() < deadline);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    Lines lines;

  private:
    sonar::test::TempDir dir_;
    sl_log_sink sink_{};
};

uint64_t find(const char* name) {
    const char* names[1] = {name};
    return sl_texture_pack_find(names, 1);
}

// A width x height RGBA8 texture made with the pack's entry for name.
sl_texture make(const char* name, uint32_t width = 4, uint32_t height = 4) {
    static std::string texels;
    texels = rgba_texels(width, height);
    sl_texture_desc desc{};
    desc.width = width;
    desc.height = height;
    desc.format = SL_TEXTURE_RGBA8;
    desc.data = texels.data();
    desc.pack = name ? find(name) : 0;
    const sl_texture t = sl_texture_create(&desc);
    REQUIRE(t.id != 0);
    return t;
}

void submit() {
    sl_frame* f = sl_frame_begin();
    REQUIRE(f);
    REQUIRE_EQ(sl_frame_submit(f), SL_OK);
}

// Submits frames until done(stats) holds; false after 10 seconds.
template <typename Done>
bool submit_until(Done done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
        submit();
        if (done(stats()))
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

TEST_CASE("texture packs: the ID's folder, else its first three characters', and the folders a marker names") {
    {
        Packs packs("texture_pack_folders", "GAFE01");
        packs.file("GAFE01/tex1_a_6.dds", "a");
        packs.file("GAF/tex1_b_6.dds", "b"); // the ID's folder is there
        packs.file("Mine/deep/er/GAFE01.txt", "");
        packs.file("Mine/tex1_c_6.dds", "c");
        packs.file("Ours/GAF.txt", "");
        packs.file("Ours/x/tex1_d_6.dds", "d");
        packs.file("All/all.txt", "");
        packs.file("All/tex1_e_6.dds", "e");
        packs.file("Theirs/GAFP01.txt", "");
        packs.file("Theirs/tex1_f_6.dds", "f");
        packs.file("GAFE01.txt", ""); // in the root: it names no folder
        packs.file("Loose/tex1_g_6.dds", "g");
        REQUIRE(packs.on());
        for (const char* name : {"tex1_a_6", "tex1_c_6", "tex1_d_6", "tex1_e_6"})
            CHECK(find(name) != 0);
        for (const char* name : {"tex1_b_6", "tex1_f_6", "tex1_g_6"})
            CHECK_EQ(find(name), 0u);
        CHECK_EQ(stats().pack_files, 4u);
        CHECK(packs.lines.has("user:textures/GAFE01 is in use"));
        CHECK(packs.lines.has("user:textures/Mine is in use"));
        CHECK((find("tex1_a_6") >> 32) == sl_texture_get_pack_generation());
    }
    {
        Packs packs("texture_pack_folders", "GAFE01");
        packs.file("GAF/tex1_b_6.dds", "b");
        REQUIRE(packs.on());
        CHECK(find("tex1_b_6") != 0);
    }
    {
        Packs packs("texture_pack_folders", nullptr);
        packs.file("GAF/tex1_b_6.dds", "b");
        packs.file("All/all.txt", "");
        packs.file("All/tex1_e_6.dds", "e");
        CHECK(!packs.on());
        CHECK(packs.lines.has("gave no ID"));
        CHECK_EQ(find("tex1_b_6"), 0u);
        CHECK_EQ(stats().pack_files, 0u);
    }
    {
        Packs packs("texture_pack_folders", "GALE01");
        packs.file("GAF/tex1_b_6.dds", "b");
        CHECK(!packs.on());
        CHECK(packs.lines.has("holds no pack of GALE01"));
    }
}

TEST_CASE("texture packs: tex1_ files at any depth, either extension in any case, _arb marked, a name's first file") {
    Packs packs("texture_pack_files", "GAFE01");
    packs.file("GAFE01/a/b/c/d/tex1_deep_1.dds", "x");
    packs.file("GAFE01/tex1_upper_8.PNG", "x");
    packs.file("GAFE01/tex1_mixed_14.DdS", "x");
    packs.file("GAFE01/tex1_plain.dds", "x");
    packs.file("GAFE01/tex1_v_arb_6.dds", "x");
    packs.file("GAFE01/notex_x_6.dds", "x");
    packs.file("GAFE01/Tex1_case_6.dds", "x");
    packs.file("GAFE01/tex1_bmp_6.bmp", "x");
    packs.file("GAFE01/tex1_txt_6.txt", "x");
    packs.file("GAFE01/a/tex1_r_6.dds", rgba_dds(8, 8));
    packs.file("GAFE01/b/tex1_r_6.dds", "not a DDS file");
    REQUIRE(packs.on());
    CHECK_EQ(stats().pack_files, 6u);
    CHECK_EQ((find("tex1_deep_1") >> 24) & 0xff, 1u);
    CHECK_EQ((find("tex1_upper_8") >> 24) & 0xff, 8u);
    CHECK_EQ((find("tex1_mixed_14") >> 24) & 0xff, 14u);
    CHECK_EQ((find("tex1_plain") >> 24) & 0xff, 255u);
    CHECK_EQ((find("tex1_v_6") >> 24) & 0xff, 6u);
    for (const char* name : {"tex1_v_arb_6", "notex_x_6", "Tex1_case_6", "tex1_bmp_6", "tex1_txt_6"})
        CHECK_EQ(find(name), 0u);
    CHECK(packs.lines.has("repeats names already indexed"));

    // The first of the names in order; the first file of a name, in its paths' byte order.
    const char* names[3] = {nullptr, "tex1_missing_6", "tex1_r_6"};
    CHECK_EQ(sl_texture_pack_find(names, 3), find("tex1_r_6"));
    CHECK_EQ(sl_texture_pack_find(nullptr, 3), 0u);
    make("tex1_r_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 1; }));
    CHECK_EQ(stats().pack_loads_refused, 0u);
}

TEST_CASE("texture packs: loads, their _mip files, and the files refused") {
    Packs packs("texture_pack_loads", "GAFE01");
    packs.file("GAFE01/tex1_ok_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mips_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mips_6_mip1.dds", rgba_dds(8, 8));
    packs.file("GAFE01/tex1_mips_6_mip2.dds", rgba_dds(4, 4));
    packs.file("GAFE01/tex1_mips_6_mip4.dds", rgba_dds(1, 1)); // after a gap: not read
    packs.file("GAFE01/tex1_drop_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_drop_6_mip1.dds", rgba_dds(8, 8));
    packs.file("GAFE01/tex1_drop_6_mip2.dds", rgba_dds(3, 3));
    packs.file("GAFE01/tex1_drop_6_mip3.dds", rgba_dds(2, 2));
    DdsFile bc1 = block_file(8, 8, "DXT1");
    bc1.texels = blocks(4, 8);
    packs.file("GAFE01/tex1_mixed_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mixed_6_mip1.dds", bc1.bytes());
    packs.file("GAFE01/tex1_bad_mip_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_bad_mip_6_mip1.dds", "not a DDS file");
    DdsFile short_bc1 = block_file(8, 8, "DXT1");
    short_bc1.texels = blocks(1, 8);
    packs.file("GAFE01/tex1_short_6.dds", short_bc1.bytes());
    DdsFile big;
    big.width = 16385;
    big.height = 1;
    big.texels = rgba_texels(16385, 1);
    packs.file("GAFE01/tex1_big_6.dds", big.bytes());
    packs.file("GAFE01/tex1_junk_6.dds", "not a DDS file");
    packs.file("GAFE01/tex1_junk_6.png", "not a PNG file");
    REQUIRE(packs.on());

    // One at a time, so each one's bytes in the cache show.
    uint64_t replaced = 0, refused = 0;
    const auto settle = [&](const char* name, bool ok) {
        make(name);
        ok ? ++replaced : ++refused;
        CHECK(submit_until([&](const sl_render_stats& s) {
            return s.pack_textures_replaced == replaced && s.pack_loads_refused == refused;
        }));
    };
    settle("tex1_ok_6", true);
    CHECK_EQ(stats().pack_cached_bytes, 16u * 16 * 4);
    settle("tex1_mips_6", true);
    CHECK_EQ(stats().pack_cached_bytes, 2 * 16u * 16 * 4 + 8 * 8 * 4 + 4 * 4 * 4);
    settle("tex1_drop_6", true);
    CHECK_EQ(stats().pack_cached_bytes, 3 * 16u * 16 * 4 + 2 * 8 * 8 * 4 + 4 * 4 * 4);
    CHECK(packs.lines.has("tex1_drop_6_mip2.dds is 3 x 3, not 4 x 4: it and those after it are dropped"));
    settle("tex1_mixed_6", false);
    CHECK(packs.lines.has("tex1_mixed_6.dds is not used: its levels' formats differ"));
    settle("tex1_bad_mip_6", false);
    CHECK(packs.lines.has("tex1_bad_mip_6.dds is not used: its level"));
    settle("tex1_short_6", false);
    CHECK(packs.lines.has("tex1_short_6.dds is not used: it is shorter than its first level"));
    settle("tex1_big_6", false);
    CHECK(packs.lines.has("tex1_big_6.dds is not used: it is 16385 x 1, larger than 16384"));
    // The DDS file is the first of its name: the PNG file is not looked at.
    settle("tex1_junk_6", false);
    CHECK(packs.lines.has("tex1_junk_6.dds is not used: not a DDS file"));
    CHECK(!packs.lines.has("tex1_junk_6.png"));
    CHECK(!packs.lines.has("tex1_ok_6.dds is 16 x 16"));

    const sl_render_stats s = stats();
    CHECK_EQ(s.pack_textures_made, 8u);
    CHECK_EQ(s.pack_textures_found, 8u);
    CHECK_EQ(s.pack_loads, 3u);
    CHECK_EQ(s.pack_loads_refused, 5u);
    CHECK_EQ(s.pack_textures_replaced, 3u);
}

TEST_CASE("texture packs: generated mipmaps give a replacement of one level the rest, on a worker") {
    Packs packs("texture_pack_levels", "GAFE01");
    packs.file("GAFE01/tex1_one_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mips_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mips_6_mip1.dds", rgba_dds(8, 8));
    DdsFile bc1 = block_file(8, 8, "DXT1");
    bc1.texels = blocks(4, 8);
    packs.file("GAFE01/tex1_bc1_6.dds", bc1.bytes());
    REQUIRE(packs.on());

    // The setting applies at a present, where the packs' generation changes so their replacements load again.
    const auto present = [] {
        submit();
        sl_resolved_frame r{};
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    };
    const uint64_t without = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_render_set_mipmaps(1), SL_OK);
    CHECK_EQ(sl_texture_get_pack_generation(), without);
    present();
    const uint64_t with = sl_texture_get_pack_generation();
    CHECK(with != 0);
    CHECK(with != without);

    // One level of RGBA8 gets every level down to 1 x 1; a file with its own levels is kept as it is; BC1 becomes BC7.
    // Those given levels are handed over again with them.
    uint64_t replaced = 0, leveled = 0, cached = 0;
    const auto settle = [&](const char* name, uint64_t bytes, bool levels) {
        make(name);
        ++replaced;
        leveled += levels ? 1 : 0;
        CHECK(submit_until([&](const sl_render_stats& s) {
            return s.pack_textures_replaced == replaced && s.pack_levels_replaced == leveled;
        }));
        cached += bytes;
        CHECK_EQ(stats().pack_cached_bytes, cached);
    };
    settle("tex1_one_6", (16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1) * 4, true);
    CHECK_EQ(stats().pack_mipmapped, 1u);
    settle("tex1_mips_6", (16 * 16 + 8 * 8) * 4, false);
    CHECK_EQ(stats().pack_mipmapped, 1u);
#if SONAR_TEST_BASISU
    settle("tex1_bc1_6", (4 + 1 + 1 + 1) * 16, true);
    const uint64_t expected_mipmapped = 2u;
#else
    settle("tex1_bc1_6", 4 * 8, false);
    const uint64_t expected_mipmapped = 1u;
#endif
    CHECK_EQ(stats().pack_mipmapped, expected_mipmapped);
    CHECK_EQ(stats().pack_loads_refused, 0u);
    CHECK_EQ(stats().mipmapped, 0u); // the null sink makes none for the game's own textures

    // Off: the generation changes again, and a replacement loads as its file holds it.
    REQUIRE_EQ(sl_render_set_mipmaps(0), SL_OK);
    present();
    CHECK(sl_texture_get_pack_generation() != with);
    CHECK(sl_texture_get_pack_generation() != 0);
    const uint64_t loads = stats().pack_loads;
    make("tex1_one_6");
    CHECK(submit_until([&](const sl_render_stats& s) { return s.pack_loads == loads + 1; }));
    CHECK_EQ(stats().pack_mipmapped, expected_mipmapped);
}

TEST_CASE("texture packs: a replacement of one level is handed over at its file's level first, then with the levels "
          "its worker made") {
    Packs packs("texture_pack_levels_follow", "GAFE01");
    packs.file("GAFE01/tex1_one_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mips_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_mips_6_mip1.dds", rgba_dds(8, 8));
    DdsFile bc1 = block_file(8, 8, "DXT1");
    bc1.texels = blocks(4, 8);
    packs.file("GAFE01/tex1_bc1_6.dds", bc1.bytes());
    packs.file("GAFE01/tex1_gone_6.dds", rgba_dds(16, 16));
    REQUIRE(packs.on());
    REQUIRE_EQ(sl_render_set_mipmaps(1), SL_OK);
    submit();
    sl_resolved_frame r{};
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);

    // RGBA8: its 16 x 16 at the submit that takes its load, its levels' job released only then; the chain at a
    // later one, which the cache then holds in its place.
    const uint64_t chain = (16 * 16 + 8 * 8 + 4 * 4 + 2 * 2 + 1) * 4;
    make("tex1_one_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 1; }));
    sl_render_stats now = stats();
    CHECK_EQ(now.pack_levels_replaced, 0u);
    CHECK_EQ(now.pack_mipmapped, 0u);
    CHECK_EQ(now.pack_cached_bytes, 16u * 16 * 4);
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_levels_replaced == 1; }));
    now = stats();
    CHECK_EQ(now.pack_mipmapped, 1u);
    CHECK(now.pack_levels_wait_frames >= 1);
    CHECK_EQ(now.pack_cached_bytes, chain);
    CHECK_EQ(now.pack_textures_replaced, 1u);

    // A texture of the same file made after: the chain at once, and no second hand-over.
    make("tex1_one_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 2; }));
    for (int i = 0; i < 4; ++i)
        submit();
    CHECK_EQ(stats().pack_levels_replaced, 1u);
    CHECK_EQ(stats().pack_mipmapped, 1u);

    // BC1: its 8 x 8's 32 bytes first, then the BC7 chain's 112 (when basisu is built).
    make("tex1_bc1_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 3; }));
    CHECK_EQ(stats().pack_cached_bytes, chain + 32);
#if SONAR_TEST_BASISU
    const uint64_t levels_after_bc1 = 2u;
    const uint64_t mipmapped_after_bc1 = 2u;
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_levels_replaced == 2; }));
    CHECK_EQ(stats().pack_cached_bytes, chain + (4 + 1 + 1 + 1) * 16);
    CHECK_EQ(stats().pack_mipmapped, 2u);
    uint64_t cached = chain + (4 + 1 + 1 + 1) * 16;
#else
    const uint64_t levels_after_bc1 = 1u;
    const uint64_t mipmapped_after_bc1 = 1u;
    for (int i = 0; i < 4; ++i)
        submit();
    uint64_t cached = chain + 32;
#endif

    // A file with levels of its own: handed over once.
    make("tex1_mips_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 4; }));
    for (int i = 0; i < 4; ++i)
        submit();
    cached += (16 * 16 + 8 * 8) * 4;
    CHECK_EQ(stats().pack_levels_replaced, levels_after_bc1);
    CHECK_EQ(stats().pack_cached_bytes, cached);

    // Released between its two hand-overs: its load still gets its levels, and it no second hand-over.
    const sl_texture gone = make("tex1_gone_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 5; }));
    sl_texture_release(gone);
    CHECK(submit_until([&](const sl_render_stats& s) { return s.pack_mipmapped == mipmapped_after_bc1 + 1; }));
    for (int i = 0; i < 4; ++i)
        submit();
    CHECK_EQ(stats().pack_levels_replaced, levels_after_bc1);
    CHECK_EQ(stats().pack_cached_bytes, cached + chain);
    CHECK_EQ(stats().pack_loads_refused, 0u);
}

#if SONAR_TEST_PNG
TEST_CASE("texture packs: PNG files, and _mip files of PNG") {
    Packs packs("texture_pack_png", "GAFE01");
    packs.file("GAFE01/tex1_png_6.png", sonar::test::rgba_png(8, 8, rgba_texels(8, 8)));
    packs.file("GAFE01/tex1_png_6_mip1.png", sonar::test::rgba_png(4, 4, rgba_texels(4, 4)));
    REQUIRE(packs.on());
    make("tex1_png_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 1; }));
    CHECK_EQ(stats().pack_cached_bytes, 8u * 8 * 4 + 4 * 4 * 4);
    CHECK_EQ(stats().pack_loads_refused, 0u);
}
#endif

TEST_CASE("texture packs: a texture's replacement comes at a submit after its load, within the frame's bytes") {
    Packs packs("texture_pack_delivery", "GAFE01");
    // Three replacements of 5 MiB each: past the first, a submit hands over at most 8 MiB, so one each.
    const char* names[3] = {"tex1_big0_6", "tex1_big1_6", "tex1_big2_6"};
    for (uint8_t i = 0; i < 3; ++i)
        packs.file(std::string("GAFE01/") + names[i] + ".dds", rgba_dds(1024, 1280, i));
    REQUIRE(packs.on());

    // Neither a copy target nor an entry of packs no longer in use counts.
    sl_texture_desc target{};
    target.width = 16;
    target.height = 16;
    target.format = SL_TEXTURE_RGBA8;
    target.flags = SL_TEXTURE_COPY_TARGET;
    target.pack = find(names[0]);
    REQUIRE(sl_texture_create(&target).id != 0);
    sl_texture_desc one{};
    one.width = 4;
    one.height = 4;
    one.format = SL_TEXTURE_RGBA8;
    one.pack = find(names[0]) + (uint64_t{1} << 32);
    const std::string texels = rgba_texels(4, 4);
    one.data = texels.data();
    REQUIRE(sl_texture_create(&one).id != 0);
    CHECK_EQ(stats().pack_textures_made, 1u);
    CHECK_EQ(stats().pack_textures_found, 0u);

    for (const char* name : names)
        make(name, 256, 320);
    CHECK_EQ(stats().pack_textures_found, 3u);
    uint64_t last = 0;
    uint32_t submits = 0;
    CHECK(submit_until([&](const sl_render_stats& s) {
        CHECK(s.pack_textures_replaced <= last + 1);
        last = s.pack_textures_replaced;
        ++submits;
        return s.pack_textures_replaced == 3;
    }));
    CHECK(submits >= 3);
    const sl_render_stats s = stats();
    CHECK_EQ(s.pack_loads, 3u);
    CHECK_EQ(s.pack_cached_bytes, 3u * 1024 * 1280 * 4);
    CHECK(s.pack_wait_frames >= 3);
    CHECK(s.pack_wait_most >= 1);
}

TEST_CASE("texture packs: a one-channel texture takes its entry, and one made before is given it, keeping its "
          "handle") {
    Packs packs("texture_pack_set", "GAFE01");
    packs.file("GAFE01/tex1_early_6.dds", rgba_dds(16, 16));
    packs.file("GAFE01/tex1_gray_6.dds", rgba_dds(16, 16, 1));

    // Made with packs off: no entry, and none counted.
    const sl_texture early = make(nullptr);
    sl_texture_desc copy{};
    copy.width = copy.height = 16;
    copy.format = SL_TEXTURE_RGBA8;
    copy.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture target = sl_texture_create(&copy);
    REQUIRE(target.id != 0);
    sl_texture_set_pack(early, 1); // no pack in use
    CHECK_EQ(stats().pack_textures_made, 0u);

    // Packs on: the texture made before takes its entry, once; a copy target never does.
    REQUIRE(packs.on());
    sl_texture_set_pack(early, find("tex1_early_6"));
    sl_texture_set_pack(early, find("tex1_gray_6"));
    sl_texture_set_pack(target, find("tex1_gray_6"));
    CHECK_EQ(stats().pack_textures_made, 1u);
    CHECK_EQ(stats().pack_textures_found, 1u);

    // A one-channel texture takes its entry as any other.
    const uint8_t r8[16] = {};
    sl_texture_desc one{};
    one.width = one.height = 4;
    one.format = SL_TEXTURE_R8;
    one.data = r8;
    one.pack = find("tex1_gray_6");
    const sl_texture gray = sl_texture_create(&one);
    REQUIRE(gray.id != 0);
    CHECK_EQ(stats().pack_textures_made, 2u);
    CHECK_EQ(stats().pack_textures_found, 2u);
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 2; }));

    // Off and on again: the entries were the old packs', so each is given its entry again, on the same handle; an
    // entry of the old packs counts as looked up and found nothing.
    const uint64_t old = find("tex1_gray_6");
    REQUIRE_EQ(sl_render_set_texture_packs(0), SL_OK);
    packs.lines.clear();
    REQUIRE(packs.on());
    sl_texture_set_pack(early, find("tex1_early_6"));
    sl_texture_set_pack(gray, old);
    CHECK_EQ(stats().pack_textures_made, 4u);
    CHECK_EQ(stats().pack_textures_found, 3u);
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 3; }));
    sl_texture_release(early);
    sl_texture_release(gray);
    sl_texture_release(target);
}

TEST_CASE("texture packs: a released texture's replacement is dropped, and the cache gives it again unread") {
    Packs packs("texture_pack_cache", "GAFE01");
    packs.file("GAFE01/tex1_ok_6.dds", rgba_dds(16, 16));
    REQUIRE(packs.on());
    sl_texture_release(make("tex1_ok_6"));
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_loads == 1; }));
    for (int i = 0; i < 4; ++i)
        submit();
    CHECK_EQ(stats().pack_textures_replaced, 0u);
    CHECK_EQ(stats().pack_cached_bytes, 16u * 16 * 4);

    // Its file gone, the cache still holds it.
    packs.remove("GAFE01/tex1_ok_6.dds");
    make("tex1_ok_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 1; }));
    CHECK_EQ(stats().pack_loads, 1u);
    CHECK_EQ(stats().pack_loads_refused, 0u);

    // Off and on again: a new generation, its index built again, and nothing cached from before.
    REQUIRE_EQ(sl_render_set_texture_packs(0), SL_OK);
    CHECK_EQ(sl_texture_get_pack_generation(), 0u);
    CHECK_EQ(find("tex1_ok_6"), 0u);
    packs.file("GAFE01/tex1_ok_6.dds", rgba_dds(16, 16));
    packs.lines.clear();
    REQUIRE(packs.on());
    make("tex1_ok_6");
    CHECK(submit_until([](const sl_render_stats& s) { return s.pack_textures_replaced == 2; }));
    CHECK_EQ(stats().pack_loads, 2u);
}

TEST_CASE("texture packs: dynamic stacking, external packs, priority reordering, and enable/disable") {
    sonar::test::TempDir ext_a("tp_ext_a");
    sonar::test::TempDir ext_b("tp_ext_b");
    sonar::test::write_host_file(ext_a / "tex1_shared_6.dds", rgba_dds(8, 8));
    sonar::test::write_host_file(ext_a / "tex1_onlya_6.dds", rgba_dds(8, 8));
    sonar::test::write_host_file(ext_b / "tex1_shared_6.dds", rgba_dds(16, 16));
    sonar::test::write_host_file(ext_b / "tex1_onlyb_6.dds", rgba_dds(16, 16));

    Packs packs("texture_pack_stack", "GAFE01");
    packs.file("GAFE01/tex1_base_6.dds", rgba_dds(4, 4));
    REQUIRE(packs.on());

    const auto wait_gen_change = [](uint32_t before) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (sl_texture_get_pack_generation() == before && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return sl_texture_get_pack_generation() != before;
    };

    // Add external packs A then B (most recently added is placed at top priority 0).
    uint32_t gen = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_texture_pack_add(ext_a.str().c_str()), SL_OK);
    REQUIRE(wait_gen_change(gen));
    gen = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_texture_pack_add(ext_b.str().c_str()), SL_OK);
    REQUIRE(wait_gen_change(gen));

    sl_texture_pack_info list[8]{};
    const uint32_t count = sl_texture_pack_list(list, 8);
    REQUIRE_EQ(count, 3u);
    CHECK_EQ(list[0].external, 1);
    CHECK_EQ(list[0].enabled, 1);
    CHECK(find("tex1_base_6") != 0u);
    CHECK(find("tex1_onlya_6") != 0u);
    CHECK(find("tex1_onlyb_6") != 0u);

    // Disable top pack (ext_b): its exclusive texture disappears while ext_a and base stay.
    const std::string top_name = list[0].name;
    gen = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_texture_pack_set_enabled(top_name.c_str(), 0), SL_OK);
    REQUIRE(wait_gen_change(gen));
    CHECK_EQ(find("tex1_onlyb_6"), 0u);
    CHECK(find("tex1_onlya_6") != 0u);
    CHECK(find("tex1_base_6") != 0u);

    // Re-enable and move down in priority.
    gen = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_texture_pack_set_enabled(top_name.c_str(), 1), SL_OK);
    REQUIRE(wait_gen_change(gen));
    CHECK(find("tex1_onlyb_6") != 0u);

    gen = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_texture_pack_move(top_name.c_str(), 1), SL_OK);
    REQUIRE(wait_gen_change(gen));
    REQUIRE_EQ(sl_texture_pack_list(list, 8), 3u);
    CHECK_EQ(std::string(list[1].name), top_name);

    // Remove external pack cleanly.
    gen = sl_texture_get_pack_generation();
    REQUIRE_EQ(sl_texture_pack_remove(top_name.c_str()), SL_OK);
    REQUIRE(wait_gen_change(gen));
    CHECK_EQ(sl_texture_pack_list(list, 8), 2u);
    CHECK_EQ(find("tex1_onlyb_6"), 0u);
}

} // namespace
