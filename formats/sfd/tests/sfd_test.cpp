// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/fmt/sfd/sfd.h>
#include <sonar/fs.h>
#include <sonar/sonar.h>
#include "../src/mpeg1_decoder.hpp"
#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>

extern "C" int sl_test_sfd_c(void);

namespace {

// 3-frame 16x16 @ 29.97 fps MPEG-1 Video ES (I=red, B=green, P=blue).
constexpr uint8_t kMpeg1SampleEs[119] = {
    0x00, 0x00, 0x01, 0xB3, 0x01, 0x00, 0x10, 0x14, 0xFF, 0xFF, 0xE0, 0x18, 0x00, 0x00, 0x01, 0xB8, 0x00,
    0x08, 0x00, 0x40, 0x00, 0x00, 0x01, 0x00, 0x00, 0x0F, 0xFF, 0xF8, 0x00, 0x00, 0x01, 0x01, 0x13, 0xF2,
    0x14, 0xA5, 0x2F, 0x99, 0xBF, 0x70, 0x80, 0x00, 0x00, 0x01, 0xB3, 0x01, 0x00, 0x10, 0x14, 0xFF, 0xFF,
    0xE0, 0x18, 0x00, 0x00, 0x01, 0xB8, 0x00, 0x08, 0x00, 0x80, 0x00, 0x00, 0x01, 0x00, 0x00, 0x4F, 0xFF,
    0xF8, 0x00, 0x00, 0x01, 0x01, 0x13, 0xF9, 0x45, 0x29, 0x4B, 0xF7, 0x0B, 0xCD, 0x80, 0x00, 0x00, 0x01,
    0x00, 0x00, 0x1F, 0xFF, 0xF8, 0x88, 0x00, 0x00, 0x01, 0x01, 0x12, 0x79, 0x80, 0x80, 0x01, 0x01, 0x02,
    0x00, 0x04, 0x04, 0x08, 0x00, 0x10, 0x10, 0x20, 0x00, 0x40, 0x40, 0x81, 0x71, 0x02, 0x04, 0x00, 0x0C,
};

} // namespace

TEST_CASE("sfd.h compiles as C") { REQUIRE_EQ(sl_test_sfd_c(), 0); }

TEST_CASE("empty SFD playlist ends cleanly") {
    REQUIRE_EQ(sl_init(nullptr), SL_OK);
    sl_fs_desc fs{};
    fs.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    sl_sfd_player* p = sl_sfd_open(nullptr);
    if (p) {
        int32_t ended = 0;
        REQUIRE_EQ(sl_sfd_next_frame(p, nullptr, 0, 0, nullptr, nullptr, &ended), SL_OK);
        CHECK_EQ(ended, 1);
        ended = 0;
        REQUIRE_EQ(sl_sfd_next_frame_rgb565(p, nullptr, 0, 0, nullptr, nullptr, &ended), SL_OK);
        CHECK_EQ(ended, 1);
        CHECK_EQ(sl_sfd_queue(p, ""), SL_ERROR_INVALID_ARGUMENT);
        sl_sfd_close(p);
    }
    sl_shutdown();
}

TEST_CASE("Mpeg1Decoder decodes raw ES I/B/P frames to RGBA8 and RGB565") {
    sonar::sfd::Mpeg1Decoder dec;
    REQUIRE(dec.open_memory(kMpeg1SampleEs, sizeof kMpeg1SampleEs));
    CHECK_EQ(dec.width(), 16u);
    CHECK_EQ(dec.height(), 16u);
    CHECK(std::fabs(dec.fps() - 29.97f) < 0.05f);

    // Frame 0: red
    const auto* f0 = dec.next_frame();
    REQUIRE(f0 != nullptr);
    uint8_t rgba[16 * 16 * 4]{};
    sonar::sfd::Mpeg1Decoder::yuv_to_rgba8(*f0, 16, 16, dec.mb_width(), rgba, 16, 16);
    CHECK(rgba[0] > 200u);
    CHECK(rgba[1] < 40u);
    CHECK(rgba[2] < 40u);
    CHECK_EQ(rgba[3], 255u);

    uint16_t rgb565[8 * 8]{};
    sonar::sfd::Mpeg1Decoder::yuv_to_rgb565(*f0, 16, 16, dec.mb_width(), rgb565, 8, 8);
    CHECK(((rgb565[0] >> 11) & 31u) >= 26u);
    CHECK(((rgb565[0] >> 5) & 63u) <= 10u);
    CHECK((rgb565[0] & 31u) <= 5u);

    // Frame 1: green (B-frame, decoded to ~(124, 191, 0) at qscale=2)
    const auto* f1 = dec.next_frame();
    REQUIRE(f1 != nullptr);
    sonar::sfd::Mpeg1Decoder::yuv_to_rgba8(*f1, 16, 16, dec.mb_width(), rgba, 16, 16);
    CHECK(rgba[1] > 170u);
    CHECK(rgba[1] > rgba[0]);
    CHECK(rgba[2] < 20u);

    // Frame 2: blue (reordered reference P-frame)
    const auto* f2 = dec.next_frame();
    REQUIRE(f2 != nullptr);
    sonar::sfd::Mpeg1Decoder::yuv_to_rgba8(*f2, 16, 16, dec.mb_width(), rgba, 16, 16);
    CHECK(rgba[0] < 40u);
    CHECK(rgba[1] < 40u);
    CHECK(rgba[2] > 200u);

    CHECK(dec.next_frame() == nullptr);
}

TEST_CASE("Mpeg1Decoder demuxes MPEG-1 Program Stream video PES packets") {
    // Wrap kMpeg1SampleEs in an MPEG-1 pack header (00 00 01 BA) + video PES (00 00 01 E0) + end code (00 00 01 B9).
    uint8_t ps[12 + 7 + sizeof kMpeg1SampleEs + 4]{};
    size_t pos = 0;
    // MPEG-1 pack header (12 bytes)
    ps[pos++] = 0x00;
    ps[pos++] = 0x00;
    ps[pos++] = 0x01;
    ps[pos++] = 0xBA;
    ps[pos++] = 0x21;
    pos += 7;
    // Video PES packet header (0xE0, length = 1 + sizeof kMpeg1SampleEs, 0x0F terminator)
    ps[pos++] = 0x00;
    ps[pos++] = 0x00;
    ps[pos++] = 0x01;
    ps[pos++] = 0xE0;
    const uint16_t pes_len = static_cast<uint16_t>(1u + sizeof kMpeg1SampleEs);
    ps[pos++] = static_cast<uint8_t>(pes_len >> 8);
    ps[pos++] = static_cast<uint8_t>(pes_len & 0xFFu);
    ps[pos++] = 0x0F;
    std::memcpy(ps + pos, kMpeg1SampleEs, sizeof kMpeg1SampleEs);
    pos += sizeof kMpeg1SampleEs;
    ps[pos++] = 0x00;
    ps[pos++] = 0x00;
    ps[pos++] = 0x01;
    ps[pos++] = 0xB9;

    sonar::sfd::Mpeg1Decoder dec;
    REQUIRE(dec.open_memory(ps, pos));
    CHECK_EQ(dec.width(), 16u);
    CHECK_EQ(dec.height(), 16u);
    uint32_t count = 0;
    while (dec.next_frame() != nullptr)
        ++count;
    CHECK_EQ(count, 3u);
}
