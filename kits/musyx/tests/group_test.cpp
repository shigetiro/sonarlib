// SPDX-License-Identifier: GPL-3.0-or-later
// sl_musyx_group_to_host on synthetic groups in the console's form: an effects group and a song group of one
// project, a sample directory of a PCM16 sample and two DSP-ADPCM ones, and a pool with entries of each kind. The
// copies are read as MusyX 2.0's runtime reads them (pso-decomp af26353e60, src/musyx/runtime/), and each value it
// reads is compared with the value it reads from the console's buffers on the console. A push, a pop and a second
// push of one buffer are modeled on the runtime's data module, with the group's samples played through the kit.
// The console's buffers stay as they were, and each kind of buffer the runtime could not walk is refused.
#include <sonar/audio.h>
#include <sonar/base/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/dev/audio.h>
#include <sonar/endian.h>
#include <sonar/kit/musyx/layouts.h>
#include <sonar/kit/musyx/musyx.h>
#include <sonar/runtime.h>

#include "musyx_game.h"
#include "sl_test.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" void hwSyncSampleMem(void);

namespace {

constexpr uint16_t kFxGroup = 0x10;
constexpr uint16_t kSongGroup = 0x20;
constexpr uint32_t kPcmSamples = 4000;
constexpr uint32_t kAdpcmSamples = 2800;
constexpr uint32_t kAdpcmBytes = kAdpcmSamples / 14 * 8;
// Sample 7's blocks: one for each place a voice may start, the start clamped below the length.
constexpr uint32_t kBlocks = (kAdpcmSamples + 12) / 14 + 1;
// Where the case starts sample 7: in its block 3.
constexpr uint32_t kStart = 42;
constexpr uint32_t kFrame = 160;
// The ARAM address of the first sample stored: the zero buffer's 1280 bytes after the default base.
constexpr uint32_t kFirstSample = 0x4000 + 1280;
constexpr uint32_t kConsoleRate = 32029;

uint16_t h16(const void* p) {
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}
uint32_t h32(const void* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
uint16_t be16(const void* p) { return sl_load_be16(p); }
uint32_t be32(const void* p) { return sl_load_be32(p); }
uint16_t swap16(uint16_t v) { return static_cast<uint16_t>(v >> 8 | v << 8); }
const uint8_t* bytes(const void* p) { return static_cast<const uint8_t*>(p); }
uint8_t* bytes(void* p) { return static_cast<uint8_t*>(p); }
uint32_t off(size_t v) { return static_cast<uint32_t>(v); }
void set16(std::vector<uint8_t>& v, size_t at, uint32_t x) { sl_store_be16(&v[at], static_cast<uint16_t>(x)); }
void set32(std::vector<uint8_t>& v, size_t at, uint32_t x) { sl_store_be32(&v[at], x); }

// The console's bytes, built big-endian.
struct Be {
    std::vector<uint8_t> b;
    size_t size() const { return b.size(); }
    Be& u8(uint32_t v) {
        b.push_back(static_cast<uint8_t>(v));
        return *this;
    }
    Be& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    Be& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    Be& le32(uint32_t v) { return u8(v).u8(v >> 8).u8(v >> 16).u8(v >> 24); }
    Be& zeros(size_t n) {
        b.insert(b.end(), n, uint8_t{0});
        return *this;
    }
};

// Where make_console put the project's tables.
struct ProjectAt {
    size_t fx_macros = 0, fx_samples = 0, fx_curves = 0, fx_keymaps = 0, fx_layers = 0;
    size_t empty = 0, song_macros = 0, fx_table = 0, norm = 0, drum = 0, midi = 0;
};

// Where make_console put the pool's entries.
struct PoolAt {
    size_t macro[4] = {0, 0, 0, 0};
    size_t keymap = 0, layer = 0;
    size_t curve8 = 0, curve9 = 0, curve10 = 0, curve12 = 0, curve11 = 0;
};

// A group as a game gives sndPushGroup it: the console's project, sample directory, samples and pool.
struct Console {
    std::vector<uint8_t> project, sdir, samples, pool;
    ProjectAt prj;
    PoolAt pl;
};

// A SynthSeqPage, its reserved byte set.
void page(Be& b, uint32_t macro, uint32_t prio, uint32_t voices, uint32_t index) {
    b.u16(macro).u8(prio).u8(voices).u8(index).u8(0x5A);
}

// A SynthSDirData in the console's form, its ref_cnt and addr 0.
void sdir_entry(Be& b, uint32_t id, uint32_t offset, uint32_t info, uint32_t length, uint32_t loop,
                uint32_t loop_length, uint32_t extra) {
    b.u16(id).u16(0).u32(offset).u32(0).u32(info).u32(length).u32(loop).u32(loop_length).u32(extra);
}

// The coefficient pairs: predictor 1 gives the last sample again, the others are distinct.
uint32_t coef(uint32_t i, uint32_t j) { return i == 1 ? (j == 0 ? 0x0800u : 0u) : 0x8003u | i << 8 | j << 4; }

// An SNDADPCMinfo, or the start of a DSPADPCMplusInfo.
void adpcm_info(Be& b, uint32_t initial_ps, uint32_t loop_ps, uint32_t y0, uint32_t y1) {
    b.u16(8).u8(initial_ps).u8(loop_ps).u16(y0).u16(y1);
    for (uint32_t i = 0; i < 8; ++i)
        b.u16(coef(i, 0)).u16(coef(i, 1));
}

Console make_console() {
    Console c;
    {
        ProjectAt& at = c.prj;
        Be b;
        b.zeros(80); // the two groups' headers and the chain's end, set below
        at.fx_macros = b.size();
        b.u16(0x0001).u16(0x8002).u16(0x0003).u16(0xFFFF); // 1, then 2 to 3
        at.fx_samples = b.size();
        b.u16(0x0005).u16(0x8006).u16(0x0007).u16(0xFFFF);
        at.fx_curves = b.size();
        b.u16(0x8008).u16(0x000B).u16(0xFFFF); // 8 to 11
        at.fx_keymaps = b.size();
        b.u16(0x0001).u16(0xFFFF);
        at.fx_layers = b.size();
        b.u16(0x0002).u16(0xFFFF);
        at.empty = b.size();
        b.u16(0xFFFF);
        at.song_macros = b.size();
        b.u16(0x0004).u16(0xFFFF);
        at.fx_table = b.size();
        b.u16(3).u16(0x5A5A);
        for (uint32_t i = 0; i < 3; ++i)
            b.u16(i).u16(i + 1).u8(4).u8(0x40 + i).u8(0x7F).u8(0x40).u8(0x3C + i).u8(5);
        at.norm = b.size();
        page(b, 1, 2, 3, 0);
        page(b, 4, 5, 6, 1);
        page(b, 0xEEEE, 0, 0, 0xFF);
        at.drum = b.size();
        page(b, 4, 7, 8, 2);
        page(b, 0xDDDD, 1, 2, 0xFF);
        at.midi = b.size();
        b.u16(0x0100).u16(0x1234);
        for (uint32_t ch = 0; ch < 16; ++ch)
            b.u8(ch).u8(100 + ch).u8(64).u8(10 + ch).u8(20 + ch);
        b.u16(0xFFFF).u16(0xC3C3);
        c.project = b.b;
        // The effects group at 0, the song group at 32, and the chain's end at 72 with an ID the walk never reads.
        std::vector<uint8_t>& p = c.project;
        set32(p, 0, 32);
        set16(p, 4, kFxGroup);
        set16(p, 6, 1);
        set32(p, 8, off(at.fx_macros));
        set32(p, 12, off(at.fx_samples));
        set32(p, 16, off(at.fx_curves));
        set32(p, 20, off(at.fx_keymaps));
        set32(p, 24, off(at.fx_layers));
        set32(p, 28, off(at.fx_table));
        set32(p, 32, 72);
        set16(p, 36, kSongGroup);
        set16(p, 38, 0);
        set32(p, 40, off(at.song_macros));
        for (size_t f = 44; f < 60; f += 4)
            set32(p, f, off(at.empty));
        set32(p, 60, off(at.norm));
        set32(p, 64, off(at.drum));
        set32(p, 68, off(at.midi));
        set32(p, 72, 0xFFFFFFFFu);
        set16(p, 76, 0xABCD);
    }
    {
        // Sample 5 PCM16, 6 DSP-ADPCM, 7 DSP-ADPCM with its blocks; their ADPCM information after the end's ID.
        Be b;
        sdir_entry(b, 5, 0, 0x11223344, 2u << 24 | kPcmSamples, 0, kPcmSamples, 0);
        sdir_entry(b, 6, kPcmSamples * 2, 0x55667788, kAdpcmSamples, 0, 0, 100);
        sdir_entry(b, 7, kPcmSamples * 2 + kAdpcmBytes, 0x99AABBCC, 1u << 24 | kAdpcmSamples, 0, 0, 140);
        b.u16(0xFFFF).u16(0xE0E0);
        adpcm_info(b, 0x1B, 0x1B, 0x1234, 0xEDCC);
        adpcm_info(b, 0x1B, 0x2C, 0x0007, 0xFFF9);
        for (uint32_t k = 0; k < kBlocks; ++k) {
            if (k == 3)
                b.u16(6000).u16(6000).u8(0x1B).u8(0xA5);
            else
                b.u16(k * 97 + 0x8000).u16(0x10000 - k).u8(0x10 | (k & 7)).u8(0xA5);
        }
        c.sdir = b.b;
    }
    {
        // 8000 a sample; DSP-ADPCM of 8192 a sample; DSP-ADPCM whose frames 0 to 2 are loud and the rest 6000.
        Be b;
        for (uint32_t i = 0; i < kPcmSamples; ++i)
            b.u16(8000);
        for (uint32_t f = 0; f < kAdpcmSamples / 14; ++f)
            b.u8(0x1B).u8(f == 0 ? 0x40u : 0u).zeros(6);
        for (uint32_t f = 0; f < kAdpcmSamples / 14; ++f) {
            b.u8(0x1B);
            for (int i = 0; i < 7; ++i)
                b.u8(f < 3 ? 0x77u : 0u);
        }
        c.samples = b.b;
    }
    {
        PoolAt& at = c.pl;
        Be b;
        auto head = [&b](uint32_t next, uint32_t id) { b.u32(next).u16(id).u16(0); };
        auto step = [&b](uint32_t p0, uint32_t p1) { b.u32(p0).u32(p1); };
        b.zeros(16);
        // Macro 1 reads curve 9 as a linear envelope (0x0C) and curve 8 as a pitch envelope (0x20); macro 2 reads
        // curves 10 and 11 as volume tables (0x0D, 0x0F) and curve 0xFFFF, none (0x14); macro 3 reads curve 8 as a
        // DLS envelope (0x0C).
        at.macro[0] = b.size();
        head(32, 1);
        step(0x0C | 9u << 8, 0);
        step(0x20 | 8u << 8, 5);
        step(0, 0);
        at.macro[1] = b.size();
        head(32, 2);
        step(0x0D | 0x0Au << 24, 0);
        step(0x0F | 0x40u << 8 | 0x0Bu << 24, 0x2000);
        step(0x14 | 0xFFu << 24, 0xFF);
        at.macro[2] = b.size();
        head(24, 3);
        step(0x0C | 8u << 8 | 1u << 24, 0);
        step(0, 0);
        at.macro[3] = b.size();
        head(16, 4);
        step(0, 0);
        b.u32(0xFFFFFFFFu);
        at.keymap = b.size();
        head(8 + 1024, 0x4001);
        for (uint32_t k = 0; k < 128; ++k)
            b.u16(0x0100 + k).u8(k - 64).u8(k * 2).u16(k - 100).u8(0xAA).u8(0x55);
        b.u32(0xFFFFFFFFu);
        at.layer = b.size();
        head(8 + 4 + 24, 0x8002);
        b.u32(2);
        b.u16(0x0201).u8(0).u8(60).u8(0xFD).u8(100).u16(0xFFFB).u8(64).u8(1).u8(2).u8(3);
        b.u16(0x0202).u8(61).u8(127).u8(4).u8(90).u16(7).u8(10).u8(4).u8(5).u8(6);
        b.u32(0xFFFFFFFFu);
        // Curve 8 holds 8 bytes, a DLS envelope's two times, as bank 12's curve 8 does in PSO; the runtime reads
        // the rest of its 20 from curve 9's header and data.
        at.curve8 = b.size();
        head(16, 8);
        b.le32(0).le32(0x03E80000);
        at.curve9 = b.size();
        head(16, 9);
        b.u16(0x0102).u16(0x0304).u16(0x0506).u16(0x0708);
        at.curve10 = b.size();
        head(8 + 128, 10);
        for (uint32_t k = 0; k < 128; ++k)
            b.u8(k * 2 + 1);
        at.curve12 = b.size();
        head(16, 12);
        b.u8(0xDE).u8(0xAD).u8(0xBE).u8(0xEF).u8(0x01).u8(0x23).u8(0x45).u8(0x67);
        // Curve 11, a volume table of 16 bytes last in the pool: the runtime reads 108 bytes past the pool's end.
        at.curve11 = b.size();
        head(8 + 16, 11);
        for (uint32_t k = 0; k < 16; ++k)
            b.u8(0xF0 + k);
        b.u32(0xFFFFFFFFu);
        c.pool = b.b;
        set32(c.pool, 0, off(at.macro[0]));
        set32(c.pool, 4, off(at.curve8));
        set32(c.pool, 8, off(at.keymap));
        set32(c.pool, 12, off(at.layer));
    }
    return c;
}

sl_result to_host(const Console& c, uint16_t group, sl_musyx_group** out) {
    return sl_musyx_group_to_host(c.project.data(), c.project.size(), group, c.samples.data(), c.sdir.data(),
                                  c.sdir.size(), c.pool.empty() ? nullptr : c.pool.data(), c.pool.size(), out);
}

// The call's result, with *out checked: NULL on failure; the copies released on success.
sl_result result_of(const Console& c, uint16_t group) {
    sl_musyx_group unset{};
    sl_musyx_group* g = &unset;
    const sl_result r = to_host(c, group, &g);
    CHECK(r == SL_OK ? g != nullptr && g != &unset : g == nullptr);
    if (r == SL_OK && g != &unset)
        sl_musyx_group_release(g);
    return r;
}

// ---- The runtime's reads ------------------------------------------------------------------------------------

// GetPoolAddr (s_data.c:51-60) of the chain `kind`, in SynthPoolData's order, of a pool in the host's order.
const uint8_t* pool_addr(const void* pool, unsigned kind, uint16_t id) {
    if (!pool)
        return nullptr;
    const uint8_t* m = bytes(pool) + h32(bytes(pool) + 4 * kind);
    while (h32(m) != 0xFFFFFFFFu) {
        if (h16(m + 4) == id)
            return m;
        m += h32(m);
    }
    return nullptr;
}

// The same walk of the console's pool, as the console reads it.
const uint8_t* console_pool_addr(const std::vector<uint8_t>& pool, unsigned kind, uint16_t id) {
    size_t at = be32(&pool[4 * kind]);
    while (be32(&pool[at]) != 0xFFFFFFFFu) {
        if (be16(&pool[at + 4]) == id)
            return &pool[at];
        at += be32(&pool[at]);
    }
    return nullptr;
}

// A byte the console's runtime reads at `at` of its pool: zeros past the pool's end, as the copies hold.
uint8_t console_byte(const std::vector<uint8_t>& pool, size_t at) { return at < pool.size() ? pool[at] : 0; }

// mcmdSetADSR's reads of a linear envelope (synthmacros.c:327-330): four u16s, each swapped, `u16` their reads.
template <class U16>
std::array<uint16_t, 4> read_linear(const uint8_t* p, U16 u16) {
    return {swap16(u16(p)), swap16(u16(p + 2)), swap16(u16(p + 4)), swap16(u16(p + 6))};
}

// mcmdSetADSR's reads of a DLS envelope (synthmacros.c:333-348): its s32s a byte at a time, least significant
// first, and its u16s swapped, `u16` their reads.
struct Dls {
    uint32_t atime, dtime, ascale, dscale;
    uint16_t slevel, rtime;
};
template <class U16>
Dls read_dls(const uint8_t* p, U16 u16) {
    return Dls{sl_load_le32(p),      sl_load_le32(p + 4), sl_load_le32(p + 12),
               sl_load_le32(p + 16), swap16(u16(p + 8)),  swap16(u16(p + 10))};
}

// smpcmp (synthdata.c:652): the entries' IDs.
int smpcmp(const void* key, const void* entry) {
    return int{static_cast<const sl_musyx_sdir_entry*>(key)->id} -
           int{static_cast<const sl_musyx_sdir_entry*>(entry)->id};
}

// dataGetFX's sndBSearch of an effects table at FX_TAB's 10 bytes, by fxcmp (synthdata.c:745-765).
const uint8_t* find_fx(const uint8_t* tab, size_t num, uint16_t id) {
    return static_cast<const uint8_t*>(std::bsearch(&id, tab, num, 10, [](const void* key, const void* entry) {
        return int{*static_cast<const uint16_t*>(key)} - int{h16(entry)};
    }));
}

// ScanIDList (s_data.c:149-163) over a list in the host's order.
template <class F>
void scan(const uint8_t* p, F&& insert) {
    uint16_t v;
    while ((v = h16(p)) != 0xFFFF) {
        if (v & 0x8000) {
            for (uint32_t i = v & 0x3FFFu; i <= h16(p + 2); ++i)
                insert(static_cast<uint16_t>(i));
            p += 4;
        } else {
            insert(v);
            p += 2;
        }
    }
}

// ScanIDListReverse (s_data.c:166-192), its places counted in u16s.
template <class F>
void scan_reverse(const uint8_t* start, F&& remove) {
    auto at = [start](std::ptrdiff_t k) { return h16(start + 2 * k); };
    std::ptrdiff_t p = 0;
    if (at(0) == 0xFFFF)
        return;
    while (at(p) != 0xFFFF)
        ++p;
    --p;
    while (p >= 0) {
        if (p != 0 && (at(p - 1) & 0x8000)) {
            for (int16_t i = static_cast<int16_t>(at(p)); i >= static_cast<int16_t>(at(p - 1) & 0x3FFF); --i)
                remove(static_cast<uint16_t>(i));
            p -= 2;
        } else {
            remove(at(p));
            --p;
        }
    }
}

// MusyX 2.0's data module over a port's copies, as s_data.c and synthdata.c run it on the host: the directories
// pushed (dataSmpSDirs), the group stack (gs) and the effects tables (dataFXGroups). InsertData's look-ups of the
// macros, curves, keymaps and layers in the pool are counted, by the pool header's order.
struct Runtime {
    struct SDir {
        sl_musyx_sdir_entry* data;
        uint16_t num;
        const uint8_t* base;
    };
    struct Pushed {
        const uint8_t* g;
        const uint8_t* prj;
        sl_musyx_sdir_entry* sdir;
    };
    struct Fx {
        uint16_t gid;
        uint8_t* tab;
        uint16_t num;
    };
    std::vector<SDir> sdirs;
    std::vector<Pushed> gs;
    std::vector<Fx> fx;
    int found[4] = {0, 0, 0, 0};
    int missing = 0;

    // dataInsertSDir (synthdata.c:289-332).
    bool insert_sdir(sl_musyx_sdir_entry* sdir, const void* smp) {
        size_t i = 0;
        while (i < sdirs.size() && sdirs[i].data != sdir)
            ++i;
        if (i != sdirs.size())
            return true;
        if (sdirs.size() >= 128)
            return false;
        uint16_t n = 0;
        for (const sl_musyx_sdir_entry* s = sdir; s->id != 0xFFFF; ++s)
            ++n;
        for (uint16_t j = 0; j < n; ++j) {
            bool held = false;
            for (const SDir& d : sdirs)
                for (uint16_t k = 0; k < d.num; ++k)
                    held = held || d.data[k].id == sdir[j].id;
            sdir[j].ref_cnt = static_cast<uint16_t>(held ? 0xFFFF : 0);
        }
        sdirs.push_back({sdir, n, bytes(smp)});
        return true;
    }

    // dataAddSampleReference (synthdata.c:409-431). The runtime reads through NULL for an ID in no directory.
    void add_sample_reference(uint16_t sid) {
        for (SDir& d : sdirs)
            for (sl_musyx_sdir_entry* e = d.data; e->id != 0xFFFF; ++e)
                if (e->id == sid && e->ref_cnt != 0xFFFF) {
                    if (e->ref_cnt == 0) {
                        e->addr = e->offset + reinterpret_cast<uintptr_t>(d.base);
                        sl_musyx_sample_header* header = &e->header;
                        hwSaveSample(&header, &e->addr);
                    }
                    ++e->ref_cnt;
                    return;
                }
        ++missing;
    }

    // dataRemoveSampleReference (synthdata.c:439-456).
    void remove_sample_reference(uint16_t id) {
        for (SDir& d : sdirs)
            for (sl_musyx_sdir_entry* e = d.data; e->id != 0xFFFF; ++e)
                if (e->id == id && e->ref_cnt != 0xFFFF) {
                    if (--e->ref_cnt == 0)
                        hwRemoveSample(&e->header, static_cast<uint32_t>(e->addr));
                    return;
                }
    }

    // dataRemoveSDir (synthdata.c:343-397).
    void remove_sdir(sl_musyx_sdir_entry* sdir) {
        size_t index = 0;
        while (index < sdirs.size() && sdirs[index].data != sdir)
            ++index;
        if (index == sdirs.size())
            return;
        const sl_musyx_sdir_entry* data = sdir;
        while (data->id != 0xFFFF && (data->ref_cnt == 0xFFFF || data->ref_cnt == 0))
            ++data;
        if (data->id != 0xFFFF)
            return;
        for (data = sdir; data->id != 0xFFFF; ++data) {
            if (data->ref_cnt == 0xFFFF)
                continue;
            for (const SDir& other : sdirs) {
                if (other.data == sdir)
                    continue;
                uint16_t j = 0;
                for (; j < other.num; ++j)
                    if (data->id == other.data[j].id && other.data[j].ref_cnt == 0xFFFF) {
                        other.data[j].ref_cnt = 0;
                        break;
                    }
                if (j != other.num)
                    break;
            }
        }
        for (sl_musyx_sdir_entry* e = sdir; e->id != 0xFFFF; ++e)
            e->ref_cnt = 0;
        sdirs.erase(sdirs.begin() + static_cast<std::ptrdiff_t>(index));
    }

    // dataGetSample (synthdata.c:661-692): a binary search of each directory at SynthSDirData's size; extra_data
    // is left as it was for a sample with none.
    bool get_sample(uint16_t sid, sl_musyx_sample_info* info) {
        sl_musyx_sdir_entry key{};
        key.id = sid;
        for (SDir& d : sdirs) {
            auto* result = static_cast<sl_musyx_sdir_entry*>(
                std::bsearch(&key, d.data, d.num, sizeof(sl_musyx_sdir_entry), smpcmp));
            if (result && result->ref_cnt != 0xFFFF) {
                const sl_musyx_sample_header& header = result->header;
                info->info = header.info;
                info->addr = reinterpret_cast<void*>(result->addr);
                info->offset = 0;
                info->loop = header.loop_offset;
                info->length = header.length & 0xFFFFFFu;
                info->loop_length = header.loop_length;
                info->comp_type = static_cast<uint8_t>(header.length >> 24);
                if (result->extra_data)
                    info->extra_data = reinterpret_cast<uint8_t*>(&d.data->id) + result->extra_data;
                return true;
            }
        }
        return false;
    }

    // dataGetFX (synthdata.c:754-768).
    const uint8_t* get_fx(uint16_t fid) const {
        for (const Fx& f : fx)
            if (const uint8_t* e = find_fx(f.tab, f.num, fid))
                return e;
        return nullptr;
    }

    // InsertData's look-up (s_data.c:87-140) of an entry of the pool's chain `kind`.
    void look(const void* pool, unsigned kind, uint16_t id) {
        if (pool_addr(pool, kind, id))
            ++found[kind];
        else
            ++missing;
    }

    // sndPushGroup (s_data.c:212-240), hwTransAddr the identity.
    bool push(void* prj_data, uint16_t gid, const void* samples, void* sdir_data, const void* pool) {
        uint8_t* prj = bytes(prj_data);
        auto* sdir = static_cast<sl_musyx_sdir_entry*>(sdir_data);
        if (!sndActive || gs.size() >= 128)
            return false;
        for (uint8_t* g = prj; h32(g) != 0xFFFFFFFFu; g = prj + h32(g)) {
            if (h16(g + 4) != gid)
                continue;
            gs.push_back({g, prj, sdir});
            if (insert_sdir(sdir, samples))
                scan(prj + h32(g + 12), [this](uint16_t id) { add_sample_reference(id); });
            scan(prj + h32(g + 8), [this, pool](uint16_t id) { look(pool, 0, id); });
            scan(prj + h32(g + 16), [this, pool](uint16_t id) { look(pool, 1, id); });
            scan(prj + h32(g + 20), [this, pool](uint16_t id) { look(pool, 2, static_cast<uint16_t>(id | 0x4000)); });
            scan(prj + h32(g + 24), [this, pool](uint16_t id) { look(pool, 3, static_cast<uint16_t>(id | 0x8000)); });
            if (h16(g + 6) == 1)
                insert_fx(gid, prj + h32(g + 28));
            hwSyncSampleMem();
            return true;
        }
        return false;
    }

    // sndPopGroup (s_data.c:256-287), without killing emitters, songs and voices: the case's voices are its own.
    void pop() {
        const Pushed p = gs.back();
        gs.pop_back();
        scan_reverse(p.prj + h32(p.g + 12), [this](uint16_t id) { remove_sample_reference(id); });
        remove_sdir(p.sdir);
        if (h16(p.g + 6) == 1)
            for (size_t i = 0; i < fx.size(); ++i)
                if (fx[i].gid == h16(p.g + 4)) {
                    fx.erase(fx.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
    }

    // dataInsertFX (synthdata.c:463-487): each effect's vGroup set to 31.
    void insert_fx(uint16_t gid, uint8_t* fd) {
        for (const Fx& f : fx)
            if (f.gid == gid)
                return;
        if (fx.size() >= 128)
            return;
        const Fx f{gid, fd + 4, h16(fd)};
        for (size_t i = 0; i < f.num; ++i)
            f.tab[i * 10 + 9] = 31;
        fx.push_back(f);
    }
};

// ---- Playback -------------------------------------------------------------------------------------------------

// The library for one case, with the fake rest of MusyX cleared; the kit's shutdown at its end.
struct Library {
    Library() {
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        init.flags = SL_INIT_NO_LOG_FILE;
        started = sl_init(&init) == SL_OK;
        sl_test_musyx_game_reset();
    }
    ~Library() {
        sl_musyx_shutdown();
        sl_shutdown();
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    bool started = false;
};

struct Captured {
    std::vector<float> left;
    std::vector<float> right;
};
Captured g_captured;

void on_capture(void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t rate) {
    (void)user;
    (void)rate;
    for (uint32_t i = 0; i < frames && channels >= 2; ++i) {
        g_captured.left.push_back(samples[i * channels]);
        g_captured.right.push_back(samples[i * channels + 1]);
    }
}

// A constant `value` through the full envelope and the center's 0.7079 on left and right, in core's units.
double level(double value) { return value / 32768.0 * (32767.0 / 32768.0) * (23195.0 / 32768.0); }

// Plays `info` on voice `v` as synth starts one: the default envelope, polyphase source, no ITD, at pitch 1.0 and
// full volume from the center front, for six frames; then turns it off for two. Gives the lowest and highest
// sample of left and right from the third frame on. Returns false when a step failed.
bool play(int32_t v, uint16_t id, sl_musyx_sample_info info, float* low, float* high) {
    g_captured = Captured{};
    hwInitSamplePlayback(v, id, &info, 1, 100, 0, 1, 1);
    hwStart(v, 0);
    hwSetVolume(v, 0, 1.0f, 0x400000, 0, 0.0f, 0.0f);
    hwSetPitch(v, 0x1000);
    if (sl_audio_step(6) != SL_OK || g_captured.left.size() != 6u * kFrame)
        return false;
    *low = 1.0f;
    *high = -1.0f;
    for (size_t i = 2 * kFrame; i < g_captured.left.size(); ++i) {
        *low = std::fmin(*low, std::fmin(g_captured.left[i], g_captured.right[i]));
        *high = std::fmax(*high, std::fmax(g_captured.left[i], g_captured.right[i]));
    }
    hwOff(v);
    return sl_audio_step(2) == SL_OK;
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

} // namespace

TEST_CASE("kit musyx group: an effects group's header, ID lists and effects table in the host's order, the rest not") {
    const Console c = make_console();
    sl_musyx_group* g = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &g), SL_OK);
    REQUIRE(g != nullptr);
    CHECK_EQ(g->id, kFxGroup);
    CHECK(g->samples == c.samples.data());
    REQUIRE_EQ(g->project_size, c.project.size());
    const uint8_t* p = bytes(g->project);
    const uint8_t* q = c.project.data();

    // The group's header, as sndPushGroup reads it (s_data.c:216-230).
    CHECK_EQ(h32(p), 32u);
    CHECK_EQ(h16(p + 4), kFxGroup);
    CHECK_EQ(h16(p + 6), 1);
    for (size_t f = 8; f < 32; f += 4)
        CHECK_EQ(h32(p + f), be32(q + f));
    // Its five ID lists, to their ends (s_data.c:149-163).
    for (size_t at = c.prj.fx_macros; at < c.prj.empty; at += 2)
        CHECK_EQ(h16(p + at), be16(q + at));
    std::vector<uint16_t> samples;
    scan(p + h32(p + 12), [&samples](uint16_t id) { samples.push_back(id); });
    CHECK(samples == std::vector<uint16_t>({5, 6, 7}));
    // Its effects table, searched by dataGetFX at FX_TAB's 10 bytes.
    const uint8_t* fx = p + h32(p + 28);
    CHECK_EQ(h16(fx), 3);
    for (uint16_t id = 0; id < 3; ++id) {
        const uint8_t* e = find_fx(fx + 4, h16(fx), id);
        REQUIRE(e != nullptr);
        CHECK_EQ(h16(e + 2), id + 1);
        CHECK(std::memcmp(e + 4, q + (e - p) + 4, 6) == 0);
    }
    // The song group, its lists, pages and set-ups, and the chain's end: the console's bytes.
    CHECK(std::memcmp(p + 32, q + 32, 48) == 0);
    CHECK(std::memcmp(p + c.prj.empty, q + c.prj.empty, c.prj.fx_table - c.prj.empty) == 0);
    CHECK(std::memcmp(p + c.prj.norm, q + c.prj.norm, c.project.size() - c.prj.norm) == 0);
    sl_musyx_group_release(g);
}

TEST_CASE("kit musyx group: a song group's chain, header, ID lists, pages and MIDI set-ups in the host's order") {
    const Console c = make_console();
    sl_musyx_group* g = nullptr;
    REQUIRE_EQ(to_host(c, kSongGroup, &g), SL_OK);
    const uint8_t* p = bytes(g->project);
    const uint8_t* q = c.project.data();

    // sndPushGroup's walk (s_data.c:215-235): the effects group's nextOff and id, and no more of it.
    CHECK_EQ(h32(p), 32u);
    CHECK_EQ(h16(p + 4), kFxGroup);
    CHECK(std::memcmp(p + 6, q + 6, 26) == 0);
    const uint8_t* s = p + 32;
    CHECK_EQ(h32(s), 72u);
    CHECK_EQ(h16(s + 4), kSongGroup);
    CHECK_EQ(h16(s + 6), 0);
    for (size_t f = 8; f < 40; f += 4)
        CHECK_EQ(h32(s + f), be32(q + 32 + f));
    // The chain's end, and its ID, which the walk never reads.
    CHECK_EQ(h32(p + 72), 0xFFFFFFFFu);
    CHECK(std::memcmp(p + 76, q + 76, 4) == 0);
    std::vector<uint16_t> macros;
    scan(p + h32(s + 8), [&macros](uint16_t id) { macros.push_back(id); });
    CHECK(macros == std::vector<uint16_t>({4}));
    CHECK_EQ(h16(p + h32(s + 12)), 0xFFFF);

    // seqPlaySong's search of the set-ups by songId (s_data.c:311-322); their channels are bytes.
    const uint8_t* m = p + h32(s + 36);
    CHECK_EQ(h16(m), 0x0100);
    CHECK_EQ(h16(m + 2), 0x1234);
    CHECK(std::memcmp(m + 4, q + c.prj.midi + 4, 80) == 0);
    CHECK_EQ(h16(m + 84), 0xFFFF);
    // The pages to the one of index 0xFF (seq.c:408): the macro in the host's order, the rest bytes, the end's
    // macro not read and so as it was.
    const uint8_t* norm = p + h32(s + 28);
    const uint8_t* drum = p + h32(s + 32);
    CHECK_EQ(h16(norm), 1);
    CHECK_EQ(h16(norm + 6), 4);
    CHECK_EQ(norm[10], 1);
    CHECK_EQ(norm[16], 0xFF);
    CHECK(std::memcmp(norm + 2, q + c.prj.norm + 2, 4) == 0);
    CHECK(std::memcmp(norm + 12, q + c.prj.norm + 12, 6) == 0);
    CHECK_EQ(h16(drum), 4);
    CHECK_EQ(drum[4], 2);
    CHECK(std::memcmp(drum + 6, q + c.prj.drum + 6, 6) == 0);
    // The effects group's lists and table: the console's bytes.
    CHECK(std::memcmp(p + c.prj.fx_macros, q + c.prj.fx_macros, c.prj.empty - c.prj.fx_macros) == 0);
    CHECK(std::memcmp(p + c.prj.fx_table, q + c.prj.fx_table, c.prj.norm - c.prj.fx_table) == 0);
    sl_musyx_group_release(g);
}

TEST_CASE("kit musyx group: the pool laid out again, each entry read as the runtime reads it giving the console's") {
    const Console c = make_console();
    sl_musyx_group* g = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &g), SL_OK);
    const uint8_t* p = bytes(g->pool);
    REQUIRE(p != nullptr);
    auto host16 = [](const uint8_t* x) { return h16(x); };
    auto console16 = [](const uint8_t* x) { return be16(x); };

    // The chains in the header's order, each entry with room for what the runtime reads: the macros' 108 bytes;
    // the curves' 336, curve 8 at a DLS envelope's 20 and curve 11 at a volume table's 128; the keymap's 2056, its
    // 2044 read; and the layer's 40.
    CHECK_EQ(h32(p), 16u);
    CHECK_EQ(h32(p + 4), 124u);
    CHECK_EQ(h32(p + 8), 460u);
    CHECK_EQ(h32(p + 12), 2516u);
    CHECK_EQ(g->pool_size, size_t{2556});

    // The macros: each step's two u32s, as the macro processor reads them (synthmacros.c:1437-1438).
    for (uint16_t id = 1; id <= 4; ++id) {
        const uint8_t* m = pool_addr(p, 0, id);
        const uint8_t* n = console_pool_addr(c.pool, 0, id);
        REQUIRE(m != nullptr);
        REQUIRE(n != nullptr);
        CHECK_EQ(h32(m), be32(n));
        int differ = 0;
        for (size_t at = 8; at < h32(m); at += 4)
            differ += h32(m + at) != be32(n + at);
        CHECK_EQ(differ, 0);
    }
    CHECK(pool_addr(p, 0, 5) == nullptr);

    // Curve 9, a linear envelope.
    {
        const std::array<uint16_t, 4> host = read_linear(pool_addr(p, 1, 9) + 8, host16);
        const std::array<uint16_t, 4> console = read_linear(console_pool_addr(c.pool, 1, 9) + 8, console16);
        CHECK(host == console);
        CHECK_EQ(host[0], 0x0201);
        CHECK_EQ(host[3], 0x0807);
    }
    // Curve 8, a DLS envelope read past its 8 bytes, into curve 9's header and data.
    {
        const Dls host = read_dls(pool_addr(p, 1, 8) + 8, host16);
        const Dls console = read_dls(console_pool_addr(c.pool, 1, 8) + 8, console16);
        CHECK_EQ(host.atime, console.atime);
        CHECK_EQ(host.dtime, console.dtime);
        CHECK_EQ(host.slevel, console.slevel);
        CHECK_EQ(host.rtime, console.rtime);
        CHECK_EQ(host.ascale, console.ascale);
        CHECK_EQ(host.dscale, console.dscale);
        CHECK_EQ(host.atime, 0u);
        CHECK_EQ(host.dtime, 0x03E80000u);
        CHECK_EQ(host.slevel, 0);
        CHECK_EQ(host.rtime, 0x1000);
        CHECK_EQ(host.ascale, 0x900u);
        CHECK_EQ(host.dscale, 0x04030201u);
    }
    // Curves 10 and 11, volume tables of 128 bytes (synthmacros.c:488-491): curve 11's last 108 past the pool's
    // end, zeros.
    for (const uint16_t id : {uint16_t{10}, uint16_t{11}}) {
        const uint8_t* t = pool_addr(p, 1, id);
        REQUIRE(t != nullptr);
        const size_t at = static_cast<size_t>(console_pool_addr(c.pool, 1, id) - c.pool.data()) + 8;
        int differ = 0;
        for (size_t k = 0; k < 128; ++k)
            differ += t[8 + k] != console_byte(c.pool, at + k);
        CHECK_EQ(differ, 0);
    }
    CHECK_EQ(c.pool.size() - (c.pl.curve11 + 8), size_t{20});
    CHECK_EQ(pool_addr(p, 1, 11)[8 + 20], 0);
    // Curve 12, which no macro reads: its bytes as they were.
    CHECK(std::memcmp(pool_addr(p, 1, 12) + 8, &c.pool[c.pl.curve12 + 8], 8) == 0);
    CHECK(pool_addr(p, 1, 13) == nullptr);

    // The keymap, as InsertData names it (s_data.c:103): keys 0 to 127 whole, and keys 128 to 255's panning
    // from the console's bytes after it, zeros past the pool's end.
    {
        const uint8_t* k = pool_addr(p, 2, 0x4001);
        REQUIRE(k != nullptr);
        k += 8;
        const uint8_t* n = &c.pool[c.pl.keymap + 8];
        int differ = 0;
        for (size_t key = 0; key < 128; ++key) {
            differ += h16(k + key * 8) != be16(n + key * 8);
            differ += k[key * 8 + 2] != n[key * 8 + 2];
            differ += k[key * 8 + 3] != n[key * 8 + 3];
            differ += h16(k + key * 8 + 4) != be16(n + key * 8 + 4);
        }
        int past = 0;
        for (size_t key = 128; key < 256; ++key) {
            const size_t at = c.pl.keymap + 8 + key * 8 + 3;
            differ += k[key * 8 + 3] != console_byte(c.pool, at);
            past += at >= c.pool.size();
        }
        CHECK_EQ(differ, 0);
        CHECK_EQ(h16(k + 5 * 8), 0x0105);
        CHECK_EQ(past, 96);
    }
    // The layer, as InsertData names it (s_data.c:115): its count and its entries.
    {
        const uint8_t* l = pool_addr(p, 3, 0x8002);
        REQUIRE(l != nullptr);
        l += 8;
        const uint8_t* n = &c.pool[c.pl.layer + 8];
        CHECK_EQ(h32(l), 2u);
        for (size_t e = 0; e < 2; ++e) {
            const uint8_t* a = l + 4 + e * 12;
            const uint8_t* b = n + 4 + e * 12;
            CHECK_EQ(h16(a), be16(b));
            CHECK(std::memcmp(a + 2, b + 2, 4) == 0);
            CHECK_EQ(h16(a + 6), be16(b + 6));
            CHECK(std::memcmp(a + 8, b + 8, 4) == 0);
        }
        CHECK_EQ(static_cast<int16_t>(h16(l + 4 + 6)), -5);
    }
    sl_musyx_group_release(g);
}

TEST_CASE("kit musyx group: the sample directory at SynthSDirData's host size, searched and read as the runtime does") {
    const Console c = make_console();
    sl_musyx_group* g = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &g), SL_OK);
    const size_t grow = 3 * (sizeof(sl_musyx_sdir_entry) - 32);
    CHECK_EQ(g->sdir_size, c.sdir.size() + grow);
    const auto* s = static_cast<const sl_musyx_sdir_entry*>(g->sdir);

    // dataInsertSDir's count, to the ID 0xFFFF (synthdata.c:301-303).
    uint16_t n = 0;
    while (s[n].id != 0xFFFF)
        ++n;
    CHECK_EQ(n, 3);
    for (uint16_t i = 0; i < 3; ++i) {
        const uint8_t* e = &c.sdir[i * 32u];
        sl_musyx_sdir_entry key{};
        key.id = be16(e);
        const auto* r = static_cast<const sl_musyx_sdir_entry*>(std::bsearch(&key, s, n, sizeof *s, smpcmp));
        REQUIRE(r == s + i);
        CHECK_EQ(r->ref_cnt, be16(e + 2));
        CHECK_EQ(r->offset, be32(e + 4));
        CHECK_EQ(r->addr, uintptr_t{be32(e + 8)});
        CHECK_EQ(r->header.info, be32(e + 12));
        CHECK_EQ(r->header.length, be32(e + 16));
        CHECK_EQ(r->header.loop_offset, be32(e + 20));
        CHECK_EQ(r->header.loop_length, be32(e + 24));
        const uint32_t extra = be32(e + 28);
        CHECK_EQ(r->extra_data, extra == 0 ? 0u : extra + static_cast<uint32_t>(grow));
    }
    // The bytes after the entries, moved by their growth.
    CHECK_EQ(h16(bytes(g->sdir) + 3 * sizeof *s), 0xFFFF);
    CHECK(std::memcmp(bytes(g->sdir) + 3 * sizeof *s + 2, &c.sdir[98], 2) == 0);

    // Sample 6's SNDADPCMinfo and sample 7's DSPADPCMplusInfo, where dataGetSample puts them (synthdata.c:682-683),
    // as the layer reads them (the kit's dspctrl.c, hw_dspctrl.c:537).
    const auto* a = reinterpret_cast<const sl_musyx_adpcm_info*>(bytes(g->sdir) + s[1].extra_data);
    const auto* b = reinterpret_cast<const sl_musyx_adpcm_plus_info*>(bytes(g->sdir) + s[2].extra_data);
    const uint8_t* ca = &c.sdir[100];
    const uint8_t* cb = &c.sdir[140];
    CHECK_EQ(a->num_coef, be16(ca));
    CHECK_EQ(a->initial_ps, ca[2]);
    CHECK_EQ(a->loop_ps, ca[3]);
    CHECK_EQ(a->loop_y0, static_cast<int16_t>(be16(ca + 4)));
    CHECK_EQ(a->loop_y1, static_cast<int16_t>(be16(ca + 6)));
    CHECK_EQ(b->num_coef, be16(cb));
    CHECK_EQ(b->initial_ps, cb[2]);
    CHECK_EQ(b->loop_ps, cb[3]);
    CHECK_EQ(b->loop_y0, static_cast<int16_t>(be16(cb + 4)));
    CHECK_EQ(b->loop_y1, static_cast<int16_t>(be16(cb + 6)));
    int differ = 0;
    for (size_t i = 0; i < 8; ++i)
        for (size_t j = 0; j < 2; ++j) {
            differ += a->coef_tab[i][j] != static_cast<int16_t>(be16(ca + 8 + 4 * i + 2 * j));
            differ += b->coef_tab[i][j] != static_cast<int16_t>(be16(cb + 8 + 4 * i + 2 * j));
        }
    const sl_musyx_adpcm_block* blk = b->blk;
    for (size_t k = 0; k < kBlocks; ++k) {
        const uint8_t* cblk = cb + 40 + 6 * k;
        differ += blk[k].y0 != static_cast<int16_t>(be16(cblk));
        differ += blk[k].y1 != static_cast<int16_t>(be16(cblk + 2));
        differ += blk[k].ps != cblk[4];
        differ += blk[k].reserved != cblk[5];
    }
    CHECK_EQ(differ, 0);
    CHECK_EQ(a->coef_tab[1][0], 0x0800);
    CHECK_EQ(blk[3].y0, 6000);
    CHECK_EQ(blk[kBlocks - 1].reserved, 0xA5);
    sl_musyx_group_release(g);
}

TEST_CASE("kit musyx group: the console's buffers are only read, and a buffer converted twice gives the same copies") {
    const Console c = make_console();
    const Console given = c;
    sl_musyx_group* a = nullptr;
    sl_musyx_group* b = nullptr;
    REQUIRE_EQ(to_host(given, kFxGroup, &a), SL_OK);
    REQUIRE_EQ(to_host(given, kFxGroup, &b), SL_OK);
    CHECK(given.project == c.project);
    CHECK(given.sdir == c.sdir);
    CHECK(given.samples == c.samples);
    CHECK(given.pool == c.pool);
    CHECK(a->project != b->project);
    REQUIRE_EQ(a->project_size, b->project_size);
    REQUIRE_EQ(a->sdir_size, b->sdir_size);
    REQUIRE_EQ(a->pool_size, b->pool_size);
    CHECK(std::memcmp(a->project, b->project, a->project_size) == 0);
    CHECK(std::memcmp(a->sdir, b->sdir, a->sdir_size) == 0);
    CHECK(std::memcmp(a->pool, b->pool, a->pool_size) == 0);
    sl_musyx_group_release(b);
    sl_musyx_group_release(a);

    // With no pool, sndPushGroup's NULL pool.
    Console bare = c;
    bare.pool.clear();
    REQUIRE_EQ(to_host(bare, kFxGroup, &a), SL_OK);
    CHECK(a->pool == nullptr);
    CHECK_EQ(a->pool_size, size_t{0});
    sl_musyx_group_release(a);
}

TEST_CASE("kit musyx group: pushed, popped and pushed again as MusyX's data module runs, its samples played") {
    Library library;
    REQUIRE(library.started);
    g_captured = Captured{};
    sl_audio_desc audio{};
    audio.sink = SL_AUDIO_SINK_NULL;
    audio.pacing = SL_AUDIO_PACE_MANUAL;
    audio.console_rate = kConsoleRate;
    audio.frame_samples = kFrame;
    audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
    audio.capture_fn = on_capture;
    REQUIRE_EQ(sl_audio_init(&audio), SL_OK);
    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    sndActive = 1;

    const Console console = make_console();
    const Console c = console; // the game's buffers
    Runtime rt;
    sl_musyx_group* first = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &first), SL_OK);
    const std::vector<uint8_t> project(bytes(first->project), bytes(first->project) + first->project_size);
    const std::vector<uint8_t> sdir(bytes(first->sdir), bytes(first->sdir) + first->sdir_size);
    const std::vector<uint8_t> pool(bytes(first->pool), bytes(first->pool) + first->pool_size);

    // The push: every ID the group names found in the copies, each sample saved once, each effect's vGroup set.
    REQUIRE(rt.push(first->project, first->id, first->samples, first->sdir, first->pool));
    CHECK_EQ(rt.missing, 0);
    CHECK_EQ(rt.found[0], 3);
    CHECK_EQ(rt.found[1], 4);
    CHECK_EQ(rt.found[2], 1);
    CHECK_EQ(rt.found[3], 1);
    auto* s = static_cast<sl_musyx_sdir_entry*>(first->sdir);
    for (size_t i = 0; i < 3; ++i)
        CHECK_EQ(s[i].ref_cnt, 1);
    const uintptr_t aram = s[0].addr;
    CHECK_EQ(aram, uintptr_t{kFirstSample});
    CHECK_EQ(s[1].addr, aram + kPcmSamples * 2);
    CHECK_EQ(s[2].addr, aram + kPcmSamples * 2 + kAdpcmBytes);
    const uint8_t* fx = bytes(first->project) + c.prj.fx_table + 4;
    for (size_t i = 0; i < 3; ++i) {
        CHECK_EQ(fx[i * 10 + 9], 31);
        CHECK_EQ(c.project[c.prj.fx_table + 4 + i * 10 + 9], 5);
    }
    CHECK(rt.get_fx(1) == fx + 10);

    // Its samples through dataGetSample and the kit: PCM16, DSP-ADPCM from its start, and DSP-ADPCM from the block
    // of sample 42, whose context only the block's entry holds.
    sl_musyx_sample_info info{};
    float low = 0.0f;
    float high = 0.0f;
    REQUIRE(rt.get_sample(5, &info));
    CHECK_EQ(info.comp_type, 2);
    CHECK_EQ(info.length, kPcmSamples);
    CHECK_EQ(info.loop_length, kPcmSamples);
    CHECK(info.extra_data == nullptr);
    REQUIRE(play(0, 5, info, &low, &high));
    CHECK_NEAR(low, level(8000), level(8000) * 0.01);
    CHECK_NEAR(high, level(8000), level(8000) * 0.01);
    REQUIRE(rt.get_sample(6, &info));
    CHECK_EQ(info.comp_type, 0);
    CHECK(info.extra_data == bytes(first->sdir) + s[1].extra_data);
    REQUIRE(play(1, 6, info, &low, &high));
    CHECK_NEAR(low, level(8192), level(8192) * 0.01);
    CHECK_NEAR(high, level(8192), level(8192) * 0.01);
    REQUIRE(rt.get_sample(7, &info));
    CHECK_EQ(info.comp_type, 1);
    info.offset = kStart;
    REQUIRE(play(2, 7, info, &low, &high));
    CHECK_NEAR(low, level(6000), level(6000) * 0.01);
    CHECK_NEAR(high, level(6000), level(6000) * 0.01);

    // The pop: each sample removed, last first, the directory and the effects table dropped.
    rt.pop();
    CHECK(rt.gs.empty());
    CHECK(rt.sdirs.empty());
    CHECK(rt.fx.empty());
    for (size_t i = 0; i < 3; ++i)
        CHECK_EQ(s[i].ref_cnt, 0);
    sl_musyx_group_release(first);
    CHECK(c.project == console.project);
    CHECK(c.sdir == console.sdir);
    CHECK(c.pool == console.pool);

    // The same buffers pushed again: the same copies, their samples saved where the first push saved them.
    sl_musyx_group* second = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &second), SL_OK);
    REQUIRE_EQ(second->project_size, project.size());
    REQUIRE_EQ(second->sdir_size, sdir.size());
    REQUIRE_EQ(second->pool_size, pool.size());
    CHECK(std::memcmp(second->project, project.data(), project.size()) == 0);
    CHECK(std::memcmp(second->sdir, sdir.data(), sdir.size()) == 0);
    CHECK(std::memcmp(second->pool, pool.data(), pool.size()) == 0);
    REQUIRE(rt.push(second->project, second->id, second->samples, second->sdir, second->pool));
    auto* t = static_cast<sl_musyx_sdir_entry*>(second->sdir);
    CHECK_EQ(t[0].addr, aram);
    CHECK_EQ(t[2].addr, aram + kPcmSamples * 2 + kAdpcmBytes);
    REQUIRE(rt.get_sample(6, &info));
    REQUIRE(play(3, 6, info, &low, &high));
    CHECK_NEAR(low, level(8192), level(8192) * 0.01);
    CHECK_NEAR(high, level(8192), level(8192) * 0.01);

    // And converted and pushed while its copies are still pushed: a directory of its own, whose entries
    // dataInsertSDir leaves to the first's (synthdata.c:305-316), which keep the one saved copy of each sample.
    sl_musyx_group* third = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &third), SL_OK);
    REQUIRE(rt.push(third->project, third->id, third->samples, third->sdir, third->pool));
    auto* u = static_cast<sl_musyx_sdir_entry*>(third->sdir);
    CHECK_EQ(rt.sdirs.size(), size_t{2});
    for (size_t i = 0; i < 3; ++i) {
        CHECK_EQ(u[i].ref_cnt, 0xFFFF);
        CHECK_EQ(u[i].addr, uintptr_t{0});
        CHECK_EQ(t[i].ref_cnt, 2);
    }
    REQUIRE(rt.get_sample(6, &info));
    CHECK(info.addr == reinterpret_cast<void*>(t[1].addr));
    rt.pop();
    for (size_t i = 0; i < 3; ++i) {
        CHECK_EQ(t[i].ref_cnt, 1);
        CHECK_EQ(u[i].ref_cnt, 0);
    }
    rt.pop();
    for (size_t i = 0; i < 3; ++i)
        CHECK_EQ(t[i].ref_cnt, 0);
    sl_musyx_group_release(third);
    sl_musyx_group_release(second);

    // Every sample removed: one more push saves them at the first push's addresses again.
    sl_musyx_group* fourth = nullptr;
    REQUIRE_EQ(to_host(c, kFxGroup, &fourth), SL_OK);
    REQUIRE(rt.push(fourth->project, fourth->id, fourth->samples, fourth->sdir, fourth->pool));
    CHECK_EQ(static_cast<sl_musyx_sdir_entry*>(fourth->sdir)[0].addr, aram);
    rt.pop();
    sl_musyx_group_release(fourth);
    CHECK(c.project == console.project);
    CHECK(c.sdir == console.sdir);
    CHECK(c.samples == console.samples);
    CHECK(c.pool == console.pool);

    sl_musyx_shutdown();
    sl_audio_shutdown();
}

TEST_CASE("kit musyx group: buffers the runtime would read past or never finish walking are refused, *out NULL") {
    const Console c = make_console();
    sl_musyx_group unset{};
    sl_musyx_group* g = &unset;

    // The arguments.
    CHECK_EQ(sl_musyx_group_to_host(nullptr, 0, kFxGroup, nullptr, c.sdir.data(), c.sdir.size(), nullptr, 0, &g),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK(g == nullptr);
    g = &unset;
    CHECK_EQ(sl_musyx_group_to_host(c.project.data(), c.project.size(), kFxGroup, nullptr, nullptr, 0, nullptr, 0, &g),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK(g == nullptr);
    CHECK_EQ(sl_musyx_group_to_host(c.project.data(), c.project.size(), kFxGroup, nullptr, c.sdir.data(), c.sdir.size(),
                                    nullptr, 0, nullptr),
             SL_ERROR_INVALID_ARGUMENT);
    g = &unset;
    CHECK_EQ(sl_musyx_group_to_host(c.project.data(), c.project.size(), kFxGroup, nullptr, c.sdir.data(), c.sdir.size(),
                                    nullptr, 16, &g),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK(g == nullptr);
    g = &unset;
    CHECK_EQ(sl_musyx_group_to_host(c.project.data(), c.project.size(), kFxGroup, nullptr, c.sdir.data(), c.sdir.size(),
                                    c.pool.data(), 15, &g),
             SL_ERROR_INVALID_ARGUMENT);
    CHECK(g == nullptr);

    // The sample directory: no end, an entry cut short, extraData inside the entries, ADPCM information past the
    // end, and an odd extraData, which the host cannot read where the layer reads it.
    {
        Console d = c;
        d.sdir.resize(96);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
        d.sdir.resize(40);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set32(d.sdir, 32 + 28, 40);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
        set32(d.sdir, 32 + 28, off(c.sdir.size() - 26));
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
        set32(d.sdir, 32 + 28, 101);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_UNSUPPORTED);
    }

    // The project: no such group; a chain that leaves the project or loops; a range to 0xFFFF, which never ends,
    // in the group pushed only; an odd list; a list over the header's fields; an effects table over the lists.
    CHECK_EQ(result_of(c, 0x30), SL_ERROR_NOT_FOUND);
    {
        Console d = c;
        set32(d.project, 0, 1000);
        CHECK_EQ(result_of(d, kSongGroup), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(result_of(d, kFxGroup), SL_OK);
        set32(d.project, 0, 0);
        CHECK_EQ(result_of(d, kSongGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set16(d.project, c.prj.fx_macros + 4, 0xFFFF);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(result_of(d, kSongGroup), SL_OK);
    }
    {
        Console d = c;
        set32(d.project, 8, off(c.prj.fx_macros + 1));
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_UNSUPPORTED);
        set32(d.project, 8, 8);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set32(d.project, 28, off(c.prj.fx_macros));
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }

    // The pool: a nextOff under 8, a next entry past the end, a chain past the end, a layer past the end, and a
    // chain at offset 0, where GetPoolAddr would walk the header, named by the effects group only.
    {
        Console d = c;
        set32(d.pool, c.pl.macro[0], 4);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set32(d.pool, c.pl.macro[3], 2000);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set32(d.pool, 8, 5000);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set32(d.pool, c.pl.layer + 8, 1000);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
    }
    {
        Console d = c;
        set32(d.pool, 12, 0);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(result_of(d, kSongGroup), SL_OK);
    }

    // A curve the macros read in two ways: as a linear envelope and a table, and as linear and DLS. A curve the
    // pool lacks may be named both ways.
    {
        Console d = c;
        set32(d.pool, c.pl.macro[1] + 8, 0x0D | 0x09u << 24);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_UNSUPPORTED);
    }
    {
        Console d = c;
        set32(d.pool, c.pl.macro[2] + 8, 0x0C | 9u << 8 | 1u << 24);
        CHECK_EQ(result_of(d, kFxGroup), SL_ERROR_UNSUPPORTED);
    }
    {
        Console d = c;
        set32(d.pool, c.pl.macro[1] + 8, 0x0D | 0x77u << 24);
        set32(d.pool, c.pl.macro[2] + 8, 0x0C | 0x77u << 8);
        CHECK_EQ(result_of(d, kFxGroup), SL_OK);
    }
}

TEST_CASE("kit musyx group: either allocation failing gives SL_ERROR_OUT_OF_MEMORY and frees the other") {
    const Console c = make_console();
    const uint64_t live = sl_mem_stats().bytes_live;
    sl_mem_set_allocator(&budgeted);
    for (int n = 0; n < 2; ++n) {
        budget = n;
        CHECK_EQ(result_of(c, kFxGroup), SL_ERROR_OUT_OF_MEMORY);
        CHECK_EQ(sl_mem_stats().bytes_live, live);
    }
    budget = 2;
    CHECK_EQ(result_of(c, kFxGroup), SL_OK);
    CHECK_EQ(sl_mem_stats().bytes_live, live);
    budget = 1 << 20;
    sl_mem_set_allocator(nullptr);
}
