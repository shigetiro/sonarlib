// SPDX-License-Identifier: GPL-3.0-or-later
/* Starts sonarlib headless from its installed package, checks that its headers, the package and the library agree on
   the version, asks the disc reader about an empty image and the card reader about a short one, asks the Dolphin OS
   kit for the bus clock and the memory card kit, not started, for a slot's result, stops the Dolphin SDK kit, not
   started, asks the emu64 kit for a culled draw's material and a tile's native texture, renders a frame of the
   JAudio DSP kit, not started, asks the JSystem kit for JFWDisplay's clear and a quad in a port of no area, asks the
   video kit for the retrace count and the pad kit for a read of nothing, neither started, and shuts down. */
#include <sonar/fmt/card/card.h>
#include <sonar/kit/card/memcard.h>
#include <sonar/fmt/disc/disc.h>
#include <sonar/kit/dolphin_os/os.h>
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/sdk.h>
#include <sonar/kit/emu64/material.h>
#include <sonar/kit/emu64/texture.h>
#include <sonar/kit/jaudio/dsp.h>
#include <sonar/kit/jsys/display.h>
#include <sonar/kit/jsys/font.h>
#include <sonar/kit/jsys/j2d.h>
#include <sonar/kit/pad/pad.h>
#include <sonar/sonar.h>
#include <sonar/version.h>
#include <sonar/kit/vi/vi.h>

#include <stdio.h>
#include <string.h>

static int read_nothing(void* user, uint64_t offset, void* buffer, size_t size) {
    (void)user;
    (void)offset;
    (void)buffer;
    return size == 0;
}

int main(void) {
    sl_init_desc init = {0};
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
    sl_disc_source empty = {0};
    empty.read = read_nothing;
    sl_disc_format format;
    failed = failed || sl_disc_identify(&empty, &format) != SL_DISC_NOT_A_DISC;
    static const unsigned char short_card[SL_CARD_BLOCK_SIZE] = {0};
    sl_card_image card;
    failed = failed || sl_card_image_open(short_card, sizeof short_card, &card) != SL_CARD_TRUNCATED;
    failed = failed || sl_dolphin_os_bus_clock() != 4 * SL_OS_TIME_BASE_GAMECUBE;
    failed = failed || sl_memcard_get_result(0) != SL_MEMCARD_FATAL_ERROR;
    sl_dolphin_sdk_shutdown(); /* not started: nothing to stop */
    sl_emu64_textures* textures = sl_emu64_textures_create();
    sl_emu64_materials* materials = sl_emu64_materials_create(textures);
    sl_emu64_draw_material draw;
    failed = failed || textures == NULL || materials == NULL;
    sl_emu64_set_combine(materials, 0xD0F2FE17u, 0xF8AFF04Fu);
    sl_emu64_set_geometry_mode(materials, 0x400u); /* G_CULL_BACK */
    failed = failed || sl_emu64_material(materials, SL_EMU64_DRAW_TRIANGLES, 0, &draw) != 1 || draw.material.id == 0 ||
             draw.combine_path != SL_EMU64_COMBINE_TEV;
    sl_emu64_materials_destroy(materials);
    sl_texture_binding binding;
    failed = failed || textures == NULL || sl_emu64_bind_tile(textures, 0, &binding) != 1 || binding.texture.id == 0;
    sl_emu64_textures_destroy(textures);
    int16_t left[SL_JAUDIO_DSP_FRAME_SAMPLES] = {1}, right[SL_JAUDIO_DSP_FRAME_SAMPLES];
    sl_jaudio_dsp_render(left, right, 0x1000);
    failed = failed || left[0] != 0;
    sl_jsys_j2d* j2d = sl_jsys_j2d_create(640, 480, SL_COMBINER_OUTPUT_RGBA6_DITHER);
    sl_frame* frame = sl_frame_begin();
    static const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    static const sl_jsys_j2d_vertex corners[4] = {{0}};
    /* An 8 x 8 I4 page, in a port of no area as the quad's: nothing recorded. */
    static const uint8_t texels[32] = {0};
    const sl_gx_texture page = {SL_GX_TF_I4, 8, 8, texels, sizeof texels, NULL, SL_GX_TL_IA8, 0};
    static const sl_jsys_glyph_vertex glyph[4] = {{0}};
    static const uint8_t black[4] = {0};
    sl_jsys_j2d_stats j2d_stats;
    failed = failed || j2d == NULL || frame == NULL ||
             sl_jsys_display_clear(frame, SL_GX_PF_RGBA6_Z24, black, 0xFFFFFFu) != SL_OK ||
             sl_jsys_j2d_quad(j2d, frame, &identity, corners, SL_JSYS_J2D_OPAQUE) != SL_OK ||
             sl_jsys_font_glyph(j2d, frame, &identity, &page, glyph) != SL_OK || sl_jsys_j2d_flush(j2d) != SL_OK;
    sl_jsys_j2d_end_frame(j2d);
    sl_jsys_j2d_get_stats(j2d, &j2d_stats);
    failed = failed || j2d_stats.empty != 2 || j2d_stats.glyphs != 0 || sl_frame_submit(frame) != SL_OK;
    sl_jsys_j2d_destroy(j2d);
    failed = failed || sl_vi_retrace_count() != 0; /* the runtime is not running */
    failed = failed || sl_pad_read(NULL) != 0;
    sl_shutdown();
    if (failed)
        fprintf(stderr, "package test: the version, the disc or card reader or the kits failed\n");
    return failed;
}
