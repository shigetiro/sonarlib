// SPDX-License-Identifier: GPL-3.0-or-later
// FIFO logs built in memory for tests, laid out as Dolphin's FifoDataFile writes them (dff.h).
#pragma once

#include <sonar/dev/gx_dff.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sonar::gx_test {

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
inline Log triangle_log() {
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

} // namespace sonar::gx_test
