// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/adpcm.h>

#include "sl_test.hpp"

#include <array>
#include <cstring>
#include <vector>

namespace {

struct SplitMix64 {
    uint64_t state;
    uint64_t next() {
        uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
};

uint64_t fnv1a(const std::vector<int16_t>& samples) {
    uint64_t h = 0xcbf29ce484222325ull;
    for (const int16_t s : samples) {
        const auto u = static_cast<uint16_t>(s);
        for (const uint8_t byte : {static_cast<uint8_t>(u & 0xff), static_cast<uint8_t>(u >> 8)})
            h = (h ^ byte) * 0x100000001b3ull;
    }
    return h;
}

// The inputs adpcm_reference.py makes; it prints the expected values these tests hold.
struct DspVector {
    std::vector<uint8_t> data;
    std::array<int16_t, 16> coefs{};
};

DspVector dsp_vector() {
    SplitMix64 random{0x44535041};
    constexpr size_t frames = 40;
    DspVector v;
    for (size_t i = 0; i < frames * 8; ++i)
        v.data.push_back(static_cast<uint8_t>(random.next() & 0xff));
    for (size_t i = 0; i < 8; ++i) {
        const int c2 = static_cast<int>(random.next() % 3601) - 1800;
        const int limit = (2048 - c2) * 95 / 100;
        const int c1 = static_cast<int>(random.next() % static_cast<uint64_t>(2 * limit + 1)) - limit;
        v.coefs[i * 2] = static_cast<int16_t>(c1);
        v.coefs[i * 2 + 1] = static_cast<int16_t>(c2);
    }
    for (size_t f = 1; f < frames; ++f)
        if (f % 5)
            v.data[f * 8] = static_cast<uint8_t>((v.data[f * 8] & 0xf0) | (v.data[f * 8] % 12));
    return v;
}

std::vector<uint8_t> stream_vector() {
    SplitMix64 random{0x5354524d};
    std::vector<uint8_t> data;
    for (size_t b = 0; b < 64; ++b) {
        for (int i = 0; i < SL_STREAM_ADPCM_BLOCK_BYTES; ++i)
            data.push_back(static_cast<uint8_t>(random.next() & 0xff));
        data[b * 32 + 2] = data[b * 32];
        data[b * 32 + 3] = data[b * 32 + 1];
    }
    return data;
}

// One sample decoded from a one-frame sample whose header is `header` and first nibble `nibble`.
int16_t one(uint8_t header, uint8_t nibble, const int16_t coefs[16], int16_t yn1, int16_t yn2) {
    uint8_t frame[8] = {header, static_cast<uint8_t>(nibble << 4)};
    sl_dsp_adpcm_context context{header, yn1, yn2};
    uint32_t at = 2;
    int16_t out = 0;
    CHECK_EQ(sl_dsp_adpcm_decode(frame, sizeof frame, coefs, &context, &at, &out, 1), 1u);
    return out;
}

} // namespace

TEST_CASE("DSP-ADPCM decodes bit-exact to the reference model") {
    const DspVector v = dsp_vector();
    CHECK(v.coefs == (std::array<int16_t, 16>{-1253, -394, -1019, 465, 1175, 428, -189, 737, -16, -575, -717, -378,
                                              2288, -1671, 741, -1011}));
    std::vector<int16_t> out(600);
    sl_dsp_adpcm_context context{};
    uint32_t at = 0;
    const uint32_t n = sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, out.data(),
                                           static_cast<uint32_t>(out.size()));
    REQUIRE_EQ(n, 560u); // stops at the data's end
    out.resize(n);
    CHECK_EQ(at, 40u * 16);
    CHECK_EQ(fnv1a(out), 0xa6aef3aa5bcded7cull);
    const size_t spots[] = {0, 1, 13, 14, 15, 100, 300, 559};
    const int16_t expected[] = {-48, -24, -2, 1, -57, 12251, 2636, -24};
    for (int i = 0; i < 8; ++i)
        CHECK_EQ(out[spots[i]], expected[i]);
    CHECK_EQ(context.yn1, out[559]);
    CHECK_EQ(context.yn2, out[558]);
    CHECK_EQ(context.pred_scale, v.data[39 * 8]);
}

TEST_CASE("DSP-ADPCM scales signed nibbles, rounds its prediction and saturates") {
    const int16_t none[16] = {};
    CHECK_EQ(one(0x00, 0x7, none, 0, 0), 7);
    CHECK_EQ(one(0x00, 0x8, none, 0, 0), -8);
    CHECK_EQ(one(0x00, 0xf, none, 0, 0), -1);
    CHECK_EQ(one(0x0b, 0x7, none, 0, 0), 7 << 11);
    CHECK_EQ(one(0x0b, 0x9, none, 0, 0), -7 * 2048);
    CHECK_EQ(one(0x0c, 0x7, none, 0, 0), 7 << 12);
    CHECK_EQ(one(0x0d, 0x7, none, 0, 0), 32767);  // 7 << 13 is past 16 bits
    CHECK_EQ(one(0x0f, 0x8, none, 0, 0), -32768); // -8 << 15 too

    // Predictor 1 is (1024, 0): half of yn1, rounded by the 1024 added before the shift; floor toward -inf after.
    const int16_t half[16] = {0, 0, 1024, 0};
    CHECK_EQ(one(0x10, 0, half, 1, 0), 1); // (1024 + 1024) >> 11
    CHECK_EQ(one(0x10, 0, half, 3, 0), 2);
    CHECK_EQ(one(0x10, 0, half, -1, 0), 0); // (1024 - 1024) >> 11
    CHECK_EQ(one(0x10, 0, half, -3, 0), -1);
    // Predictor 7 reads coefs 14 and 15, with yn2 through the second.
    int16_t last[16] = {};
    last[14] = 2048;
    last[15] = -2048;
    CHECK_EQ(one(0x70, 0x1, last, 500, 200), 301);
    CHECK_EQ(one(0xf0, 0x1, last, 500, 200), 301); // bit 7 of the header is ignored
    CHECK_EQ(one(0x80, 0x1, last, 500, 200), 1);
    CHECK_EQ(one(0x70, 0x0, last, 32767, -32768), 32767);  // saturates high
    CHECK_EQ(one(0x70, 0x0, last, -32768, 32767), -32768); // and low
}

TEST_CASE("DSP-ADPCM walks nibble addresses and loads each frame's header") {
    // Frame 0 is header 0x00 and samples 1..14 by nibble; frame 1 is header 0x01 (scale 2) and samples 1, 2, ...
    std::vector<uint8_t> data = {0x00, 0x12, 0x34, 0x56, 0x70, 0x00, 0x00, 0x01,
                                 0x01, 0x12, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00};
    const int16_t none[16] = {};
    int16_t out[32] = {};

    // From a sample's address, the context's header applies until the next frame's is loaded.
    sl_dsp_adpcm_context context{0x02, 0, 0}; // scale 4 for the rest of frame 0
    uint32_t at = 3;
    CHECK_EQ(sl_dsp_adpcm_decode(data.data(), data.size(), none, &context, &at, out, 15), 15u);
    CHECK_EQ(out[0], 2 * 4);
    CHECK_EQ(out[5], 7 * 4);
    CHECK_EQ(out[12], 1 * 4);
    CHECK_EQ(out[13], 1 * 2); // frame 1's first sample, at its own scale
    CHECK_EQ(out[14], 2 * 2);
    CHECK_EQ(at, 16u + 4);
    CHECK_EQ(context.pred_scale, 0x01);

    // Starting on a header loads it first; either of its nibbles does.
    for (const uint32_t start : {16u, 17u}) {
        context = {0x0f, 0, 0};
        at = start;
        CHECK_EQ(sl_dsp_adpcm_decode(data.data(), data.size(), none, &context, &at, out, 3), 3u);
        CHECK_EQ(out[0], 2);
        CHECK_EQ(out[2], 3 * 2);
        CHECK_EQ(at, 21u);
    }

    // The data's end stops it, header or not; nothing past it is read.
    context = {};
    at = 30;
    CHECK_EQ(sl_dsp_adpcm_decode(data.data(), data.size(), none, &context, &at, out, 8), 2u);
    CHECK_EQ(at, 32u);
    CHECK_EQ(sl_dsp_adpcm_decode(data.data(), data.size(), none, &context, &at, out, 8), 0u);
    CHECK_EQ(at, 32u);
    CHECK_EQ(sl_dsp_adpcm_decode(data.data(), 8, none, &context, &at, out, 8), 0u);

    CHECK_EQ(sl_dsp_adpcm_nibble(0), 2u);
    CHECK_EQ(sl_dsp_adpcm_nibble(13), 15u);
    CHECK_EQ(sl_dsp_adpcm_nibble(14), 18u);
    for (uint32_t i = 0; i < 100; ++i)
        CHECK_EQ(sl_dsp_adpcm_index(sl_dsp_adpcm_nibble(i)), i);
    CHECK_EQ(sl_dsp_adpcm_index(16), 14u);
    CHECK_EQ(sl_dsp_adpcm_index(17), 14u);
}

TEST_CASE("DSP-ADPCM resumes from a saved context as if never stopped") {
    const DspVector v = dsp_vector();
    std::vector<int16_t> whole(560);
    sl_dsp_adpcm_context context{};
    uint32_t at = 0;
    sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, whole.data(), 560);

    // Split anywhere, including at frame edges: the second call continues the first exactly.
    for (const uint32_t split : {1u, 13u, 14u, 15u, 27u, 28u, 299u}) {
        std::vector<int16_t> parts(560);
        context = {};
        at = 0;
        const uint32_t first =
            sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, parts.data(), split);
        sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, parts.data() + first,
                            560 - first);
        CHECK(parts == whole);
    }

    // A loop: the context saved at the loop start, restored after decoding to the loop end, replays the loop.
    const uint32_t loop_start = 100;
    context = {};
    at = 0;
    std::vector<int16_t> scratch(560);
    sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, scratch.data(), loop_start);
    const sl_dsp_adpcm_context loop = context;
    const uint32_t loop_nibble = at;
    CHECK_EQ(loop_nibble, sl_dsp_adpcm_nibble(loop_start));
    sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, scratch.data(), 200);
    context = loop;
    at = loop_nibble;
    std::vector<int16_t> again(200);
    sl_dsp_adpcm_decode(v.data.data(), v.data.size(), v.coefs.data(), &context, &at, again.data(), 200);
    CHECK(std::memcmp(again.data(), whole.data() + loop_start, 200 * sizeof(int16_t)) == 0);
}

TEST_CASE("disc-stream ADPCM decodes bit-exact to FFmpeg's decoder") {
    const std::vector<uint8_t> data = stream_vector();
    std::vector<int16_t> out(64 * 56);
    sl_stream_adpcm_context context{};
    for (int b = 0; b < 64; ++b)
        sl_stream_adpcm_decode_block(&context, data.data() + b * 32, out.data() + b * 56);
    CHECK_EQ(fnv1a(out), 0xe0308da52750cab3ull);
    const size_t spots[] = {0, 1, 2, 3, 55, 56, 57, 1000, 1001, 3583};
    const int16_t expected[] = {-1, -2, -2, 2, 3, -2, 256, 1075, -2, 106};
    for (int i = 0; i < 10; ++i)
        CHECK_EQ(out[spots[i]], expected[i]);
}

TEST_CASE("disc-stream ADPCM splits its bytes by channel and keeps 6 bits of history") {
    // Filter 0: no prediction. Left reads low nibbles at its own shift, right high nibbles at its own.
    uint8_t block[32] = {0x00, 0x0c, 0x00, 0x0c};
    block[4] = 0x97; // left 7, right -7
    block[5] = 0x08; // left -8, right 0
    int16_t out[56] = {};
    sl_stream_adpcm_context context{};
    sl_stream_adpcm_decode_block(&context, block, out);
    CHECK_EQ(out[0], 7 * 4096);
    CHECK_EQ(out[1], -7);
    CHECK_EQ(out[2], -32768);
    CHECK_EQ(out[3], 0);
    CHECK_EQ(context.hist1[0], 0);
    CHECK_EQ(context.hist2[0], 0); // the last two frames were zero

    // Filter 1 predicts 60/64 of the last value, from the 6-bit-extended history; filters 4 to 15 predict nothing.
    context = {};
    context.hist1[0] = 64 * 1000;
    context.hist1[1] = 64 * 1000;
    uint8_t predict[32] = {0x10, 0x40, 0x10, 0x40};
    sl_stream_adpcm_decode_block(&context, predict, out);
    CHECK_EQ(out[0], 937); // (64000 * 60 + 32) >> 6 = 60000, then >> 6
    CHECK_EQ(out[1], 0);
    int32_t history = 64 * 1000;
    for (int i = 0; i < SL_STREAM_ADPCM_BLOCK_FRAMES; ++i) {
        history = (history * 60 + 32) >> 6;
        CHECK_EQ(out[i * 2], history >> 6);
    }
    CHECK_EQ(context.hist1[0], history);
    CHECK_EQ(context.hist1[1], 0);
}
