// SPDX-License-Identifier: GPL-3.0-or-later
// GX FIFO-log reading (dff.h). The layout is that of Dolphin's Source/Core/Core/FifoPlayer/FifoDataFile.cpp
// (GPL-2.0-or-later): a 128-byte header, 64-byte frame records and 24-byte memory-update records, all packed.
#include <sonar/gx/dff.h>

#include <sonar/base/endian.h>

#include <bit>
#include <cstring>

namespace {

constexpr uint32_t magic = 0x0d01f1f0;
constexpr uint32_t newest_version = 6;
constexpr size_t header_size = 128;
constexpr size_t frame_size = 64;
constexpr size_t update_size = 24;
constexpr uint32_t mem1_retail = 24u << 20;
constexpr uint32_t mem2_retail = 64u << 20;
constexpr size_t tmem_bytes = 1u << 20;

// Each bank's offset and count fields in the header, and the most values it holds.
struct BankField {
    size_t offset, count;
    uint32_t most;
};
constexpr BankField bank_fields[SL_GX_DFF_BANK_COUNT] = {{12, 20, 256}, {24, 32, 256}, {36, 44, 4096}, {48, 56, 88}};

// Whether [offset, offset + size) lies within total bytes. Empty ranges always do, wherever they claim to be.
bool within(uint64_t offset, uint64_t size, size_t total) {
    return size == 0 || (offset <= total && size <= total - offset);
}

// Where size bytes at a physical address lie in memory, or nullptr. Addresses wrap within each memory's size, as
// Dolphin's FIFO player masks them; bit 28 picks MEM2.
uint8_t* locate(const sl_gx_dff_memory* memory, uint32_t address, size_t size) {
    if (!memory)
        return nullptr;
    const bool mem2 = (address & 0x10000000u) != 0;
    auto* base = static_cast<uint8_t*>(mem2 ? memory->mem2 : memory->mem1);
    const size_t total = mem2 ? memory->mem2_size : memory->mem1_size;
    if (!base || !std::has_single_bit(total))
        return nullptr;
    const size_t offset = address & (total - 1);
    return size <= total - offset ? base + offset : nullptr;
}

// FifoPlayer::WriteFramePart: the FIFO bytes before each update's position decode, then the update writes. A
// command cut short at a position waits there for the rest of its bytes; cut short at the frame's end, it fails.
sl_gx_dl_result play(const sl_gx_dff& dff, const sl_gx_dff_frame& frame, sl_gx_dff_memory& memory,
                     sl_gx_vertex_state& state, const sl_gx_dl_callbacks* callbacks, sl_gx_vertex* scratch,
                     uint32_t scratch_count, size_t& failed) {
    const auto* fifo = static_cast<const uint8_t*>(frame.fifo);
    size_t start = 0; // the first byte not yet decoded
    const auto decode_to = [&](size_t end, bool last) {
        size_t offset = 0;
        const sl_gx_dl_result r =
            sl_gx_dl_decode(fifo + start, end - start, &state, callbacks, scratch, scratch_count, &offset);
        if (r == SL_GX_DL_OK || (r == SL_GX_DL_TRUNCATED && !last)) {
            start = r == SL_GX_DL_OK ? end : start + offset;
            return SL_GX_DL_OK;
        }
        failed = start + offset;
        return r;
    };
    for (uint32_t i = 0; i < frame.update_count; ++i) {
        sl_gx_dff_update update;
        const sl_gx_dff_result read = sl_gx_dff_update_get(&dff, &frame, i, &update);
        if (read == SL_GX_DFF_OK && update.fifo_position > start) {
            if (const sl_gx_dl_result r = decode_to(update.fifo_position, false); r != SL_GX_DL_OK)
                return r;
        }
        if (read != SL_GX_DFF_OK || sl_gx_dff_memory_write(&memory, &update) != SL_GX_DFF_OK) {
            failed = read == SL_GX_DFF_OK ? update.fifo_position : start;
            return SL_GX_DL_BAD_ADDRESS;
        }
    }
    return decode_to(frame.fifo_size, true);
}

} // namespace

sl_gx_dff_result sl_gx_dff_open(const void* data, size_t size, sl_gx_dff* dff) {
    if (!dff || (!data && size))
        return SL_GX_DFF_INVALID_ARGUMENT;
    *dff = sl_gx_dff{};
    const auto* p = static_cast<const unsigned char*>(data);
    if (size < header_size || sl_load_le32(p) != magic)
        return SL_GX_DFF_NOT_A_LOG;
    if (sl_load_le32(p + 8) > newest_version)
        return SL_GX_DFF_UNSUPPORTED;

    sl_gx_dff d{};
    d.data = p;
    d.size = size;
    d.version = sl_load_le32(p + 4);
    d.frame_list = sl_load_le64(p + 60);
    d.frame_count = sl_load_le32(p + 68);
    d.flags = sl_load_le32(p + 72);
    if (!within(d.frame_list, uint64_t{d.frame_count} * frame_size, size))
        return SL_GX_DFF_TRUNCATED;
    for (int b = 0; b < SL_GX_DFF_BANK_COUNT; ++b) {
        const BankField& f = bank_fields[b];
        const uint32_t count = sl_load_le32(p + f.count);
        d.bank_offset[b] = sl_load_le64(p + f.offset);
        d.bank_count[b] = count < f.most ? count : f.most;
        if (!within(d.bank_offset[b], uint64_t{d.bank_count[b]} * 4, size))
            return SL_GX_DFF_TRUNCATED;
    }
    if (d.version >= 4) {
        const uint64_t offset = sl_load_le64(p + 76);
        const uint32_t bytes = sl_load_le32(p + 84);
        d.tmem_size = bytes < tmem_bytes ? bytes : tmem_bytes;
        if (!within(offset, d.tmem_size, size))
            return SL_GX_DFF_TRUNCATED;
        d.tmem = d.tmem_size ? p + offset : nullptr;
    }
    if (d.version >= 5) {
        d.mem1_size = sl_load_le32(p + 88);
        d.mem2_size = sl_load_le32(p + 92);
    } else {
        d.mem1_size = mem1_retail;
        d.mem2_size = mem2_retail;
    }
    if (d.version >= 6) {
        std::memcpy(d.game_id, p + 96, 8);
        d.game_id[8] = '\0';
    }
    *dff = d;
    return SL_GX_DFF_OK;
}

uint32_t sl_gx_dff_register(const sl_gx_dff* dff, sl_gx_dff_bank bank, uint32_t index) {
    if (!dff || !dff->data || static_cast<uint32_t>(bank) >= SL_GX_DFF_BANK_COUNT || index >= dff->bank_count[bank])
        return 0;
    return sl_load_le32(dff->data + dff->bank_offset[bank] + size_t{index} * 4);
}

void sl_gx_dff_vertex_state(const sl_gx_dff* dff, sl_gx_vertex_state* state) {
    if (!state)
        return;
    const auto cp = [dff](uint32_t reg) { return sl_gx_dff_register(dff, SL_GX_DFF_CP, reg); };
    state->vcd_lo = cp(0x50);
    state->vcd_hi = cp(0x60);
    state->matrix_index_a = cp(0x30);
    state->matrix_index_b = cp(0x40);
    for (uint32_t n = 0; n < 8; ++n) {
        state->vat_a[n] = cp(0x70 + n);
        state->vat_b[n] = cp(0x80 + n);
        state->vat_c[n] = cp(0x90 + n);
    }
    for (uint32_t i = 0; i < 16; ++i) {
        state->array_base[i] = cp(0xA0 + i);
        state->array_stride[i] = cp(0xB0 + i);
    }
}

void sl_gx_dff_register_state(const sl_gx_dff* dff, sl_gx_register_state* state) {
    if (!state)
        return;
    sl_gx_register_state_init(state);
    // Dolphin's FifoPlayer::ShouldLoadBP and ShouldLoadXF.
    const auto loads_bp = [](uint32_t reg) {
        switch (reg) {
        case 0x45: // draw done
        case 0x47: // PE token
        case 0x48: // PE token, with an interrupt
        case 0x52: // EFB copy
        case 0x63: // TMEM preload
        case 0x65: // TLUT load
        case 0x67: // performance counter
            return false;
        default: return true;
        }
    };
    const auto loads_xf = [](uint32_t reg) {
        return reg != 0x07 && !(reg >= 0x13 && reg <= 0x17) && !(reg >= 0x27 && reg <= 0x3E) &&
               !(reg >= 0x48 && reg <= 0x4F);
    };
    for (uint32_t reg = 0; reg < SL_GX_BP_REGISTER_COUNT; ++reg) {
        if (loads_bp(reg))
            sl_gx_register_bp_write(state, reg << 24 | (sl_gx_dff_register(dff, SL_GX_DFF_BP, reg) & 0xFFFFFF));
    }
    for (uint32_t reg = 0; reg < SL_GX_XF_REGISTER_COUNT; ++reg) {
        if (!loads_xf(reg))
            continue;
        const uint32_t v = sl_gx_dff_register(dff, SL_GX_DFF_XF_REGS, reg);
        const unsigned char be[4] = {static_cast<unsigned char>(v >> 24), static_cast<unsigned char>(v >> 16),
                                     static_cast<unsigned char>(v >> 8), static_cast<unsigned char>(v)};
        sl_gx_register_xf_write(state, 0x1000 + reg, be, 1);
    }
}

sl_gx_dff_result sl_gx_dff_frame_get(const sl_gx_dff* dff, uint32_t index, sl_gx_dff_frame* frame) {
    if (!dff || !dff->data || !frame || index >= dff->frame_count)
        return SL_GX_DFF_INVALID_ARGUMENT;
    *frame = sl_gx_dff_frame{};
    const unsigned char* r = dff->data + dff->frame_list + size_t{index} * frame_size;
    const uint64_t fifo = sl_load_le64(r);
    sl_gx_dff_frame f{};
    f.fifo_size = sl_load_le32(r + 8);
    f.fifo_start = sl_load_le32(r + 12);
    f.fifo_end = sl_load_le32(r + 16);
    f.updates = sl_load_le64(r + 20);
    f.update_count = sl_load_le32(r + 28);
    if (!within(fifo, f.fifo_size, dff->size) || !within(f.updates, uint64_t{f.update_count} * update_size, dff->size))
        return SL_GX_DFF_TRUNCATED;
    f.fifo = f.fifo_size ? dff->data + fifo : nullptr;
    *frame = f;
    return SL_GX_DFF_OK;
}

sl_gx_dff_result sl_gx_dff_update_get(const sl_gx_dff* dff, const sl_gx_dff_frame* frame, uint32_t index,
                                      sl_gx_dff_update* update) {
    if (!dff || !dff->data || !frame || !update || index >= frame->update_count)
        return SL_GX_DFF_INVALID_ARGUMENT;
    *update = sl_gx_dff_update{};
    // The frame came from sl_gx_dff_frame_get, which checked its update list; check again for a frame made by hand.
    if (!within(frame->updates, uint64_t{frame->update_count} * update_size, dff->size))
        return SL_GX_DFF_TRUNCATED;
    const unsigned char* r = dff->data + frame->updates + size_t{index} * update_size;
    const uint64_t data = sl_load_le64(r + 8);
    sl_gx_dff_update u{};
    u.fifo_position = sl_load_le32(r);
    u.address = sl_load_le32(r + 4);
    u.size = sl_load_le32(r + 16);
    u.type = r[20];
    if (!within(data, u.size, dff->size))
        return SL_GX_DFF_TRUNCATED;
    if (u.fifo_position > frame->fifo_size)
        return SL_GX_DFF_BAD_UPDATE;
    u.data = u.size ? dff->data + data : nullptr;
    *update = u;
    return SL_GX_DFF_OK;
}

size_t sl_gx_dff_memory_size(uint32_t size) { return std::bit_ceil(size_t{size}); }

const void* sl_gx_dff_memory_read(void* memory, uint32_t address, size_t size) {
    return locate(static_cast<const sl_gx_dff_memory*>(memory), address, size);
}

sl_gx_dff_result sl_gx_dff_memory_write(sl_gx_dff_memory* memory, const sl_gx_dff_update* update) {
    if (!memory || !update || (!update->data && update->size))
        return SL_GX_DFF_INVALID_ARGUMENT;
    uint8_t* p = locate(memory, update->address, update->size);
    if (!p)
        return SL_GX_DFF_BAD_UPDATE;
    if (update->size)
        std::memcpy(p, update->data, update->size);
    return SL_GX_DFF_OK;
}

sl_gx_dl_result sl_gx_dff_play(const sl_gx_dff* dff, const sl_gx_dff_frame* frame, sl_gx_dff_memory* memory,
                               sl_gx_vertex_state* state, const sl_gx_dl_callbacks* callbacks, sl_gx_vertex* scratch,
                               uint32_t scratch_count, size_t* error_offset) {
    size_t failed = 0;
    sl_gx_dl_result result = SL_GX_DL_INVALID_ARGUMENT;
    if (dff && frame && (frame->fifo || frame->fifo_size == 0) && memory && state)
        result = play(*dff, *frame, *memory, *state, callbacks, scratch, scratch_count, failed);
    if (result != SL_GX_DL_OK && error_offset)
        *error_offset = failed;
    return result;
}
