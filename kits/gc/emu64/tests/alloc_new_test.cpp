// SPDX-License-Identifier: GPL-3.0-or-later
// The kit's entry points make no call to the global operator new outside a host scope: a port sends what a game thread
// asks for there to its game's heap, so such a call changes the game's memory. This program replaces every form,
// counting the calls the test's thread makes while it is in the kit and outside a host scope, and runs tasks over each
// path: a compile, a kept program, static texels hashed and kept, a write over them, a refresh, a list outside every
// range calling static ones, and validation. It is its own executable because the replacement is process-wide.
#include <sonar/alloc.h>
#include <sonar/dev/render.h>
#include <sonar/kit/emu64/emu64.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

namespace {

thread_local bool in_kit = false;
std::atomic<int> calls{0};

void count() {
    if (in_kit && !sl_mem_is_in_host_scope())
        ++calls;
}

void* plain_new(std::size_t size) {
    count();
    return std::malloc(size ? size : 1);
}

// malloc gives no alignment beyond max_align_t, so an aligned form takes more and keeps malloc's pointer before the
// block it returns.
void* aligned_new(std::size_t size, std::align_val_t align) {
    count();
    const std::size_t a =
        static_cast<std::size_t>(align) < sizeof(void*) ? sizeof(void*) : static_cast<std::size_t>(align);
    void* raw = std::malloc(size + a + sizeof(void*));
    if (!raw)
        return nullptr;
    const std::uintptr_t start = reinterpret_cast<std::uintptr_t>(raw) + sizeof(void*);
    void* block = reinterpret_cast<void*>((start + a - 1) & ~(std::uintptr_t{a} - 1));
    std::memcpy(static_cast<char*>(block) - sizeof(void*), &raw, sizeof(void*));
    return block;
}

#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline))
#endif
void plain_delete(void* ptr) {
    std::free(ptr);
}

void aligned_delete(void* ptr) {
    if (!ptr)
        return;
    void* raw = nullptr;
    std::memcpy(&raw, static_cast<char*>(ptr) - sizeof(void*), sizeof(void*));
    std::free(raw);
}

void* must(void* ptr) {
    if (!ptr)
        throw std::bad_alloc();
    return ptr;
}

} // namespace

void* operator new(std::size_t size) { return must(plain_new(size)); }
void* operator new[](std::size_t size) { return must(plain_new(size)); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return plain_new(size); }
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept { return plain_new(size); }
void* operator new(std::size_t size, std::align_val_t align) { return must(aligned_new(size, align)); }
void* operator new[](std::size_t size, std::align_val_t align) { return must(aligned_new(size, align)); }
void* operator new(std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return aligned_new(size, align);
}
void* operator new[](std::size_t size, std::align_val_t align, const std::nothrow_t&) noexcept {
    return aligned_new(size, align);
}

void operator delete(void* ptr) noexcept { plain_delete(ptr); }
void operator delete[](void* ptr) noexcept { plain_delete(ptr); }
void operator delete(void* ptr, const std::nothrow_t&) noexcept { plain_delete(ptr); }
void operator delete[](void* ptr, const std::nothrow_t&) noexcept { plain_delete(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { plain_delete(ptr); }
void operator delete[](void* ptr, std::size_t) noexcept { plain_delete(ptr); }
void operator delete(void* ptr, std::align_val_t) noexcept { aligned_delete(ptr); }
void operator delete[](void* ptr, std::align_val_t) noexcept { aligned_delete(ptr); }
void operator delete(void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { aligned_delete(ptr); }
void operator delete[](void* ptr, std::align_val_t, const std::nothrow_t&) noexcept { aligned_delete(ptr); }
void operator delete(void* ptr, std::size_t, std::align_val_t) noexcept { aligned_delete(ptr); }
void operator delete[](void* ptr, std::size_t, std::align_val_t) noexcept { aligned_delete(ptr); }

namespace {

using Gfx = sl_emu64_gfx;

// Runs f as the kit, its calls to operator new counted.
template <class F>
void kit(F f) {
    in_kit = true;
    f();
    in_kit = false;
}

// sl_init and the null sink's render module for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "kit-emu64-new-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// gbi.h's Vtx as the port lays it out, and the N64's Mtx, as emu64_test.cpp has them.
struct Vtx {
    int16_t ob[3];
    uint16_t flag;
    int16_t tc[2];
    uint8_t cn[4];
};
struct N64Mtx {
    uint32_t words[16];
};

N64Mtx n64(const float (&m)[4][4]) {
    N64Mtx out{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float whole = std::floor(m[r][c]);
            const int k = 4 * c + r;
            const int shift = k % 2 == 0 ? 16 : 0;
            out.words[k / 2] |= uint32_t{static_cast<uint16_t>(static_cast<int16_t>(whole))} << shift;
            out.words[8 + k / 2] |= uint32_t{static_cast<uint16_t>((m[r][c] - whole) * 65536.0f)} << shift;
        }
    }
    return out;
}

constexpr uint32_t cmd(uint32_t byte) { return byte << 24; }
Gfx gfx(uint32_t w0, uintptr_t w1 = 0) { return Gfx{w0, w1}; }
uintptr_t addr(const void* p) { return reinterpret_cast<uintptr_t>(p); }
Gfx vtx(uint32_t v0, uint32_t n, const Vtx* at) { return gfx(cmd(0x01) | n << 12 | (v0 + n) << 1, addr(at)); }
Gfx tri1(uint32_t a, uint32_t b, uint32_t c) { return gfx(cmd(0x05) | a * 2 << 16 | b * 2 << 8 | c * 2); }
Gfx mtx(uint32_t type, const N64Mtx& m) { return gfx(cmd(0xDA) | type, addr(&m)); }
constexpr uint32_t mv_load = 0x03, proj_load = 0x06;
Gfx call(const std::vector<Gfx>& to) { return gfx(cmd(0xDE), addr(to.data())); }
Gfx prim(uint32_t color) { return gfx(cmd(0xFA), color); }
const Gfx end_dl = gfx(cmd(0xDF));

Vtx vertex(int16_t x, int16_t y, int16_t z) { return Vtx{{x, y, z}, 0, {0, 0}, {0, 0, 127, 0xFF}}; }

const float pp_rows[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -3, -4}, {0, 0, -1, 0}};
const float a_rows[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 2}, {0, 0, 1, 3}, {0, 0, 0, 1}};
const float b_rows[4][4] = {{1, 0, 0, 5}, {0, 1, 0, 6}, {0, 0, 1, 7}, {0, 0, 0, 1}};

// gsDPSetCombineLERP(TEXEL0, 0, SHADE, 0, 0, 0, 0, TEXEL0) in both cycles, and a Dolphin I8 image 16 x 4 set up in
// tile 0, as emu64_test.cpp has them.
const Gfx modulate =
    gfx(cmd(0xFC) | 1 << 20 | 4 << 15 | 7 << 12 | 7 << 9 | 1 << 5 | 4,
        15u << 28 | 15u << 24 | 7u << 21 | 7u << 18 | 7u << 15 | 7u << 12 | 1u << 9 | 7u << 6 | 7u << 3 | 1u);
constexpr size_t i8_bytes = 64;
void dolphin_i8(std::vector<Gfx>& list, const uint8_t* image) {
    list.push_back(gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 0 << 10 | 15, addr(image)));
    list.push_back(gfx(cmd(0xD2)));
    list.push_back(gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32));
}

// A task recorded into a frame begun and submitted here, the kit's part counted, and its draws.
uint32_t task(sl_emu64* emu, const Gfx* list) {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    kit([&] { sl_emu64_task(emu, frame, list); });
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    sl_resolved_frame r;
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    return r.draw_count;
}

uint64_t problems() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.problems + s.frames_invalid + s.overflows;
}

} // namespace

TEST_CASE("kit emu64 new: the replacement counts the thread in the kit outside a host scope, and nothing else") {
    // Calls of the functions themselves, which a compiler may not leave out as it may a new-expression's.
    calls = 0;
    ::operator delete(::operator new(4));
    CHECK_EQ(calls.load(), 0);
    kit([] { ::operator delete(::operator new(4)); });
    CHECK_EQ(calls.load(), 1);
    kit([] {
        sl_mem_host_scope_begin();
        ::operator delete(::operator new(4));
        sl_mem_host_scope_end();
    });
    CHECK_EQ(calls.load(), 1);
    kit([] { ::operator delete(::operator new(64, std::align_val_t{64}), std::align_val_t{64}); });
    CHECK_EQ(calls.load(), 2);
}

TEST_CASE("kit emu64 new: tasks make no call to the global operator new outside a host scope") {
    for (const uint32_t flags : {0u, SL_EMU64_VALIDATE}) {
        Library library;
        calls = 0;
        sl_emu64* emu = nullptr;
        kit([&] {
            const sl_emu64_desc desc{.flags = flags};
            emu = sl_emu64_create(&desc);
        });
        REQUIRE(emu != nullptr);

        const N64Mtx pp = n64(pp_rows), a = n64(a_rows), b = n64(b_rows);
        const std::vector<Vtx> verts = {vertex(1, 2, 3), vertex(4, 5, 6), vertex(7, 8, 9)};
        std::vector<uint8_t> images(2 * i8_bytes, 0x10);
        // A textured joint drawn twice with two images and a colour between, and a small untextured one.
        std::vector<Gfx> big = {modulate, gfx(cmd(0xD7) | 1), mtx(mv_load, a), vtx(0, 3, verts.data())};
        dolphin_i8(big, images.data());
        big.push_back(tri1(0, 1, 2));
        big.push_back(prim(0x10203040));
        dolphin_i8(big, images.data() + i8_bytes);
        big.push_back(tri1(0, 1, 2));
        big.push_back(end_dl);
        const std::vector<Gfx> small = {gfx(cmd(0xD7)), mtx(mv_load, b), vtx(0, 3, verts.data()), tri1(0, 1, 2),
                                        end_dl};
        const std::vector<Gfx> list = {mtx(proj_load, pp), call(big), call(small), call(big), end_dl};
        // The same calls from a list outside every range, compiled at each task.
        const std::vector<Gfx> loose = list;
        kit([&] {
            const std::vector<Gfx>* lists[] = {&big, &small, &list};
            for (const std::vector<Gfx>* range : lists)
                sl_emu64_static_range(emu, range->data(), range->data() + range->size());
            sl_emu64_static_range(emu, verts.data(), verts.data() + verts.size());
            sl_emu64_static_range(emu, images.data(), images.data() + images.size());
            sl_emu64_static_range(emu, &pp, &pp + 1);
            sl_emu64_static_range(emu, &a, &a + 1);
            sl_emu64_static_range(emu, &b, &b + 1);
        });

        CHECK_EQ(task(emu, list.data()), 5u); // compiled
        CHECK_EQ(task(emu, list.data()), 5u); // kept, the static texels' hashes kept
        images[0] = 0x11;
        kit([&] { sl_emu64_written(emu, images.data(), images.data() + 1); });
        CHECK_EQ(task(emu, list.data()), 5u); // the first image hashed again
        images[i8_bytes] = 0x21;
        kit([&] { sl_emu64_refresh(emu); });
        CHECK_EQ(task(emu, list.data()), 5u); // every static texels hashed again
        CHECK_EQ(task(emu, loose.data()), 5u);
        CHECK_EQ(task(emu, loose.data()), 5u);
        kit([&] { sl_emu64_destroy(emu); });
        CHECK_EQ(calls.load(), 0);
        CHECK_EQ(problems(), 0u);
    }
}
