// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: the overlay header is valid C, and a C caller can start the overlay, add a page, route an event
   and build a frame, and make the overlay its own: rules, tokens, a stylesheet, a markup page and the compact sheet. */
#include <sonar/ui.h>

int sl_test_ui_c(void);

static int writes;
static int sec_writes;

static void write_section(void* user, sl_ui_writer* writer, int opened) {
    (void)user;
    (void)opened;
    ++sec_writes;
    sl_ui_write_section(writer, "Extra");
    sl_ui_write_stop(writer, "div", "pick", "btn primary", "go");
    sl_ui_write_text(writer, "Go ");
    sl_ui_write_inline_button(writer, "sub", "Sub", "v", NULL);
    sl_ui_write_section_close(writer);
}

static void write_page(void* user, sl_ui_writer* writer) {
    (void)user;
    ++writes;
    sl_ui_write_section(writer, "Tools");
    sl_ui_write_button(writer, "warp", "Warp", "town");
    sl_ui_write_toggle(writer, "fly", "Fly", 1);
    sl_ui_write_field(writer, "name", "Name", "Link");
    sl_ui_write_setting(writer, "sonar.system.language");
    sl_ui_write_section_close(writer);
    sl_ui_write_open(writer, "div", "notes", NULL);
    sl_ui_write_leaf(writer, "p", NULL, NULL);
    sl_ui_write_text(writer, "Text");
    sl_ui_write_markup(writer, "<b>bold</b>");
    sl_ui_write_close(writer);
}

int sl_test_ui_c(void) {
    if (sl_ui_init(NULL) != SL_ERROR_NOT_INITIALIZED || sl_ui_is_initialized())
        return 1;
    sl_init_desc init = {SL_SIZE(sl_init_desc), .app_name = "ui-c", .log_level = SL_LOG_WARN,
                         .flags = SL_INIT_NO_LOG_FILE};
    if (sl_init(&init) != SL_OK)
        return 2;
    sl_ui_desc bad = {SL_SIZE(sl_ui_desc), .flags = 0x100u};
    sl_ui_desc desc = {SL_SIZE(sl_ui_desc), .toggle_key = SL_UI_DEFAULT_TOGGLE_KEY};
    if (sl_ui_init(&bad) != SL_ERROR_INVALID_ARGUMENT || sl_ui_init(&desc) != SL_OK) {
        sl_shutdown();
        return 3;
    }

    const sl_ui_item items[] = {{.type = SL_UI_ITEM_SECTION, .text = "Video"},
                                {.type = SL_UI_ITEM_SETTING, .text = "sonar.system.language"},
                                {.type = SL_UI_ITEM_TEXT, .text = "Applies at once."}};
    sl_ui_page_desc page_desc = {SL_SIZE(sl_ui_page_desc), .title = "Port", .items = items, .item_count = 3,
                                 .lede = "The port's"};
    sl_ui_page page = {0};
    const sl_result added = sl_ui_add_page(&page_desc, &page);

    sl_ui_event toggle = {.type = SL_UI_EVENT_KEY, .code = SL_UI_DEFAULT_TOGGLE_KEY, .down = 1};
    const int taken = sl_ui_handle_event(&toggle);
    toggle.down = 0;
    const int released = sl_ui_handle_event(&toggle);
    sl_ui_frame_desc frame = {SL_SIZE(sl_ui_frame_desc), .width = 640, .height = 480};
    const sl_result framed = sl_ui_frame(&frame);
    const uint32_t wants = sl_ui_wants_input();

    const sl_ui_setting_rule rule = {.key = "sonar.system.language", .flags = SL_UI_SETTING_LOCKED, .note = "Kept"};
    const sl_ui_markup_page_desc markup_desc = {SL_SIZE(sl_ui_markup_page_desc), .title = "Tools", .write = write_page};
    static const unsigned char junk[16] = {0};
    const sl_ui_font_desc font = {SL_SIZE(sl_ui_font_desc), .data = junk, .size = sizeof junk,
                                  .flags = SL_UI_FONT_FALLBACK};
    sl_ui_page tools = {0};
    int own = sl_ui_add_font(&font) == SL_ERROR_INVALID_ARGUMENT && sl_ui_set_setting_rule(&rule) == SL_OK &&
              sl_ui_set_theme_token("accent", "#ff8800") == SL_OK && sl_ui_set_theme_token("accent", NULL) == SL_OK &&
              sl_ui_set_stylesheet("#sheet.compact { width: 70%; }") == SL_OK &&
              sl_ui_add_markup_page(&markup_desc, &tools) == SL_OK &&
              sl_ui_set_page_hidden(sl_ui_find_page("Classes"), 1) == SL_OK;
    sl_ui_open_desc open = {SL_SIZE(sl_ui_open_desc), .page = tools, .flags = SL_UI_OPEN_COMPACT, .pages = &tools,
                            .page_count = 1};
    const sl_ui_section_desc sec_desc = {SL_SIZE(sl_ui_section_desc), .flags = SL_UI_SECTION_BEFORE, .order = 10,
                                         .write = write_section};
    sl_ui_section sec = {0};
    own = own && sl_ui_add_page_section(tools, &sec_desc, &sec) == SL_OK && sec.id != 0 &&
          sl_ui_notify("Ready", 0) == SL_OK && sl_ui_open(&open) == SL_OK && sl_ui_frame(&frame) == SL_OK &&
          writes == 1 && sec_writes == 1 && sl_ui_remove_page_section(sec) == SL_OK &&
          sl_ui_select_page(page) == SL_ERROR_INVALID_ARGUMENT && sl_ui_hide() == SL_OK && sl_ui_open(NULL) == SL_OK &&
          sl_ui_remove_page(tools) == SL_OK;

    int ok = own && added == SL_OK && page.id != 0 && sl_ui_find_page("Port").id == page.id && taken == 1 &&
             released == 0 && sl_ui_is_visible() && framed == SL_OK && (wants & SL_UI_WANTS_KEYBOARD) &&
             sl_ui_select_page(page) == SL_OK && sl_ui_remove_page(page) == SL_OK && sl_ui_hide() == SL_OK &&
             !sl_ui_is_visible();
    sl_shutdown();
    return ok && !sl_ui_is_initialized() ? 0 : 4;
}
