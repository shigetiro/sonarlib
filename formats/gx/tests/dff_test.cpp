// GX FIFO-log reading (dff.h): the header, register banks and texture memory of each version, frames and their
// memory updates, decoding a frame's FIFO bytes against the memory its updates write, playing a frame as Dolphin's
// FIFO player does, and the errors a damaged log gives, at every length it can be cut to.
#include <sonar/gx/dff.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_gx_dff_c(void);

namespace {

struct Update {
    uint32_t position, address, type;
    std::vector<uint8_t> data;
};

struct Frame {
    std::vector<uint8_t> fifo;
    uint32_t start = 0x00280000, end = 0x00290000;
    std::vector<Update> updates;
};

// A log as Dolphin lays one out, little-endian: header, frame list, banks, texture memory, then each frame's FIFO
// bytes, its update list and the updates' data.
struct Log {
    uint32_t version = 6, min_version = 1, flags = 0;
    uint32_t mem1 = 0x01800000, mem2 = 0x04000000;
    std::string game_id = "GZ2E01";
    uint32_t bank_counts[4] = {256, 256, 4096, 88};
    std::vector<uint32_t> banks[4];
    uint32_t tmem_size = 1u << 20;
    std::vector<Frame> frames;

    Log() {
        for (int b = 0; b < 4; ++b) {
            banks[b].resize(bank_counts[b]);
            for (uint32_t i = 0; i < bank_counts[b]; ++i)
                banks[b][i] = static_cast<uint32_t>(b) << 24 | i;
        }
    }

    std::vector<uint8_t> bytes() const {
        std::vector<uint8_t> out(128 + frames.size() * 64);
        const auto put32 = [&](size_t at, uint32_t v) {
            for (int i = 0; i < 4; ++i)
                out[at + static_cast<size_t>(i)] = static_cast<uint8_t>(v >> (8 * i));
        };
        const auto put64 = [&](size_t at, uint64_t v) {
            put32(at, static_cast<uint32_t>(v));
            put32(at + 4, static_cast<uint32_t>(v >> 32));
        };
        put32(0, 0x0d01f1f0);
        put32(4, version);
        put32(8, min_version);
        const size_t bank_fields[4][2] = {{12, 20}, {24, 32}, {36, 44}, {48, 56}};
        for (int b = 0; b < 4; ++b) {
            put64(bank_fields[b][0], out.size());
            put32(bank_fields[b][1], bank_counts[b]);
            for (uint32_t v : banks[b]) {
                out.resize(out.size() + 4);
                put32(out.size() - 4, v);
            }
        }
        put64(60, 128);
        put32(68, static_cast<uint32_t>(frames.size()));
        put32(72, flags);
        put64(76, out.size());
        put32(84, tmem_size);
        for (uint32_t i = 0; i < tmem_size; ++i)
            out.push_back(static_cast<uint8_t>(i * 7));
        put32(88, mem1);
        put32(92, mem2);
        std::memcpy(out.data() + 96, game_id.data(), game_id.size() < 8 ? game_id.size() : 8);
        for (size_t f = 0; f < frames.size(); ++f) {
            const Frame& frame = frames[f];
            const size_t record = 128 + f * 64;
            put64(record, out.size());
            put32(record + 8, static_cast<uint32_t>(frame.fifo.size()));
            put32(record + 12, frame.start);
            put32(record + 16, frame.end);
            out.insert(out.end(), frame.fifo.begin(), frame.fifo.end());
            const size_t list = out.size();
            put64(record + 20, list);
            put32(record + 28, static_cast<uint32_t>(frame.updates.size()));
            out.resize(out.size() + frame.updates.size() * 24);
            for (size_t u = 0; u < frame.updates.size(); ++u) {
                const Update& update = frame.updates[u];
                const size_t at = list + u * 24;
                put32(at, update.position);
                put32(at + 4, update.address);
                put64(at + 8, out.size());
                put32(at + 16, static_cast<uint32_t>(update.data.size()));
                out[at + 20] = static_cast<uint8_t>(update.type);
                out.insert(out.end(), update.data.begin(), update.data.end());
            }
        }
        return out;
    }
};

// A frame drawing one indexed triangle: positions from array 0 at physical 0x1000 (three XYZ s16 positions,
// written by the frame's one update), described by the log's CP bank.
Log triangle_log() {
    Log log;
    log.banks[1][0x50] = 2u << 9; // POS INDEX8
    log.banks[1][0x60] = 0;
    log.banks[1][0x70] = 1u | 3u << 1; // XYZ, s16, frac 0
    log.banks[1][0xA0] = 0x1000;
    log.banks[1][0xB0] = 6;
    Frame frame;
    frame.fifo = {0x61, 0x45, 0x00, 0x00, 0x02, 0x90, 0x00, 0x03, 0x00, 0x01, 0x02};
    Update update{5, 0x1000, SL_GX_DFF_VERTICES, {}};
    for (int v : {1, 2, 3, -4, 5, 6, 7, 8, -9}) {
        const auto u = static_cast<uint16_t>(v);
        update.data.push_back(static_cast<uint8_t>(u >> 8));
        update.data.push_back(static_cast<uint8_t>(u));
    }
    frame.updates.push_back(update);
    log.frames.push_back(frame);
    return log;
}

// Main memory as a replay sees it: MEM1 only, written by the updates applied so far.
struct Ram {
    std::vector<uint8_t> mem1 = std::vector<uint8_t>(0x10000);
    std::vector<uint32_t> bp;
    std::vector<sl_gx_vertex> drawn;
};

} // namespace

TEST_CASE("gx dff: a version 6 log opens with its header, banks and texture memory") {
    Log log;
    log.flags = SL_GX_DFF_WII;
    log.mem1 = 0x04000000;
    log.frames.resize(2);
    const std::vector<uint8_t> bytes = log.bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    CHECK_EQ(dff.version, 6u);
    CHECK_EQ(dff.flags, SL_GX_DFF_WII);
    CHECK_EQ(dff.frame_count, 2u);
    CHECK_EQ(dff.mem1_size, 0x04000000u);
    CHECK_EQ(dff.mem2_size, 0x04000000u);
    CHECK(std::string(dff.game_id) == "GZ2E01");
    CHECK_EQ(dff.tmem_size, size_t{1} << 20);
    REQUIRE(dff.tmem != nullptr);
    CHECK_EQ(static_cast<const uint8_t*>(dff.tmem)[3], 21u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_BP, 0x45), 0x45u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_CP, 0xA0), 0x010000A0u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_XF, 4095), 0x02000FFFu);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_XF_REGS, 87), 0x03000057u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_XF_REGS, 88), 0u);
    CHECK_EQ(sl_gx_dff_register(&dff, static_cast<sl_gx_dff_bank>(4), 0), 0u);
    CHECK_EQ(sl_gx_dff_register(nullptr, SL_GX_DFF_BP, 0), 0u);

    sl_gx_vertex_state state;
    sl_gx_dff_vertex_state(&dff, &state);
    CHECK_EQ(state.vcd_lo, 0x01000050u);
    CHECK_EQ(state.vat_c[7], 0x01000097u);
    CHECK_EQ(state.matrix_index_b, 0x01000040u);
    CHECK_EQ(state.array_stride[15], 0x010000BFu);
}

TEST_CASE("gx dff: the register state loads as Dolphin's FIFO player loads it") {
    Log log;
    log.banks[0][0xE3] = 0x00800123; // a konst color
    log.banks[0][0x45] = 0x00FFFFFF; // draw done, which is not loaded
    log.banks[3][0x3F] = 3;          // three texture coordinate generators
    log.banks[0][0x10] = 0xAB000010; // a top byte the GPU's registers do not hold
    const std::vector<uint8_t> bytes = log.bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    sl_gx_register_state state;
    std::memset(&state, 0xCD, sizeof state);
    sl_gx_dff_register_state(&dff, &state);

    // Each BP register holds its address, the bank's top byte dropped.
    CHECK_EQ(state.bp[0x00], 0x00u);
    CHECK_EQ(state.bp[0x44], 0x44u);
    CHECK_EQ(state.bp[0xF6], 0xF6u);
    CHECK_EQ(state.bp[0x10], 0x10u);
    CHECK_EQ(state.bp[0xBB], 0xBBu);
    for (uint32_t reg : {0x45u, 0x47u, 0x48u, 0x52u, 0x63u, 0x65u, 0x67u})
        CHECK_EQ(state.bp[reg], 0u);
    CHECK_EQ(state.bp[0x46], 0x46u);
    CHECK_EQ(state.bp[0x64], 0x64u);
    // The mask the bank holds limits the write after it, then clears.
    CHECK_EQ(state.bp[0xFF], 0xFEu);
    CHECK_EQ(state.bp[0xFE], 0xFFFFFFu);
    CHECK_EQ(state.tev_color[2], 0xE2u);
    CHECK_EQ(state.tev_color[3], 0u);
    CHECK_EQ(state.konst_color[3], 0x800123u);
    CHECK_EQ(state.konst_color[2], 0u);

    CHECK_EQ(state.xf[0x00], 0x03000000u);
    CHECK_EQ(state.xf[0x06], 0x03000006u);
    CHECK_EQ(state.xf[0x08], 0x03000008u);
    CHECK_EQ(state.xf[0x18], 0x03000018u);
    CHECK_EQ(state.xf[0x40], 0x03000040u);
    CHECK_EQ(state.xf[0x57], 0x03000057u);
    for (uint32_t reg = 0; reg < SL_GX_XF_REGISTER_COUNT; ++reg) {
        const bool unused =
            reg == 0x07 || (reg >= 0x13 && reg <= 0x17) || (reg >= 0x27 && reg <= 0x3E) || (reg >= 0x48 && reg <= 0x4F);
        if (unused)
            CHECK_EQ(state.xf[reg], 0u);
        else if (reg != 0x3F)
            CHECK_EQ(state.xf[reg], 0x03000000u | reg);
    }
    CHECK_EQ(state.xf[0x3F], 3u);
    sl_gx_material material;
    sl_gx_material_decode(&state, &material);
    CHECK_EQ(material.xf_texgen_count, 3);

    // A log without banks loads the starting state.
    sl_gx_register_state fresh;
    sl_gx_register_state_init(&fresh);
    sl_gx_dff_register_state(nullptr, &state);
    CHECK(std::memcmp(&state, &fresh, sizeof state) == 0);
    sl_gx_dff_register_state(&dff, nullptr);
}

TEST_CASE("gx dff: older versions read with the defaults of their time") {
    Log log;
    log.version = 3;
    log.mem1 = 0x04000000;
    std::vector<uint8_t> bytes = log.bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    CHECK(dff.tmem == nullptr);
    CHECK_EQ(dff.tmem_size, size_t{0});
    CHECK_EQ(dff.mem1_size, 0x01800000u);
    CHECK_EQ(dff.game_id[0], '\0');

    log.version = 5;
    bytes = log.bytes();
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    CHECK(dff.tmem != nullptr);
    CHECK_EQ(dff.mem1_size, 0x04000000u);
    CHECK_EQ(dff.game_id[0], '\0');

    // A newer writer that an older reader can still read opens; one that needs a newer reader does not.
    log.version = 7;
    bytes = log.bytes();
    CHECK_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    log.min_version = 7;
    bytes = log.bytes();
    CHECK_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_UNSUPPORTED);
}

TEST_CASE("gx dff: banks shorter than GX's read as zeros past their end, longer ones stop at it") {
    Log log;
    log.bank_counts[0] = 16;
    log.banks[0].resize(16);
    log.bank_counts[3] = 100;
    log.banks[3].resize(100, 0xFFFFFFFF);
    const std::vector<uint8_t> bytes = log.bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_BP, 15), 15u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_BP, 16), 0u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_XF_REGS, 87), 0x03000057u);
    CHECK_EQ(sl_gx_dff_register(&dff, SL_GX_DFF_XF_REGS, 88), 0u);
}

TEST_CASE("gx dff: a frame decodes against the memory its updates write") {
    const std::vector<uint8_t> bytes = triangle_log().bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    sl_gx_dff_frame frame;
    REQUIRE_EQ(sl_gx_dff_frame_get(&dff, 0, &frame), SL_GX_DFF_OK);
    CHECK_EQ(frame.fifo_size, 11u);
    CHECK_EQ(frame.fifo_start, 0x00280000u);
    CHECK_EQ(frame.fifo_end, 0x00290000u);
    REQUIRE_EQ(frame.update_count, 1u);
    sl_gx_dff_update update;
    REQUIRE_EQ(sl_gx_dff_update_get(&dff, &frame, 0, &update), SL_GX_DFF_OK);
    CHECK_EQ(update.fifo_position, 5u);
    CHECK_EQ(update.address, 0x1000u);
    CHECK_EQ(update.type, uint32_t{SL_GX_DFF_VERTICES});
    CHECK_EQ(update.size, 18u);

    // Replay: the FIFO up to the update, the update, then the rest.
    Ram ram;
    sl_gx_vertex_state state;
    sl_gx_dff_vertex_state(&dff, &state);
    sl_gx_dl_callbacks callbacks{};
    callbacks.user = &ram;
    callbacks.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        auto* r = static_cast<Ram*>(user);
        return address < r->mem1.size() && size <= r->mem1.size() - address ? r->mem1.data() + address : nullptr;
    };
    callbacks.bp = [](void* user, uint32_t value) {
        static_cast<Ram*>(user)->bp.push_back(value);
        return 0;
    };
    callbacks.draw = [](void* user, const sl_gx_draw* draw) {
        auto* r = static_cast<Ram*>(user);
        r->drawn.insert(r->drawn.end(), draw->vertices, draw->vertices + draw->vertex_count);
        return 0;
    };
    sl_gx_vertex scratch[3];
    const auto* fifo = static_cast<const uint8_t*>(frame.fifo);
    REQUIRE_EQ(sl_gx_dl_decode(fifo, update.fifo_position, &state, &callbacks, scratch, 3, nullptr), SL_GX_DL_OK);
    std::memcpy(ram.mem1.data() + update.address, update.data, update.size);
    REQUIRE_EQ(sl_gx_dl_decode(fifo + update.fifo_position, frame.fifo_size - update.fifo_position, &state, &callbacks,
                               scratch, 3, nullptr),
               SL_GX_DL_OK);
    CHECK((ram.bp == std::vector<uint32_t>{0x45000002}));
    REQUIRE_EQ(ram.drawn.size(), size_t{3});
    CHECK_EQ(ram.drawn[0].position[0], 1.0f);
    CHECK_EQ(ram.drawn[1].position[0], -4.0f);
    CHECK_EQ(ram.drawn[2].position[2], -9.0f);
}

namespace {

// What a played frame drew and wrote.
struct Played {
    sl_gx_dff_memory memory{};
    std::vector<uint32_t> bp;
    std::vector<sl_gx_vertex> drawn;
};

sl_gx_dl_result play(const sl_gx_dff& dff, uint32_t index, Played& played, size_t* offset = nullptr) {
    sl_gx_dff_frame frame;
    if (sl_gx_dff_frame_get(&dff, index, &frame) != SL_GX_DFF_OK)
        return SL_GX_DL_INVALID_ARGUMENT;
    sl_gx_vertex_state state;
    sl_gx_dff_vertex_state(&dff, &state);
    sl_gx_dl_callbacks callbacks{};
    callbacks.user = &played;
    callbacks.memory = [](void* user, uint32_t address, size_t size) {
        return sl_gx_dff_memory_read(&static_cast<Played*>(user)->memory, address, size);
    };
    callbacks.bp = [](void* user, uint32_t value) {
        static_cast<Played*>(user)->bp.push_back(value);
        return 0;
    };
    callbacks.draw = [](void* user, const sl_gx_draw* draw) {
        auto* p = static_cast<Played*>(user);
        p->drawn.insert(p->drawn.end(), draw->vertices, draw->vertices + draw->vertex_count);
        return 0;
    };
    sl_gx_vertex scratch[3];
    return sl_gx_dff_play(&dff, &frame, &played.memory, &state, &callbacks, scratch, 3, offset);
}

} // namespace

TEST_CASE("gx dff: a frame plays as Dolphin's FIFO player plays it") {
    std::vector<uint8_t> mem1(0x10000), mem2(0x100);
    // The update lands mid-draw: the draw waits for it. Its address wraps within the 64 KiB memory.
    Log log = triangle_log();
    log.frames[0].updates[0].position = 7;
    log.frames[0].updates[0].address = 0x00011000;
    Frame second = log.frames[0];
    second.updates.insert(second.updates.begin(), Update{0, 0x10000080, SL_GX_DFF_TEXTURE, {1, 2, 3, 4}});
    log.frames.push_back(second);
    std::vector<uint8_t> bytes = log.bytes();
    sl_gx_dff dff;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    {
        Played played;
        played.memory = {mem1.data(), mem1.size(), nullptr, 0};
        REQUIRE_EQ(play(dff, 0, played), SL_GX_DL_OK);
        CHECK((played.bp == std::vector<uint32_t>{0x45000002}));
        REQUIRE_EQ(played.drawn.size(), size_t{3});
        CHECK_EQ(played.drawn[0].position[0], 1.0f);
        CHECK_EQ(played.drawn[1].position[0], -4.0f);
        CHECK_EQ(played.drawn[2].position[2], -9.0f);
    }
    {
        // Bit 28 writes MEM2; without one, the update fails at its position, before any command decodes.
        Played played;
        played.memory = {mem1.data(), mem1.size(), mem2.data(), mem2.size()};
        REQUIRE_EQ(play(dff, 1, played), SL_GX_DL_OK);
        CHECK_EQ(mem2[0x80], 1);
        CHECK_EQ(mem2[0x83], 4);
        CHECK_EQ(played.drawn.size(), size_t{3});
        Played gamecube;
        gamecube.memory = {mem1.data(), mem1.size(), nullptr, 0};
        size_t offset = 99;
        CHECK_EQ(play(dff, 1, gamecube, &offset), SL_GX_DL_BAD_ADDRESS);
        CHECK_EQ(offset, size_t{0});
        CHECK(gamecube.bp.empty());
    }
    {
        // An update past memory's end fails at its position, after the commands before it.
        Played played;
        played.memory = {mem1.data(), 0x10, nullptr, 0};
        size_t offset = 99;
        CHECK_EQ(play(dff, 0, played, &offset), SL_GX_DL_BAD_ADDRESS);
        CHECK_EQ(offset, size_t{7});
        CHECK_EQ(played.bp.size(), size_t{1});
        CHECK(played.drawn.empty());
    }
    {
        // A command the frame's end cuts short fails at its start.
        log = triangle_log();
        log.frames[0].fifo.pop_back();
        bytes = log.bytes();
        REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
        Played played;
        played.memory = {mem1.data(), mem1.size(), nullptr, 0};
        size_t offset = 99;
        CHECK_EQ(play(dff, 0, played, &offset), SL_GX_DL_TRUNCATED);
        CHECK_EQ(offset, size_t{5});
        CHECK(played.drawn.empty());
    }
}

TEST_CASE("gx dff: memory wraps addresses within its power-of-two sizes") {
    CHECK_EQ(sl_gx_dff_memory_size(0x01800000), size_t{0x02000000});
    CHECK_EQ(sl_gx_dff_memory_size(0x04000000), size_t{0x04000000});
    std::vector<uint8_t> mem1(0x100), mem2(0x40);
    sl_gx_dff_memory memory{mem1.data(), mem1.size(), mem2.data(), mem2.size()};
    CHECK(sl_gx_dff_memory_read(&memory, 0x80000010, 0x10) == mem1.data() + 0x10); // cached addresses wrap too
    CHECK(sl_gx_dff_memory_read(&memory, 0x100000F0, 0x10) == mem2.data() + 0x30);
    CHECK(sl_gx_dff_memory_read(&memory, 0x000000F1, 0x10) == nullptr);
    CHECK(sl_gx_dff_memory_read(&memory, 0x000000F0, 0x10) == mem1.data() + 0xF0);
    CHECK(sl_gx_dff_memory_read(nullptr, 0, 0) == nullptr);
    const uint8_t bytes[2] = {9, 8};
    sl_gx_dff_update update{0, 0x000001FF, SL_GX_DFF_TEXTURE, bytes, 1};
    CHECK_EQ(sl_gx_dff_memory_write(&memory, &update), SL_GX_DFF_OK);
    CHECK_EQ(mem1[0xFF], 9);
    update.size = 2;
    CHECK_EQ(sl_gx_dff_memory_write(&memory, &update), SL_GX_DFF_BAD_UPDATE);
    memory.mem1_size = 0xC0; // not a power of two
    CHECK(sl_gx_dff_memory_read(&memory, 0, 1) == nullptr);
}

TEST_CASE("gx dff: damaged logs are refused") {
    sl_gx_dff dff;
    const uint8_t zeros[128] = {};
    CHECK_EQ(sl_gx_dff_open(zeros, sizeof zeros, &dff), SL_GX_DFF_NOT_A_LOG);
    std::vector<uint8_t> bytes = triangle_log().bytes();
    CHECK_EQ(sl_gx_dff_open(bytes.data(), 127, &dff), SL_GX_DFF_NOT_A_LOG);
    CHECK_EQ(sl_gx_dff_open(nullptr, 0, &dff), SL_GX_DFF_NOT_A_LOG);
    CHECK_EQ(sl_gx_dff_open(nullptr, 4, &dff), SL_GX_DFF_INVALID_ARGUMENT);
    CHECK_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), nullptr), SL_GX_DFF_INVALID_ARGUMENT);

    // An update positioned past its frame's FIFO bytes.
    Log late = triangle_log();
    late.frames[0].updates[0].position = 12;
    bytes = late.bytes();
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    sl_gx_dff_frame frame;
    REQUIRE_EQ(sl_gx_dff_frame_get(&dff, 0, &frame), SL_GX_DFF_OK);
    sl_gx_dff_update update;
    CHECK_EQ(sl_gx_dff_update_get(&dff, &frame, 0, &update), SL_GX_DFF_BAD_UPDATE);
    CHECK_EQ(sl_gx_dff_update_get(&dff, &frame, 1, &update), SL_GX_DFF_INVALID_ARGUMENT);
    CHECK_EQ(sl_gx_dff_frame_get(&dff, 1, &frame), SL_GX_DFF_INVALID_ARGUMENT);

    // A frame record pointing past the end.
    bytes = triangle_log().bytes();
    bytes[128 + 7] = 0x01;
    REQUIRE_EQ(sl_gx_dff_open(bytes.data(), bytes.size(), &dff), SL_GX_DFF_OK);
    CHECK_EQ(sl_gx_dff_frame_get(&dff, 0, &frame), SL_GX_DFF_TRUNCATED);
}

TEST_CASE("gx dff: a log cut at any length reads only what it holds") {
    // Version 3 has no texture memory, so its banks are the last of its state before the frames.
    for (uint32_t version : {3u, 6u}) {
        Log log = triangle_log();
        log.version = version;
        log.tmem_size = 64; // keeps the walk short
        const std::vector<uint8_t> whole = log.bytes();
        uint32_t whole_reads = 0;
        for (size_t size = 0; size <= whole.size(); ++size) {
            // A copy of just the prefix, so reading past it is a heap overflow the sanitizers catch.
            const std::vector<uint8_t> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size));
            sl_gx_dff dff;
            if (sl_gx_dff_open(cut.data(), cut.size(), &dff) != SL_GX_DFF_OK)
                continue;
            uint32_t reads = 0;
            // Each bank's last register and texture memory's last byte are the furthest the log's state reaches.
            const uint32_t last[SL_GX_DFF_BANK_COUNT] = {255, 255, 4095, 87};
            for (uint32_t b = 0; b < SL_GX_DFF_BANK_COUNT; ++b)
                reads += sl_gx_dff_register(&dff, static_cast<sl_gx_dff_bank>(b), last[b]) != 0 ? 1 : 0;
            if (dff.tmem_size)
                CHECK_EQ(static_cast<const uint8_t*>(dff.tmem)[dff.tmem_size - 1], uint8_t{(63 * 7) & 0xFF});
            sl_gx_dff_frame frame;
            for (uint32_t f = 0; f < dff.frame_count; ++f) {
                if (sl_gx_dff_frame_get(&dff, f, &frame) != SL_GX_DFF_OK)
                    continue;
                sl_gx_dff_update update;
                for (uint32_t u = 0; u < frame.update_count; ++u)
                    if (sl_gx_dff_update_get(&dff, &frame, u, &update) == SL_GX_DFF_OK) {
                        CHECK_EQ(static_cast<const uint8_t*>(update.data)[update.size - 1], 0xF7u);
                        ++reads;
                    }
            }
            if (size == whole.size())
                whole_reads = reads;
        }
        CHECK_EQ(whole_reads, 5u); // the four banks and the update
    }
}

TEST_CASE("gx dff: the header is valid C") { CHECK_EQ(sl_test_gx_dff_c(), 0); }
