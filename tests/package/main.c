// SPDX-License-Identifier: GPL-3.0-or-later
/* Starts sonarlib headless from its installed package, checks that its headers, the package and the library agree on
   the version, asks the disc reader about an empty image and the card reader about a short one, asks the Dolphin OS
   kit for the bus clock and the memory card kit, not started, for a slot's result, stops the Dolphin SDK and AVE-TCP
   kits, not started, asks the AVE-TCP kit for its counts, makes an emu64 kit object that has compiled nothing, renders
   a frame of the JAudio DSP kit, not started, asks the JSystem kit for JFWDisplay's clear and a quad in a port of no
   area, asks the video kit for the retrace count and the pad kit for a read of nothing, neither started, and shuts
   down. Converts a console structure with the converters the installed sl-schema wrote, and asks sonar::import to start
   with no desc. On ELF, finds this program's own initialized and zero-initialized data in the ranges mem.h gives, from
   libsonar too. */
#if PACKAGE_WITH_TOOLS
#include "package.schema.h"
#include <sonar/import.h>
#endif

#include <sonar/fmt/card/card.h>
#include <sonar/fmt/disc/disc.h>
#include <sonar/fmt/sfd/sfd.h>
#include <sonar/kit/avetcp/avetcp.h>
#include <sonar/kit/card/card.h>
#include <sonar/kit/dolphin_os/dolphin_os.h>
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>
#include <sonar/kit/emu64/emu64.h>
#include <sonar/kit/jaudio/dsp.h>
#include <sonar/kit/jsys/display.h>
#include <sonar/kit/jsys/font.h>
#include <sonar/kit/jsys/j2d.h>
#include <sonar/kit/musyx/musyx.h>
#include <sonar/kit/newsyx/newsyx.h>
#include <sonar/kit/pad/pad.h>
#include <sonar/sonar.h>
#include <sonar/version.h>
#include <sonar/kit/vi/vi.h>
#include <sonar/mem.h>

#include <stdio.h>
#include <string.h>

/* Data of this program, which sl_mem_image_data and sl_mem_image_zero_data give, never libsonar's. */
static int program_data[4] = {1, 2, 3, 4};
static int program_zero_data[64];

/* Whether one of ranges' first count holds object. */
static int ranges_hold(const sl_mem_range* ranges, uint32_t count, const void* object) {
    const unsigned char* p = (const unsigned char*)object;
    for (uint32_t i = 0; i < count; ++i)
        if (p >= (const unsigned char*)ranges[i].begin && p < (const unsigned char*)ranges[i].end)
            return 1;
    return 0;
}

static int read_nothing(void* user, uint64_t offset, void* buffer, size_t size) {
    (void)user;
    (void)offset;
    (void)buffer;
    return size == 0;
}

int main(void) {
    sl_init_desc init = {SL_SIZE(sl_init_desc)};
    init.app_name = "package-test";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    if (sl_init(&init) != SL_OK || sl_render_init(NULL) != SL_OK) {
        fprintf(stderr, "package test: sonarlib did not start\n");
        return 1;
    }
    int failed = SL_VERSION != SL_MAKE_VERSION(PACKAGE_VERSION_MAJOR, PACKAGE_VERSION_MINOR, PACKAGE_VERSION_PATCH) ||
                 sl_get_version() != SL_VERSION || strcmp(sl_get_version_string(), SL_VERSION_STRING) != 0;
    if (failed)
        fprintf(stderr, "package test: the headers, the package and the library name different versions\n");
    sl_disc_source empty = {SL_SIZE(sl_disc_source)};
    empty.read = read_nothing;
    sl_disc_format format;
    failed = failed || sl_disc_identify(&empty, &format) != SL_DISC_NOT_A_DISC;
    static const unsigned char short_card[SL_CARD_BLOCK_SIZE] = {0};
    sl_card_image* card = NULL;
    failed = failed || sl_card_image_open(short_card, sizeof short_card, &card) != SL_CARD_TRUNCATED || card != NULL;
    failed = failed || sl_dolphin_os_bus_clock() != 4 * SL_OS_TIME_BASE_GAMECUBE;
    failed = failed || sl_memcard_get_result(0) != SL_MEMCARD_FATAL_ERROR;
    sl_dolphin_sdk_shutdown(); /* not started: nothing to stop */
    sl_avetcp_shutdown();      /* the same */
    sl_avetcp_stats avetcp_stats = {SL_SIZE(sl_avetcp_stats)};
    failed = failed || sl_avetcp_get_stats(&avetcp_stats) != SL_OK || avetcp_stats.host_errors != 0 ||
             sl_avetcp_get_stats(NULL) != SL_ERROR_INVALID_ARGUMENT;
    /* The MusyX kit's header; its functions need a game's MusyX to link. */
    const sl_musyx_desc musyx_desc = {SL_SIZE(sl_musyx_desc)};
    failed = failed || musyx_desc.aram_base != 0 || SL_MUSYX_ARAM_MAX != 16u * 1024u * 1024u;
    /* NewSyX is standalone: shutting it down and reading stats before init works cleanly. */
    sl_newsyx_shutdown();
    sl_newsyx_stats newsyx_stats = {SL_SIZE(sl_newsyx_stats)};
    failed = failed || sl_newsyx_get_stats(&newsyx_stats) != SL_OK || newsyx_stats.active_voices != 0;
    sl_emu64* emu = sl_emu64_create(NULL);
    sl_emu64_stats emu_stats = {SL_SIZE(sl_emu64_stats)};
    failed = failed || emu == NULL;
    if (emu != NULL) {
        failed = failed || sl_emu64_get_stats(emu, &emu_stats) != SL_OK || emu_stats.compiles != 0 ||
                 emu_stats.programs != 0;
        sl_emu64_destroy(emu);
    }
    int16_t left[SL_JAUDIO_DSP_FRAME_SAMPLES] = {1}, right[SL_JAUDIO_DSP_FRAME_SAMPLES];
    sl_jaudio_dsp_render(left, right, 0x1000);
    failed = failed || left[0] != 0;
    const sl_jsys_j2d_desc j2d_desc = {SL_SIZE(sl_jsys_j2d_desc), .frame_width = 640, .frame_height = 480,
                                       .output = SL_COMBINER_OUTPUT_RGBA6_DITHER};
    sl_jsys_j2d* j2d = sl_jsys_j2d_create(&j2d_desc);
    sl_frame* frame = sl_frame_begin();
    static const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    static const sl_jsys_j2d_vertex corners[4] = {{0}};
    /* An 8 x 8 I4 page, in a port of no area as the quad's: nothing recorded. */
    static const uint8_t texels[32] = {0};
    const sl_gx_texture page = {SL_GX_TF_I4, 8, 8, texels, sizeof texels, NULL, SL_GX_TL_IA8, 0};
    static const sl_jsys_glyph_vertex glyph[4] = {{0}};
    static const uint8_t black[4] = {0};
    sl_jsys_j2d_stats j2d_stats = {SL_SIZE(sl_jsys_j2d_stats)};
    failed = failed || j2d == NULL || frame == NULL ||
             sl_jsys_display_clear(frame, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu) != SL_OK ||
             sl_jsys_j2d_quad(j2d, frame, &identity, corners, SL_JSYS_J2D_OPAQUE) != SL_OK ||
             sl_jsys_font_glyph(j2d, frame, &identity, &page, glyph) != SL_OK || sl_jsys_j2d_flush(j2d) != SL_OK;
    sl_jsys_j2d_end_frame(j2d);
    failed = failed || sl_jsys_j2d_get_stats(j2d, &j2d_stats) != SL_OK || j2d_stats.empty != 2 ||
             j2d_stats.glyphs != 0 || sl_frame_submit(frame) != SL_OK;
    sl_jsys_j2d_destroy(j2d);
    failed = failed || sl_vi_retrace_count() != 0; /* the runtime is not running */
    failed = failed || sl_pad_read(NULL) != 0;
    sl_sfd_player* sfd = sl_sfd_open(NULL);
    failed = failed || sfd == NULL;
    sl_sfd_close(sfd);
#if PACKAGE_WITH_TOOLS
    static const unsigned char console[PKG_PAIR_CONSOLE_SIZE] = {0, 0, 0, 1, 0, 2, 0xEE, 0xEE};
    unsigned char back[PKG_PAIR_CONSOLE_SIZE];
    memcpy(back, console, sizeof back);
    pkg_pair pair = {0, 0};
    pkg_Pair_from_console(&pair, console);
    pair.b = 3;
    failed = failed || pair.a != 1 || !pkg_Pair_update_console(back, &pair) || back[5] != 3 || back[6] != 0xEE;
    sl_import* import = NULL;
    failed = failed || sl_import_begin(NULL, &import) != SL_ERROR_INVALID_ARGUMENT || import != NULL;
#endif
#if defined(__ELF__)
    sl_mem_range data[16], zero_data[16];
    const uint32_t data_count = sl_mem_image_data(data, 16), zero_count = sl_mem_image_zero_data(zero_data, 16);
    if (data_count > 16 || zero_count > 16 || !ranges_hold(data, data_count, &program_data[3]) ||
        !ranges_hold(zero_data, zero_count, &program_zero_data[63])) {
        fprintf(stderr, "package test: the program's data is not in the ranges mem.h gives\n");
        failed = 1;
    }
#endif
    sl_shutdown();
    if (failed)
        fprintf(stderr, "package test: the version, the disc or card reader, the kits, the converters or the importer"
                        " failed\n");
    return failed;
}
