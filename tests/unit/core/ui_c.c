/* Compiled as C11: the overlay header is valid C, and a C caller can start the overlay, add a page, route an event
   and build a frame. */
#include <sonar/ui.h>

int sl_test_ui_c(void);

int sl_test_ui_c(void) {
    if (sl_ui_init(NULL) != SL_ERROR_NOT_INITIALIZED || sl_ui_is_initialized())
        return 1;
    sl_init_desc init = {
        .api_version = SL_API_VERSION, .app_name = "ui-c", .log_level = SL_LOG_WARN, .flags = SL_INIT_NO_LOG_FILE};
    if (sl_init(&init) != SL_OK)
        return 2;
    sl_ui_desc bad = {.flags = 0x100u};
    sl_ui_desc desc = {.toggle_key = SL_UI_DEFAULT_TOGGLE_KEY};
    if (sl_ui_init(&bad) != SL_ERROR_INVALID_ARGUMENT || sl_ui_init(&desc) != SL_OK) {
        sl_shutdown();
        return 3;
    }

    const sl_ui_item items[] = {{.type = SL_UI_ITEM_SECTION, .text = "Video"},
                                {.type = SL_UI_ITEM_SETTING, .text = "sonar.system.language"},
                                {.type = SL_UI_ITEM_TEXT, .text = "Applies at once."}};
    sl_ui_page_desc page_desc = {.title = "Port", .items = items, .item_count = 3};
    sl_ui_page page = {0};
    const sl_result added = sl_ui_add_page(&page_desc, &page);

    sl_ui_event toggle = {.type = SL_UI_EVENT_KEY, .code = SL_UI_DEFAULT_TOGGLE_KEY, .down = 1};
    const int taken = sl_ui_handle_event(&toggle);
    toggle.down = 0;
    const int released = sl_ui_handle_event(&toggle);
    sl_ui_frame_desc frame = {.width = 640, .height = 480};
    const sl_result framed = sl_ui_frame(&frame);
    const uint32_t wants = sl_ui_wants_input();

    int ok = added == SL_OK && page.id != 0 && sl_ui_find_page("Port").id == page.id && taken == 1 && released == 0 &&
             sl_ui_is_visible() && framed == SL_OK && (wants & SL_UI_WANTS_KEYBOARD) &&
             sl_ui_select_page(page) == SL_OK && sl_ui_remove_page(page) == SL_OK && sl_ui_hide() == SL_OK &&
             !sl_ui_is_visible();
    sl_shutdown();
    return ok && !sl_ui_is_initialized() ? 0 : 4;
}
