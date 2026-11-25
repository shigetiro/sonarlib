// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's tile commands and tile setup: the state each command keeps, block and tile loads of each N64 size
// converted as texconv_tile does, palettes loaded and converted as dl_G_LOADTLUT loads them, the wrap modes and
// sampling setup_texture_tile picks, Dolphin tiles, the setups that leave a tile as it was, converted texels kept by
// content with their hash on the tile, and emu64_init's reset. Each expected value is worked by hand from emu64.c in
// the Animal Crossing decompilation: source bytes count up from 0, so an expected group of four bytes names the source
// offset it is read from.
#include <sonar/dev/alloc.h>
#include <sonar/base/alloc.h>
#include <sonar/kit/emu64/texture.h>
#include <sonar/sonar.h>

#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/fmt/gx/texture_cache.h>

#include "texture.hpp"

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

namespace emu64 = sonar::emu64;

// gbi.h's image formats and sizes, and othermode high's texture filter and copy cycle type.
constexpr uint32_t RGBA = 0, CI = 2, IA = 3, I = 4;
constexpr uint32_t B4 = 0, B8 = 1, B16 = 2, B32 = 3;
constexpr uint32_t G_TF_BILERP = 0x2000, G_CYC_COPY = 2u << 20;
constexpr uint32_t G_LOADBLOCK = 0xF3, G_LOADTILE = 0xF4, G_SETTILESIZE = 0xF2;

struct Words {
    uint32_t w0, w1;
};

// G_SETTIMG's word: an N64 image wd + 1 texels wide, wd 0 for a block load.
constexpr uint32_t settimg(uint32_t fmt, uint32_t siz, uint32_t wd) { return 0xFDu << 24 | fmt << 21 | siz << 19 | wd; }
// A Dolphin image of width x height texels (Gsetimg2).
constexpr uint32_t settimg_dolphin(uint32_t fmt, uint32_t siz, uint32_t width, uint32_t height) {
    return settimg(fmt, siz, width - 1) | 1u << 18 | (height / 4 - 1) << 10;
}

// G_SETTILE's fields (Gsettile).
struct SetTile {
    uint32_t tile = 0, fmt = I, siz = B8, line = 0, tmem = 0, palette = 0;
    uint32_t cs = 0, ms = 0, masks = 0, shifts = 0, ct = 0, mt = 0, maskt = 0, shiftt = 0;
};
Words settile(const SetTile& a) {
    return {0xF5u << 24 | a.fmt << 21 | a.siz << 19 | a.line << 9 | a.tmem,
            a.tile << 24 | a.palette << 20 | a.ct << 19 | a.mt << 18 | a.maskt << 14 | a.shiftt << 10 | a.cs << 9 |
                a.ms << 8 | a.masks << 4 | a.shifts};
}

// G_SETTILE_DOLPHIN (Gsettile_dolphin).
constexpr uint32_t settile_dolphin(uint32_t tile, uint32_t tlut, uint32_t wrap_s, uint32_t wrap_t, uint32_t shift_s,
                                   uint32_t shift_t) {
    return 0xD2u << 24 | tile << 16 | tlut << 12 | wrap_s << 10 | wrap_t << 8 | shift_s << 4 | shift_t;
}

// G_LOADBLOCK, G_LOADTILE and G_SETTILESIZE: corners in quarters of a texel; a block's last texel and dxt.
constexpr Words load(uint32_t cmd, uint32_t tile, uint32_t sl, uint32_t tl, uint32_t sh, uint32_t th) {
    return {cmd << 24 | sl << 12 | tl, tile << 24 | sh << 12 | th};
}

// G_LOADTLUT through tile, and a Dolphin one into palette name.
constexpr Words loadtlut(uint32_t tile, uint32_t count) { return {0xF0u << 24, tile << 24 | (count - 1) << 14}; }
constexpr uint32_t loadtlut_dolphin(uint32_t name, uint32_t count) {
    return 0xF0u << 24 | 2u << 22 | name << 16 | count;
}

// n bytes counting up from 0.
std::vector<uint8_t> ramp(size_t n) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i)
        v[i] = static_cast<uint8_t>(i);
    return v;
}

// The bytes a conversion gives whose groups of four are read from these offsets of a ramp.
std::vector<uint8_t> groups(std::initializer_list<uint32_t> offsets) {
    std::vector<uint8_t> v;
    for (uint32_t o : offsets)
        for (uint32_t i = 0; i < 4; ++i)
            v.push_back(static_cast<uint8_t>(o + i));
    return v;
}

// 16-bit texels in the console's byte order.
std::vector<uint8_t> be16(const std::vector<uint16_t>& texels) {
    std::vector<uint8_t> v(texels.size() * 2);
    for (size_t i = 0; i < texels.size(); ++i)
        sl_store_be16(v.data() + i * 2, texels[i]);
    return v;
}

// The texels of a 16-bit 8 x 4 block load with line 2, in the order its two 4 x 4 blocks read them: rows 1 and 3
// with their 4-byte halves swapped.
constexpr uint16_t swapped16[32] = {0, 1, 2, 3, 10, 11, 8,  9,  16, 17, 18, 19, 26, 27, 24, 25,
                                    4, 5, 6, 7, 14, 15, 12, 13, 20, 21, 22, 23, 30, 31, 28, 29};

// A palette's entry, in the host's byte order.
uint16_t entry(const sl_emu64_textures* t, uint32_t palette, uint32_t i) {
    return sl_load_be16(t->palettes[palette].entries + i * 2);
}

// sl_init and the null sink's render module for a test case that binds tiles; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "kit-emu64-tiles-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// The textures for one test case and the commands that feed them, destroyed at its end.
class Rdp {
  public:
    Rdp() : t(sl_emu64_textures_create()) { REQUIRE(t != nullptr); }
    ~Rdp() { sl_emu64_textures_destroy(t); }
    Rdp(const Rdp&) = delete;
    Rdp& operator=(const Rdp&) = delete;

    int run(Words w, const void* image = nullptr) { return sl_emu64_tile_command(t, w.w0, w.w1, image); }
    void command(Words w, const void* image = nullptr) { REQUIRE_EQ(run(w, image), 1); }

    // gDPLoadTextureBlock's commands: the image through load tile 7 into tile.tmem, then tile's G_SETTILE.
    void block(const void* image, const SetTile& tile, uint32_t sh, uint32_t dxt = 0) {
        command({settimg(tile.fmt, tile.siz, 0), 0}, image);
        command(settile({.tile = 7, .fmt = tile.fmt, .siz = tile.siz, .line = tile.line, .tmem = tile.tmem}));
        command(load(G_LOADBLOCK, 7, 0, 0, sh, dxt));
        command(settile(tile));
    }
    // gDPLoadTextureTile's: texels (s0, t0) to (s1, t1) of an image wd texels wide, and the tile's size.
    void tile(const void* image, const SetTile& tile, uint32_t wd, uint32_t s0, uint32_t t0, uint32_t s1, uint32_t t1) {
        command({settimg(tile.fmt, tile.siz, wd - 1), 0}, image);
        command(settile({.tile = 7, .fmt = tile.fmt, .siz = tile.siz, .line = tile.line, .tmem = tile.tmem}));
        command(load(G_LOADTILE, 7, s0 << 2, t0 << 2, s1 << 2, t1 << 2));
        command(settile(tile));
        command(load(G_SETTILESIZE, tile.tile, s0 << 2, t0 << 2, s1 << 2, t1 << 2));
    }
    // dirty_check's texture block for a texture rectangle of tile n: n and the one after it.
    bool setup(uint32_t n, uint32_t othermode_high = G_TF_BILERP) {
        return emu64::texture_block(*t, static_cast<int>(n), 0, othermode_high);
    }

    const sl_emu64_tile& desc(uint32_t n) const { return t->tiles[n].desc; }
    emu64::Commands& c() { return t->commands; }
    // Whether tile n's texels are these.
    bool texels(uint32_t n, const std::vector<uint8_t>& expected) const {
        const sl_emu64_tile& d = desc(n);
        return d.texels && std::memcmp(d.texels, expected.data(), expected.size()) == 0;
    }

    sl_emu64_textures* t;
};

// A tile's size and format.
bool shaped(const sl_emu64_tile& d, uint32_t width, uint32_t height, uint32_t format) {
    return d.width == width && d.height == height && d.format == format;
}

// An allocator that fails once its budget of allocations is spent.
std::atomic<int> budget{0};

void* budget_alloc(void*, size_t size, size_t align) {
    if (budget.fetch_sub(1) <= 0)
        return nullptr;
    const sl_allocator* system = sl_allocator_system();
    return system->alloc(system->user, size, align);
}

void budget_free(void*, void* ptr, size_t size, size_t align) {
    const sl_allocator* system = sl_allocator_system();
    system->free(system->user, ptr, size, align);
}

const sl_allocator budgeted{budget_alloc, budget_free, nullptr};

// A tile's texture the setups below must leave in place.
const uint8_t marker[32] = {1, 2, 3};
const sl_emu64_tile marked{marker, 8, 4, SL_GX_TF_I8, SL_GX_MIRROR, SL_GX_MIRROR, 0, 1};

bool is_marked(const sl_emu64_tile& d) {
    return d.texels == marked.texels && shaped(d, marked.width, marked.height, marked.format) &&
           d.wrap_s == marked.wrap_s && d.wrap_t == marked.wrap_t && d.palette == marked.palette &&
           d.nearest == marked.nearest;
}

} // namespace

TEST_CASE("kit emu64 tiles: each tile command keeps its handler's state") {
    Rdp r;
    std::vector<uint8_t> image(512);
    const uint8_t* img = image.data();
    const auto base = reinterpret_cast<uintptr_t>(img);

    // dl_G_SETTIMG keeps the word and the resolved image, and dirties nothing.
    r.command({settimg(I, B8, 15), 0x06001234u}, img);
    CHECK_EQ(r.c().now_setimg.w0, settimg(I, B8, 15));
    CHECK_EQ(r.c().now_setimg.image, base);
    CHECK_EQ(r.c().dirty, 0);

    // dl_G_SETTILE_DOLPHIN: the image's size as G_SETTILESIZE's lengths and texture_info, from a Dolphin CI4 image
    // 32 x 16.
    r.command({settimg_dolphin(CI, B4, 32, 16), 0}, img + 8);
    r.command({settile_dolphin(5, 0xA, SL_GX_MIRROR, SL_GX_REPEAT, 3, 0xC), 0});
    CHECK(r.c().use_dolphin[5]);
    const emu64::SetTileDolphin& d = r.c().settile_dolphin[5];
    CHECK_EQ(d.tlut_name, 0xA);
    CHECK_EQ(d.wrap_s, SL_GX_MIRROR);
    CHECK_EQ(d.wrap_t, SL_GX_REPEAT);
    CHECK_EQ(d.shift_s, 3);
    CHECK_EQ(d.shift_t, 0xC);
    CHECK_EQ(r.c().settile[5].line, 0);
    const emu64::TileSize& dsize = r.c().settilesize[5];
    CHECK_EQ(dsize.sl + dsize.tl, 0);
    CHECK_EQ(dsize.slen, 31);
    CHECK_EQ(dsize.tlen, 15);
    const emu64::TextureInfo& info = r.c().texture_info[5];
    CHECK_EQ(info.img_addr, base + 8);
    CHECK_EQ(info.width, 32);
    CHECK_EQ(info.height, 16);
    CHECK_EQ(info.format, CI);
    CHECK_EQ(info.size, B4);
    CHECK_EQ(r.c().dirty, 1u << 5);

    // dl_G_SETTILE takes every field, and clears the tile's Dolphin state.
    r.command(settile({.tile = 5,
                       .fmt = CI,
                       .siz = B8,
                       .line = 0x1A5,
                       .tmem = 0xF3,
                       .palette = 0xA,
                       .cs = 0,
                       .ms = 1,
                       .masks = 5,
                       .shifts = 0xB,
                       .ct = 1,
                       .mt = 0,
                       .maskt = 0xC,
                       .shiftt = 3}));
    CHECK(!r.c().use_dolphin[5]);
    CHECK_EQ(r.c().settile_dolphin[5].tlut_name + r.c().settile_dolphin[5].shift_t, 0);
    const emu64::SetTile& s = r.c().settile[5];
    CHECK_EQ(s.fmt, CI);
    CHECK_EQ(s.siz, B8);
    CHECK_EQ(s.line, 0x1A5);
    CHECK_EQ(s.tmem, 0xF3);
    CHECK_EQ(s.palette, 0xA);
    CHECK_EQ(s.cs, 0);
    CHECK_EQ(s.ms, 1);
    CHECK_EQ(s.masks, 5);
    CHECK_EQ(s.shifts, 0xB);
    CHECK_EQ(s.ct, 1);
    CHECK_EQ(s.mt, 0);
    CHECK_EQ(s.maskt, 0xC);
    CHECK_EQ(s.shiftt, 3);
    CHECK_EQ(r.c().dirty, 1u << 5);

    // dl_G_SETTILESIZE: an N64 corner (4, 2) to (31, 15) texels in 10.2 becomes sixteenths and lengths less 1.
    r.command(load(G_SETTILESIZE, 3, 0x010, 0x008, 0x07C, 0x03C));
    const emu64::TileSize& n64 = r.c().settilesize[3];
    CHECK_EQ(n64.sl, 64);
    CHECK_EQ(n64.tl, 32);
    CHECK_EQ(n64.slen, 27);
    CHECK_EQ(n64.tlen, 13);
    CHECK_EQ(r.c().dirty, 1u << 5 | 1u << 3);
    // Gsettilesize_Dolphin's fields as they are.
    r.command({0xF2u << 24 | 0x123u << 10 | 0x1F, 1u << 31 | 2u << 24 | 0x40u << 10 | 0x0F});
    const emu64::TileSize& dol = r.c().settilesize[2];
    CHECK_EQ(dol.sl, 0x123);
    CHECK_EQ(dol.tl, 0x40);
    CHECK_EQ(dol.slen, 0x1F);
    CHECK_EQ(dol.tlen, 0x0F);
    CHECK_EQ(r.c().dirty, 1u << 5 | 1u << 3 | 1u << 2);
    r.c().dirty = 0;

    // dl_G_LOADBLOCK: 128 texels (sh 127) fill (127 + 1) / 16 entries from tile 7's TMEM address 0x40, 32 bytes on.
    r.command({settimg(RGBA, B16, 0), 0}, img);
    r.command(settile({.tile = 7, .siz = B16, .line = 2, .tmem = 0x40}));
    r.c().dirty = 0;
    r.command(load(G_LOADBLOCK, 7, 0, 0, 127, 0x400));
    for (uint32_t i = 16; i < 24; ++i) {
        CHECK_EQ(r.c().tmem_map[i].addr, base + (i - 16) * 32);
        CHECK_EQ(r.c().tmem_map[i].loadblock[0], load(G_LOADBLOCK, 7, 0, 0, 127, 0x400).w0);
        CHECK_EQ(r.c().tmem_map[i].loadblock[1], load(G_LOADBLOCK, 7, 0, 0, 127, 0x400).w1);
        CHECK_EQ(r.c().tmem_map[i].setimg, settimg(RGBA, B16, 0));
    }
    CHECK_EQ(r.c().tmem_map[15].addr, 0u);
    CHECK_EQ(r.c().tmem_map[24].addr, 0u);

    // dl_G_LOADTILE: one entry at tile 6's TMEM address 0x80, the image's address moved to the corner (4, 2) of a
    // 32-texel-wide 16-bit image: ((2 * 32 + 4) << 2) / 2 = 136 bytes.
    r.command({settimg(RGBA, B16, 31), 0}, img);
    r.command(settile({.tile = 6, .siz = B16, .line = 8, .tmem = 0x80}));
    r.c().dirty = 0;
    r.command(load(G_LOADTILE, 6, 4 << 2, 2 << 2, 11 << 2, 5 << 2));
    CHECK_EQ(r.c().tmem_map[32].addr, base + 136);
    CHECK_EQ(r.c().tmem_map[32].loadtile[0], load(G_LOADTILE, 6, 4 << 2, 2 << 2, 11 << 2, 5 << 2).w0);
    CHECK_EQ(r.c().tmem_map[32].loadtile[1], load(G_LOADTILE, 6, 4 << 2, 2 << 2, 11 << 2, 5 << 2).w1);
    CHECK_EQ(r.c().tmem_map[32].setimg, settimg(RGBA, B16, 31));
    CHECK_EQ(r.c().dirty, 0);

    // Neither load reaches the TMEM map from a Dolphin image.
    r.command({settimg_dolphin(RGBA, B16, 8, 4), 0}, img + 64);
    r.command(load(G_LOADTILE, 6, 0, 0, 7 << 2, 3 << 2));
    r.command(load(G_LOADBLOCK, 7, 0, 0, 127, 0));
    CHECK_EQ(r.c().tmem_map[32].addr, base + 136);
    CHECK_EQ(r.c().tmem_map[16].addr, base);
    CHECK_EQ(r.c().dirty, 0);

    // Any other command byte, or NULL textures, changes nothing.
    std::vector<uint8_t> before(sizeof(emu64::Commands));
    std::memcpy(before.data(), &r.c(), before.size());
    CHECK_EQ(r.run({0xE7u << 24, 0}), 0);
    CHECK_EQ(r.run({0xD7u << 24 | 0x0001, 0xFFFFFFFFu}), 0);
    CHECK_EQ(r.run({0, 0}, img), 0);
    CHECK_EQ(r.run({0xF6u << 24, 0}), 0);
    CHECK(std::memcmp(before.data(), &r.c(), before.size()) == 0);
    CHECK_EQ(sl_emu64_tile_command(nullptr, settimg(I, B8, 0), 0, img), 0);
}

TEST_CASE("kit emu64 tiles: G_LOADBLOCK writes no TMEM map entry past 128") {
    Rdp r;
    std::vector<uint8_t> image(4096);
    const auto base = reinterpret_cast<uintptr_t>(image.data());
    r.command({settimg(RGBA, B16, 0), 0}, image.data());
    r.command(settile({.tile = 7, .siz = B16, .line = 1, .tmem = 0x1F8}));
    // 2048 texels from entry 126 are 128 entries; emu64's loop runs on past its array's 128.
    r.command(load(G_LOADBLOCK, 7, 0, 0, 0x7FF, 0));
    CHECK_EQ(r.c().tmem_map[126].addr, base);
    CHECK_EQ(r.c().tmem_map[127].addr, base + 32);
    CHECK_EQ(r.c().tmem_map[125].addr, 0u);
    for (uintptr_t a : r.c().tlut_addresses)
        CHECK_EQ(a, 0u);
}

TEST_CASE("kit emu64 tiles: rgba5551_to_rgb5a3") {
    // The alpha bit set: RGB555, the top bit set.
    CHECK_EQ(emu64::rgba5551_to_rgb5a3(0xFFFF), 0xFFFF);
    CHECK_EQ(emu64::rgba5551_to_rgb5a3(0x0001), 0x8000);
    CHECK_EQ(emu64::rgba5551_to_rgb5a3(0x0843), 0x8421);
    // Clear: alpha 0 and RGB444 from each channel's top four bits.
    CHECK_EQ(emu64::rgba5551_to_rgb5a3(0x0000), 0x0000);
    CHECK_EQ(emu64::rgba5551_to_rgb5a3(0xF83E), 0x0F0F);
    CHECK_EQ(emu64::rgba5551_to_rgb5a3(0x8420), 0x0888);
}

TEST_CASE("kit emu64 tiles: block loads of each size, with the odd-line swap and without") {
    Rdp r;
    const std::vector<uint8_t> src = ramp(128);

    // I8 16 x 4, two 8 x 4 blocks; line 2 swaps the halves of rows 1 and 3.
    {
        // 64 bytes are 32 16-bit units: sh 31. width = stride = 2 << 3, height = (32 << 1) / 16.
        r.block(src.data(), {.fmt = I, .siz = B8, .line = 2}, 31);
        CHECK(r.setup(0));
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_I8));
        CHECK(r.texels(0, groups({0, 4, 20, 16, 32, 36, 52, 48, 8, 12, 28, 24, 40, 44, 60, 56})));
        CHECK_EQ(r.desc(0).palette, 0u);
        // dxt above 0 swaps nothing: width = (2^14 - 1) / 1092 + 1 = 16.
        r.block(src.data(), {.fmt = I, .siz = B8, .line = 2}, 31, 1092);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_I8));
        CHECK(r.texels(0, groups({0, 4, 16, 20, 32, 36, 48, 52, 8, 12, 24, 28, 40, 44, 56, 60})));
    }
    // CI8 is I8's texels read through the tile's palette.
    {
        r.block(src.data(), {.fmt = CI, .siz = B8, .line = 2, .palette = 9}, 31);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_CI8));
        CHECK_EQ(r.desc(0).palette, 9u);
        CHECK(r.texels(0, groups({0, 4, 20, 16, 32, 36, 52, 48, 8, 12, 28, 24, 40, 44, 60, 56})));
    }
    // IA8 swaps each byte's nibbles into IA4.
    {
        r.block(src.data(), {.fmt = IA, .siz = B8, .line = 2}, 31);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_IA4));
        std::vector<uint8_t> expected = groups({0, 4, 20, 16, 32, 36, 52, 48, 8, 12, 28, 24, 40, 44, 60, 56});
        for (uint8_t& b : expected)
            b = static_cast<uint8_t>(b << 4 | b >> 4);
        CHECK(r.texels(0, expected));
    }
    // I4 16 x 8, two 8 x 8 blocks of four-byte rows; line 1 swaps the odd rows' halves.
    {
        // 64 bytes: sh 31. width = 1 << 4, height = (32 << 2) / 16.
        r.block(src.data(), {.fmt = I, .siz = B4, .line = 1}, 31);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 8, SL_GX_TF_I4));
        CHECK(r.texels(0, groups({0, 12, 16, 28, 32, 44, 48, 60, 4, 8, 20, 24, 36, 40, 52, 56})));
    }
    // CI4.
    {
        r.block(src.data(), {.fmt = CI, .siz = B4, .line = 1, .palette = 3}, 31);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 8, SL_GX_TF_CI4));
        CHECK_EQ(r.desc(0).palette, 3u);
        CHECK(r.texels(0, groups({0, 12, 16, 28, 32, 44, 48, 60, 4, 8, 20, 24, 36, 40, 52, 56})));
    }
    // RGBA16 8 x 4, two 4 x 4 blocks; each texel converted to RGB5A3.
    {
        // Texel k is (k << 1) | 1: opaque, so RGB5A3 0x8000 | k.
        std::vector<uint16_t> texels(32);
        for (uint16_t k = 0; k < 32; ++k)
            texels[k] = static_cast<uint16_t>(k << 1 | 1);
        const std::vector<uint8_t> rgba = be16(texels);
        // 32 16-bit units: sh 31. width = stride = 2 << 2, height = 32 / 8.
        r.block(rgba.data(), {.fmt = RGBA, .siz = B16, .line = 2}, 31);
        r.setup(0);
        CHECK(shaped(r.desc(0), 8, 4, SL_GX_TF_RGB5A3));
        std::vector<uint16_t> expected;
        for (uint16_t k : swapped16)
            expected.push_back(static_cast<uint16_t>(0x8000 | k));
        CHECK(r.texels(0, be16(expected)));
    }
    // IA16 swaps each texel's bytes into IA8.
    {
        // Texel k is k: IA8 k << 8.
        std::vector<uint16_t> texels(32);
        for (uint16_t k = 0; k < 32; ++k)
            texels[k] = k;
        const std::vector<uint8_t> ia = be16(texels);
        r.block(ia.data(), {.fmt = IA, .siz = B16, .line = 2}, 31);
        r.setup(0);
        CHECK(shaped(r.desc(0), 8, 4, SL_GX_TF_IA8));
        std::vector<uint16_t> expected;
        for (uint16_t k : swapped16)
            expected.push_back(static_cast<uint16_t>(k << 8));
        CHECK(r.texels(0, be16(expected)));
    }
    // A clamped T side, or its mask, shortens the rows converted.
    {
        // I8 16 x 8 (sh 63) with ct and a tile 4 rows long: 4 rows.
        r.block(src.data(), {.fmt = I, .siz = B8, .line = 2, .ct = 1}, 63);
        r.command(load(G_SETTILESIZE, 0, 0, 0, 15 << 2, 3 << 2));
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_I8));
        CHECK(r.texels(0, groups({0, 4, 20, 16, 32, 36, 52, 48, 8, 12, 28, 24, 40, 44, 60, 56})));
        // maskt 1 keeps 2 rows, which GX's 4-row block rounds up; texconv_tile converts the whole block.
        r.block(src.data(), {.fmt = I, .siz = B8, .line = 2, .maskt = 1}, 63);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_I8));
        CHECK(r.texels(0, groups({0, 4, 20, 16, 32, 36, 52, 48, 8, 12, 28, 24, 40, 44, 60, 56})));
    }
}

TEST_CASE("kit emu64 tiles: tile loads of each size swap no line") {
    Rdp r;
    const std::vector<uint8_t> src = ramp(128);

    // I8: texels (8, 4) to (15, 7) of a 16 x 8 image, read from the loaded corner.
    {
        r.tile(src.data(), {.fmt = I, .siz = B8, .line = 1}, 16, 8, 4, 15, 7);
        r.setup(0);
        CHECK(shaped(r.desc(0), 8, 4, SL_GX_TF_I8));
        CHECK(r.texels(0, groups({72, 76, 88, 92, 104, 108, 120, 124})));
        // texture_info's address moves by the corner again from the TMEM entry's, as emu64 keeps it.
        CHECK_EQ(r.c().texture_info[0].img_addr, reinterpret_cast<uintptr_t>(src.data()) + 144);
        CHECK_EQ(r.c().texture_info[0].width, 8);
        CHECK_EQ(r.c().texture_info[0].height, 4);
    }
    // I4: a whole 16 x 8 image, two 8 x 8 blocks.
    {
        r.tile(src.data(), {.fmt = I, .siz = B4, .line = 1}, 16, 0, 0, 15, 7);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 8, SL_GX_TF_I4));
        CHECK(r.texels(0, groups({0, 8, 16, 24, 32, 40, 48, 56, 4, 12, 20, 28, 36, 44, 52, 60})));
    }
    // RGBA16: a whole 4 x 4 image, one block.
    {
        std::vector<uint16_t> texels(16);
        for (uint16_t k = 0; k < 16; ++k)
            texels[k] = static_cast<uint16_t>(k << 1 | 1);
        texels[5] = 0xF83E; // clear: RGB5A3 0x0F0F
        const std::vector<uint8_t> rgba = be16(texels);
        r.tile(rgba.data(), {.fmt = RGBA, .siz = B16, .line = 1}, 4, 0, 0, 3, 3);
        r.setup(0);
        CHECK(shaped(r.desc(0), 4, 4, SL_GX_TF_RGB5A3));
        std::vector<uint16_t> expected;
        for (uint16_t k = 0; k < 16; ++k)
            expected.push_back(static_cast<uint16_t>(0x8000 | k));
        expected[5] = 0x0F0F;
        CHECK(r.texels(0, be16(expected)));
    }
    // RGBA32: texconv_tile writes nothing, so RGBA8 texels of 0.
    {
        const std::vector<uint8_t> full(64, 0xFF);
        r.tile(full.data(), {.fmt = RGBA, .siz = B32, .line = 2}, 4, 0, 0, 3, 3);
        r.setup(0);
        CHECK(shaped(r.desc(0), 4, 4, SL_GX_TF_RGBA8));
        CHECK(r.texels(0, std::vector<uint8_t>(64, 0)));
    }
}

TEST_CASE("kit emu64 tiles: a last block row or column texconv_tile skips reads 0") {
    Rdp r;
    const std::vector<uint8_t> src = ramp(128);
    std::vector<uint8_t> expected = groups({0, 4, 9, 13, 18, 22, 27, 31});

    // A side one past a block: 9 x 4 I8 is 16 wide, and its second block column is skipped.
    {
        r.tile(src.data(), {.fmt = I, .siz = B8, .line = 2}, 9, 0, 0, 8, 3);
        r.setup(0);
        CHECK(shaped(r.desc(0), 16, 4, SL_GX_TF_I8));
        expected.resize(64, 0);
        CHECK(r.texels(0, expected));
    }
    // 8 x 5 I8 is 8 tall, and its second block row is skipped.
    {
        r.tile(src.data(), {.fmt = I, .siz = B8, .line = 1}, 8, 0, 0, 7, 4);
        r.setup(0);
        CHECK(shaped(r.desc(0), 8, 8, SL_GX_TF_I8));
        expected = groups({0, 4, 8, 12, 16, 20, 24, 28});
        expected.resize(64, 0);
        CHECK(r.texels(0, expected));
    }
    // A side of 1 converts nothing.
    {
        r.tile(src.data(), {.fmt = I, .siz = B8, .line = 1}, 8, 0, 0, 7, 0);
        r.setup(0);
        CHECK(shaped(r.desc(0), 8, 4, SL_GX_TF_I8));
        CHECK(r.texels(0, std::vector<uint8_t>(32, 0)));
    }
}

TEST_CASE("kit emu64 tiles: wrap modes and sampling as setup_texture_tile picks them") {
    Rdp r;
    const std::vector<uint8_t> src = ramp(128);
    // A tile's S and T wrap modes as one value.
    const auto wrap_pair = [](uint32_t s, uint32_t t) { return s << 4 | t; };
    // A 16 x 4 I8 tile, both sides powers of two from 4 to 512, in a G_SETTILESIZE of s_len x t_len.
    const auto wraps = [&](const SetTile& tile, uint32_t s_len, uint32_t t_len) {
        r.tile(src.data(), tile, 16, 0, 0, 15, 3);
        r.command(load(G_SETTILESIZE, 0, 0, 0, (s_len - 1) << 2, (t_len - 1) << 2));
        r.setup(0);
        REQUIRE(shaped(r.desc(0), 16, 4, SL_GX_TF_I8));
        return wrap_pair(r.desc(0).wrap_s, r.desc(0).wrap_t);
    };
    CHECK_EQ(wraps({.line = 2}, 16, 4), wrap_pair(SL_GX_REPEAT, SL_GX_REPEAT));
    CHECK_EQ(wraps({.line = 2, .ms = 1, .mt = 1}, 16, 4), wrap_pair(SL_GX_MIRROR, SL_GX_MIRROR));
    CHECK_EQ(wraps({.line = 2, .cs = 1, .ct = 1}, 32, 8), wrap_pair(SL_GX_CLAMP, SL_GX_CLAMP));
    // Clamped and mirrored: mirrored when the tile is longer than the texture, else clamped.
    CHECK_EQ(wraps({.line = 2, .cs = 1, .ms = 1, .ct = 1, .mt = 1}, 32, 4), wrap_pair(SL_GX_MIRROR, SL_GX_CLAMP));
    CHECK_EQ(wraps({.line = 2, .cs = 1, .ms = 1, .ct = 1, .mt = 1}, 16, 8), wrap_pair(SL_GX_CLAMP, SL_GX_MIRROR));

    // A side that is not a power of two clamps: 24 x 4.
    r.tile(src.data(), {.line = 3, .ms = 1, .mt = 1}, 24, 0, 0, 23, 3);
    r.setup(0);
    CHECK(shaped(r.desc(0), 24, 4, SL_GX_TF_I8));
    CHECK_EQ(r.desc(0).wrap_s, SL_GX_CLAMP);
    CHECK_EQ(r.desc(0).wrap_t, SL_GX_MIRROR);

    // Point sampled without G_TF_BILERP or under G_CYC_COPY, linear otherwise.
    const auto nearest = [&](uint32_t othermode_high) {
        r.tile(src.data(), {.line = 2}, 16, 0, 0, 15, 3);
        r.setup(0, othermode_high);
        return r.desc(0).nearest;
    };
    CHECK_EQ(nearest(G_TF_BILERP), 0);
    CHECK_EQ(nearest(0), 1);
    CHECK_EQ(nearest(G_TF_BILERP | G_CYC_COPY), 1);
    CHECK_EQ(nearest(G_CYC_COPY), 1);
}

TEST_CASE("kit emu64 tiles: a Dolphin tile points at its image as given, with its own wrap modes") {
    Rdp r;
    std::vector<uint8_t> image(512);
    // A CI4 image 32 x 16 at an address not 32-byte aligned, palette 0xA.
    r.command({settimg_dolphin(CI, B4, 32, 16), 0}, image.data() + 8);
    r.command({settile_dolphin(2, 0xA, SL_GX_MIRROR, SL_GX_REPEAT, 0, 0), 0});
    CHECK(!r.setup(2));
    const sl_emu64_tile& d = r.desc(2);
    CHECK_EQ(d.texels, image.data() + 8);
    CHECK(shaped(d, 32, 16, SL_GX_TF_CI4));
    CHECK_EQ(d.wrap_s, SL_GX_MIRROR);
    CHECK_EQ(d.wrap_t, SL_GX_REPEAT);
    CHECK_EQ(d.palette, 0xAu);
    CHECK_EQ(d.nearest, 0);
    CHECK(r.t->buffers.empty());
    // An RGBA16 one reads no palette, whatever its G_SETTILE_DOLPHIN names; point sampled without G_TF_BILERP.
    r.command({settimg_dolphin(RGBA, B16, 8, 4), 0}, image.data());
    r.command({settile_dolphin(2, 3, SL_GX_CLAMP, SL_GX_MIRROR, 0, 0), 0});
    r.setup(2, 0);
    CHECK_EQ(r.desc(2).texels, image.data());
    CHECK(shaped(r.desc(2), 8, 4, SL_GX_TF_RGB5A3));
    CHECK_EQ(r.desc(2).wrap_s, SL_GX_CLAMP);
    CHECK_EQ(r.desc(2).wrap_t, SL_GX_MIRROR);
    CHECK_EQ(r.desc(2).palette, 0u);
    CHECK_EQ(r.desc(2).nearest, 1);
}

TEST_CASE("kit emu64 tiles: a setup emu64 returns from early leaves the tile as it was") {
    Rdp r;
    const std::vector<uint8_t> src = ramp(128);
    REQUIRE_EQ(sl_emu64_set_tile(r.t, 0, &marked), 1);
    const uint64_t serial = r.t->tiles[0].serial;

    // Line 0.
    r.block(src.data(), {.fmt = I, .siz = B8, .line = 0}, 31);
    r.setup(0);
    CHECK(is_marked(r.desc(0)));
    // A TMEM entry no load pointed at.
    r.block(src.data(), {.fmt = I, .siz = B8, .line = 2}, 31);
    r.command(settile({.fmt = I, .siz = B8, .line = 2, .tmem = 0x100}));
    r.setup(0);
    CHECK(is_marked(r.desc(0)));
    // A format formats/gx has no texels for: fmtxtbl's GX_CTF_A8, as a refused sl_emu64_set_tile leaves it.
    r.block(src.data(), {.fmt = 5, .siz = B8, .line = 2}, 31);
    r.setup(0);
    CHECK(is_marked(r.desc(0)));
    CHECK_EQ(r.t->tiles[0].serial, serial);
    CHECK(r.t->buffers.empty());
    CHECK_EQ(r.c().dirty & 1, 0);
}

TEST_CASE("kit emu64 tiles: a setup that cannot get memory for its texels leaves the tile, and keeps nothing") {
    const std::vector<uint8_t> src = ramp(128);
    const auto commands = [&](Rdp& r) { r.block(src.data(), {.fmt = I, .siz = B8, .line = 2}, 31); };
    int needed = 0;
    {
        Rdp r;
        commands(r);
        const uint64_t before = sl_mem_stats().allocations;
        r.setup(0);
        needed = static_cast<int>(sl_mem_stats().allocations - before);
        REQUIRE(r.desc(0).texels != marker);
    }
    REQUIRE(needed > 0);
    const uint64_t live = sl_mem_stats().bytes_live;
    sl_mem_set_allocator(&budgeted);
    for (int n = 0; n <= needed; ++n) {
        budget = 1 << 20;
        {
            Rdp r;
            commands(r);
            REQUIRE_EQ(sl_emu64_set_tile(r.t, 0, &marked), 1);
            budget = n;
            r.setup(0);
            CHECK_EQ(is_marked(r.desc(0)), n < needed);
            CHECK_EQ(r.c().texture_info[0].width == 0, n < needed);
            CHECK_EQ(r.t->buffers.size(), n < needed ? 0u : 1u);
            budget = 1 << 20;
        }
        CHECK_EQ(sl_mem_stats().bytes_live, live);
    }
    sl_mem_set_allocator(nullptr);
}

TEST_CASE("kit emu64 tiles: G_LOADTLUT loads palettes 16 entries apart up to 15, each converted as emu64 asks") {
    Rdp r;
    // 64 RGBA5551 entries: entry k is (k << 1) | 1, RGB5A3 0x8000 | k; entry 5 is clear, RGB5A3 0x0F0F.
    std::vector<uint16_t> n64(64);
    for (uint16_t k = 0; k < 64; ++k)
        n64[k] = static_cast<uint16_t>(k << 1 | 1);
    n64[5] = 0xF83E;
    const auto converted = [](uint32_t k) { return k == 5 ? uint16_t{0x0F0F} : static_cast<uint16_t>(0x8000 | k); };

    // Into palette (256 + 16 * 14) / 16 & 15 = 14: palette 14 takes the 64, palette 15 the 48 from entry 16, and the
    // load stops there where emu64 goes on to 16 and 17.
    r.command({settimg(RGBA, B16, 0), 0}, n64.data());
    r.command(settile({.tile = 7, .siz = B16, .tmem = 256 + 16 * 14}));
    r.c().dirty = 0;
    r.command(loadtlut(7, 64));
    for (uint32_t i = 0; i < 64; ++i)
        CHECK_EQ(entry(r.t, 14, i), converted(i));
    CHECK_EQ(entry(r.t, 14, 64), 0);
    for (uint32_t i = 0; i < 48; ++i)
        CHECK_EQ(entry(r.t, 15, i), converted(16 + i));
    CHECK_EQ(entry(r.t, 15, 48), 0);
    CHECK_EQ(r.c().tlut_addresses[14], reinterpret_cast<uintptr_t>(n64.data()));
    CHECK_EQ(r.c().tlut_addresses[15], reinterpret_cast<uintptr_t>(n64.data()) + 32);
    for (uint32_t p = 0; p < 14; ++p) {
        CHECK_EQ(r.t->palettes[p].serial, 0u);
        CHECK_EQ(r.c().tlut_addresses[p], 0u);
    }
    CHECK_EQ(r.c().dirty, 0);

    // The same address loads nothing, whatever its entries now hold.
    const uint64_t serial = r.t->palettes[14].serial;
    n64[0] = 0x0001;
    r.command(loadtlut(7, 64));
    CHECK_EQ(r.t->palettes[14].serial, serial);
    CHECK_EQ(entry(r.t, 14, 0), 0x8000);

    // From a Dolphin image, entries are copied as they are: 16 into palette 0.
    std::vector<uint16_t> rgb5a3(16);
    for (uint16_t k = 0; k < 16; ++k)
        rgb5a3[k] = static_cast<uint16_t>(0x1234 + k);
    r.command({settimg_dolphin(RGBA, B16, 4, 4), 0}, rgb5a3.data());
    r.command(settile({.tile = 6, .siz = B16, .tmem = 256}));
    r.command(loadtlut(6, 16));
    for (uint32_t i = 0; i < 16; ++i)
        CHECK_EQ(entry(r.t, 0, i), 0x1234 + i);
    CHECK_EQ(r.t->palettes[1].serial, 0u);

    // A Dolphin G_LOADTLUT copies its palette as it is, and its same address loads nothing.
    std::vector<uint16_t> dolphin(32);
    for (uint16_t k = 0; k < 32; ++k)
        dolphin[k] = static_cast<uint16_t>(0xA000 + k);
    r.command({loadtlut_dolphin(3, 32), 0}, dolphin.data());
    for (uint32_t i = 0; i < 32; ++i)
        CHECK_EQ(entry(r.t, 3, i), 0xA000 + i);
    CHECK_EQ(entry(r.t, 3, 32), 0);
    CHECK_EQ(r.c().tlut_addresses[3], reinterpret_cast<uintptr_t>(dolphin.data()));
    dolphin[0] = 0;
    const uint64_t serial3 = r.t->palettes[3].serial;
    r.command({loadtlut_dolphin(3, 32), 0}, dolphin.data());
    CHECK_EQ(r.t->palettes[3].serial, serial3);
    CHECK_EQ(entry(r.t, 3, 0), 0xA000);
    // A NULL palette is a new address that loads nothing.
    r.command({loadtlut_dolphin(3, 32), 0}, nullptr);
    CHECK_EQ(r.c().tlut_addresses[3], 0u);
    CHECK_EQ(r.t->palettes[3].serial, serial3);
}

TEST_CASE("kit emu64 tiles: setups that convert to the same texels share a buffer, released after 30 frames unheld") {
    Rdp r;
    const std::vector<uint8_t> a = ramp(64);
    std::vector<uint8_t> b = a;
    // Equal bytes at another address, in tile 1.
    r.block(a.data(), {.fmt = I, .siz = B8, .line = 2}, 31);
    r.setup(0);
    r.block(b.data(), {.tile = 1, .fmt = I, .siz = B8, .line = 2}, 31);
    r.setup(1);
    CHECK_EQ(r.desc(1).texels, r.desc(0).texels);
    CHECK_EQ(r.t->buffers.size(), 1u);
    // The same bytes as another format are another buffer.
    r.block(b.data(), {.tile = 1, .fmt = CI, .siz = B8, .line = 2}, 31);
    r.setup(1);
    CHECK(r.desc(1).texels != r.desc(0).texels);
    CHECK_EQ(r.t->buffers.size(), 2u);
    // Bytes changed at the same address are converted as they are at the setup.
    b[0] = 0xEE;
    r.block(b.data(), {.tile = 1, .fmt = I, .siz = B8, .line = 2}, 31);
    r.setup(1);
    CHECK_EQ(static_cast<const uint8_t*>(r.desc(1).texels)[0], 0xEE);
    CHECK_EQ(r.t->buffers.size(), 3u);

    // Tile 0's buffer held at a frame, then unheld for 30 frames, is kept, and released at the 31st.
    REQUIRE_EQ(sl_emu64_set_tile(r.t, 1, &marked), 1);
    sl_emu64_textures_frame(r.t);
    const void* held = r.desc(0).texels;
    REQUIRE_EQ(sl_emu64_set_tile(r.t, 0, &marked), 1);
    for (int frame = 0; frame < 30; ++frame)
        sl_emu64_textures_frame(r.t);
    bool kept = false;
    for (const emu64::Buffer& buffer : r.t->buffers)
        kept = kept || buffer.bytes == held;
    CHECK(kept);
    sl_emu64_textures_frame(r.t);
    CHECK(r.t->buffers.empty());
}

TEST_CASE("kit emu64 tiles: a converted tile keeps its texels' hash, and binds the texture they hash to") {
    Library library;
    Rdp r;
    const std::vector<uint8_t> a = ramp(64);
    r.block(a.data(), {.fmt = I, .siz = B8, .line = 2}, 31);
    r.setup(0);
    const emu64::Tile& tile = r.t->tiles[0];
    const sl_emu64_tile& d = tile.desc;
    const auto format = static_cast<sl_gx_texture_format>(d.format);
    const size_t size = sl_gx_texture_size(format, d.width, d.height);
    REQUIRE(size != 0);
    CHECK_EQ(tile.hashed_size, size);
    CHECK_EQ(tile.texels_hash, sl_hash64(d.texels, size, 0));
    // Bound, it is the texture the cache makes for its texels hashed again.
    sl_gx_texture level{};
    level.format = format;
    level.width = d.width;
    level.height = d.height;
    level.data = d.texels;
    level.size = size;
    sl_texture_binding b;
    REQUIRE_EQ(sl_emu64_bind_tile(r.t, 0, &b), 1);
    CHECK_EQ(b.texture.id, sl_gx_texture_cache_get(r.t->cache, &level, 1).id);
    // A tile set by the game keeps no hash: its texels are hashed at the bind, giving the same texture.
    const sl_emu64_tile copy = d;
    REQUIRE_EQ(sl_emu64_set_tile(r.t, 0, &copy), 1);
    CHECK_EQ(tile.hashed_size, 0u);
    sl_emu64_textures_frame(r.t);
    sl_texture_binding again;
    REQUIRE_EQ(sl_emu64_bind_tile(r.t, 0, &again), 1);
    CHECK_EQ(again.texture.id, b.texture.id);

    // A Dolphin tile points at the game's image, which may change: it keeps no hash.
    std::vector<uint8_t> image(512);
    r.command({settimg_dolphin(I, B8, 8, 4), 0}, image.data());
    r.command({settile_dolphin(1, 0, SL_GX_CLAMP, SL_GX_CLAMP, 0, 0), 0});
    r.setup(1);
    REQUIRE_EQ(r.desc(1).texels, image.data());
    CHECK_EQ(r.t->tiles[1].hashed_size, 0u);
    // Nor does any tile after the reset.
    r.block(a.data(), {.tile = 2, .fmt = I, .siz = B8, .line = 2}, 31);
    r.setup(2);
    REQUIRE(r.t->tiles[2].hashed_size != 0);
    sl_emu64_textures_reset(r.t);
    for (const emu64::Tile& t : r.t->tiles)
        CHECK_EQ(t.hashed_size, 0u);
}

TEST_CASE("kit emu64 tiles: the reset blackens the tiles and zeroes the commands' state, keeping the palettes") {
    Rdp r;
    const std::vector<uint8_t> src = ramp(64);
    std::vector<uint16_t> n64(16, 0x0001);
    r.block(src.data(), {.fmt = I, .siz = B8, .line = 2}, 31);
    r.setup(0);
    r.command({settimg(RGBA, B16, 0), 0}, n64.data());
    r.command(settile({.tile = 7, .siz = B16, .tmem = 256}));
    r.command(loadtlut(7, 16));
    r.command(load(G_SETTILESIZE, 4, 4, 4, 8, 8));
    REQUIRE_EQ(entry(r.t, 0, 15), 0x8000);
    const uint64_t palette = r.t->palettes[0].serial;

    sl_emu64_textures_reset(r.t);
    for (uint32_t n = 0; n < SL_EMU64_TILES; ++n) {
        const sl_emu64_tile& d = r.desc(n);
        CHECK(shaped(d, 8, 4, SL_GX_TF_I8));
        CHECK_EQ(d.wrap_s, SL_GX_CLAMP);
        CHECK_EQ(d.wrap_t, SL_GX_CLAMP);
        CHECK_EQ(d.nearest, 0);
        REQUIRE(d.texels != nullptr);
        CHECK_EQ(static_cast<const uint8_t*>(d.texels)[31], 0x88);
        CHECK(!r.c().use_dolphin[n]);
        CHECK_EQ(r.c().settile[n].line, 0);
        CHECK_EQ(r.c().settilesize[n].tlen, 0);
        CHECK_EQ(r.c().texture_info[n].width, 0);
    }
    CHECK_EQ(r.c().now_setimg.image, 0u);
    CHECK_EQ(r.c().now_setimg.w0, 0u);
    for (const emu64::TmemEntry& e : r.c().tmem_map)
        CHECK_EQ(e.addr, 0u);
    for (uintptr_t a : r.c().tlut_addresses)
        CHECK_EQ(a, 0u);
    CHECK_EQ(r.c().dirty, 0);
    CHECK_EQ(r.t->palettes[0].serial, palette);
    CHECK_EQ(entry(r.t, 0, 15), 0x8000);
    CHECK_EQ(r.t->buffers.size(), 1u);
    // The palette's address is forgotten: the same load loads again.
    r.command({settimg(RGBA, B16, 0), 0}, n64.data());
    r.command(settile({.tile = 7, .siz = B16, .tmem = 256}));
    r.command(loadtlut(7, 16));
    CHECK(r.t->palettes[0].serial != palette);
    sl_emu64_textures_reset(nullptr);
}

TEST_CASE("kit emu64 tiles: in a task, texels a draw of the task bound find its texture without being read") {
    Library library;
    Rdp r;
    std::vector<uint8_t> image = ramp(64);
    sl_emu64_tile d{};
    d.texels = image.data();
    d.width = 8;
    d.height = 4;
    d.format = SL_GX_TF_I8;
    // Tile 0 set to desc again, as each draw's setup sets it, and bound: its texture's id.
    const auto bound = [&](const sl_emu64_tile& desc) {
        REQUIRE_EQ(sl_emu64_set_tile(r.t, 0, &desc), 1);
        sl_texture_binding b;
        REQUIRE_EQ(sl_emu64_bind_tile(r.t, 0, &b), 1);
        return b.texture.id;
    };
    // The cache's texture for d's texels as they are now.
    const auto read = [&] {
        sl_gx_texture level{};
        level.format = SL_GX_TF_I8;
        level.width = 8;
        level.height = 4;
        level.data = image.data();
        level.size = 32;
        return sl_gx_texture_cache_get(r.t->cache, &level, 1).id;
    };

    sl_emu64_textures_frame(r.t);
    r.t->in_task = true;
    const uint32_t first = bound(d);
    CHECK_EQ(first, read());
    // Changed under the tile, the texels are not read again in the task.
    image[0] ^= 0xFF;
    CHECK_EQ(bound(d), first);
    CHECK(read() != first);
    // Another size or format finds another texture.
    sl_emu64_tile taller = d;
    taller.height = 8;
    CHECK(bound(taller) != first);
    sl_emu64_tile ia = d;
    ia.format = SL_GX_TF_IA8;
    CHECK(bound(ia) != first);
    // So does another palette at the same texels.
    const std::vector<uint16_t> red(256, 0xFC00), blue(256, 0x801F);
    sl_emu64_tile ci = d;
    ci.format = SL_GX_TF_CI8;
    REQUIRE_EQ(sl_emu64_load_palette(r.t, 0, red.data(), 256), 1);
    const uint32_t reds = bound(ci);
    CHECK_EQ(bound(ci), reds);
    REQUIRE_EQ(sl_emu64_load_palette(r.t, 0, blue.data(), 256), 1);
    CHECK(bound(ci) != reds);

    // Outside a task, and in one under validation, the texels are read again, as at every bind before.
    r.t->in_task = false;
    CHECK_EQ(bound(d), read());
    r.t->in_task = true;
    r.t->validate = true;
    image[1] ^= 0xFF;
    CHECK_EQ(bound(d), read());
    r.t->validate = false;
    // A task's end ends the table's use: the next task reads them again.
    r.t->in_task = false;
    sl_emu64_textures_frame(r.t);
    r.t->in_task = true;
    image[2] ^= 0xFF;
    const uint32_t next = bound(d);
    CHECK_EQ(next, read());
    image[3] ^= 0xFF;
    CHECK_EQ(bound(d), next);
    r.t->in_task = false;
}
