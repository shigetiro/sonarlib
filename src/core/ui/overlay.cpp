// The overlay: ImGui's context, input, frames, textures and draw data (ui/overlay.hpp).
#include "ui/overlay.hpp"

#include "platform/platform.hpp"
#include "render/render.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/input.h>

#include <imgui_internal.h>
#include <sonar_imgui_hooks.h>

#include <cstdio>
#include <cstring>

namespace sonar::ui {
namespace {

// ImGui frees without a size, which sl_mem needs: each block carries its size in a header that keeps the
// allocation's alignment.
constexpr size_t alloc_header = 16;

void* imgui_alloc(size_t size, void*) {
    if (size > SIZE_MAX - alloc_header)
        return nullptr;
    auto* block = static_cast<unsigned char*>(sl_mem_alloc(size + alloc_header, alloc_header));
    if (!block)
        return nullptr;
    std::memcpy(block, &size, sizeof size);
    return block + alloc_header;
}

void imgui_free(void* ptr, void*) {
    if (!ptr)
        return;
    unsigned char* block = static_cast<unsigned char*>(ptr) - alloc_header;
    size_t size;
    std::memcpy(&size, block, sizeof size);
    sl_mem_free(block, size + alloc_header, alloc_header);
}

// Makes the overlay's context current for a scope, and restores the one before.
class Current {
  public:
    explicit Current(ImGuiContext* context) : previous_(ImGui::GetCurrentContext()) {
        ImGui::SetCurrentContext(context);
    }
    ~Current() { ImGui::SetCurrentContext(previous_); }
    Current(const Current&) = delete;
    Current& operator=(const Current&) = delete;

  private:
    ImGuiContext* previous_;
};

// A USB HID usage as ImGui's key, or ImGuiKey_None.
ImGuiKey hid_key(uint32_t usage) {
    if (usage >= 4 && usage <= 29)
        return static_cast<ImGuiKey>(ImGuiKey_A + static_cast<int>(usage - 4));
    if (usage >= 30 && usage <= 38)
        return static_cast<ImGuiKey>(ImGuiKey_1 + static_cast<int>(usage - 30));
    if (usage >= 58 && usage <= 69)
        return static_cast<ImGuiKey>(ImGuiKey_F1 + static_cast<int>(usage - 58));
    if (usage >= 89 && usage <= 97)
        return static_cast<ImGuiKey>(ImGuiKey_Keypad1 + static_cast<int>(usage - 89));
    if (usage >= 104 && usage <= 115)
        return static_cast<ImGuiKey>(ImGuiKey_F13 + static_cast<int>(usage - 104));
    switch (usage) {
    case 39: return ImGuiKey_0;
    case 40: return ImGuiKey_Enter;
    case 41: return ImGuiKey_Escape;
    case 42: return ImGuiKey_Backspace;
    case 43: return ImGuiKey_Tab;
    case 44: return ImGuiKey_Space;
    case 45: return ImGuiKey_Minus;
    case 46: return ImGuiKey_Equal;
    case 47: return ImGuiKey_LeftBracket;
    case 48: return ImGuiKey_RightBracket;
    case 49:
    case 50: return ImGuiKey_Backslash;
    case 51: return ImGuiKey_Semicolon;
    case 52: return ImGuiKey_Apostrophe;
    case 53: return ImGuiKey_GraveAccent;
    case 54: return ImGuiKey_Comma;
    case 55: return ImGuiKey_Period;
    case 56: return ImGuiKey_Slash;
    case 57: return ImGuiKey_CapsLock;
    case 70: return ImGuiKey_PrintScreen;
    case 71: return ImGuiKey_ScrollLock;
    case 72: return ImGuiKey_Pause;
    case 73: return ImGuiKey_Insert;
    case 74: return ImGuiKey_Home;
    case 75: return ImGuiKey_PageUp;
    case 76: return ImGuiKey_Delete;
    case 77: return ImGuiKey_End;
    case 78: return ImGuiKey_PageDown;
    case 79: return ImGuiKey_RightArrow;
    case 80: return ImGuiKey_LeftArrow;
    case 81: return ImGuiKey_DownArrow;
    case 82: return ImGuiKey_UpArrow;
    case 83: return ImGuiKey_NumLock;
    case 84: return ImGuiKey_KeypadDivide;
    case 85: return ImGuiKey_KeypadMultiply;
    case 86: return ImGuiKey_KeypadSubtract;
    case 87: return ImGuiKey_KeypadAdd;
    case 88: return ImGuiKey_KeypadEnter;
    case 98: return ImGuiKey_Keypad0;
    case 99: return ImGuiKey_KeypadDecimal;
    case 100: return ImGuiKey_Oem102;
    case 101: return ImGuiKey_Menu;
    case 103: return ImGuiKey_KeypadEqual;
    case 224: return ImGuiKey_LeftCtrl;
    case 225: return ImGuiKey_LeftShift;
    case 226: return ImGuiKey_LeftAlt;
    case 227: return ImGuiKey_LeftSuper;
    case 228: return ImGuiKey_RightCtrl;
    case 229: return ImGuiKey_RightShift;
    case 230: return ImGuiKey_RightAlt;
    case 231: return ImGuiKey_RightSuper;
    default: return ImGuiKey_None;
    }
}

ImGuiKey gamepad_key(uint32_t button) {
    switch (button) {
    case SL_INPUT_GAMEPAD_SOUTH: return ImGuiKey_GamepadFaceDown;
    case SL_INPUT_GAMEPAD_EAST: return ImGuiKey_GamepadFaceRight;
    case SL_INPUT_GAMEPAD_WEST: return ImGuiKey_GamepadFaceLeft;
    case SL_INPUT_GAMEPAD_NORTH: return ImGuiKey_GamepadFaceUp;
    case SL_INPUT_GAMEPAD_BACK: return ImGuiKey_GamepadBack;
    case SL_INPUT_GAMEPAD_START: return ImGuiKey_GamepadStart;
    case SL_INPUT_GAMEPAD_LEFT_STICK: return ImGuiKey_GamepadL3;
    case SL_INPUT_GAMEPAD_RIGHT_STICK: return ImGuiKey_GamepadR3;
    case SL_INPUT_GAMEPAD_LEFT_SHOULDER: return ImGuiKey_GamepadL1;
    case SL_INPUT_GAMEPAD_RIGHT_SHOULDER: return ImGuiKey_GamepadR1;
    case SL_INPUT_GAMEPAD_DPAD_UP: return ImGuiKey_GamepadDpadUp;
    case SL_INPUT_GAMEPAD_DPAD_DOWN: return ImGuiKey_GamepadDpadDown;
    case SL_INPUT_GAMEPAD_DPAD_LEFT: return ImGuiKey_GamepadDpadLeft;
    case SL_INPUT_GAMEPAD_DPAD_RIGHT: return ImGuiKey_GamepadDpadRight;
    default: return ImGuiKey_None;
    }
}

// Sticks ignore this much travel from the center; ImGui leaves dead zones to the backend.
constexpr float stick_dead_zone = 0.25f;
constexpr float trigger_dead_zone = 0.1f;
constexpr int input_queue_capacity = 256; // events between two frames before ImGui's queue grows

float clamp(float value, float low, float high) { return value < low ? low : value > high ? high : value; }

// One stick axis as ImGui's two analog directions.
void feed_axis(ImGuiIO& io, ImGuiKey negative, ImGuiKey positive, float value) {
    value = clamp(value, -1.0f, 1.0f);
    const float magnitude = value < 0 ? -value : value;
    const float past = magnitude > stick_dead_zone ? (magnitude - stick_dead_zone) / (1.0f - stick_dead_zone) : 0.0f;
    io.AddKeyAnalogEvent(negative, value < -stick_dead_zone, value < 0 ? past : 0.0f);
    io.AddKeyAnalogEvent(positive, value > stick_dead_zone, value > 0 ? past : 0.0f);
}

// Modifier bits (a bit per HID usage 224-231) for each of ImGui's modifiers: left and right.
constexpr uint32_t ctrl_bits = 0x11, shift_bits = 0x22, alt_bits = 0x44, super_bits = 0x88;

uint32_t generation(const ImTextureData& texture) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(texture.BackendUserData));
}

void set_generation(ImTextureData& texture, uint32_t value) {
    texture.BackendUserData = reinterpret_cast<void*>(static_cast<uintptr_t>(value));
}

} // namespace

Overlay::~Overlay() {
    want_classes(false);
    if (context_) {
        ImGuiContext* previous = ImGui::GetCurrentContext();
        ImGui::SetCurrentContext(context_);
        destroy_textures();
        ImGui::DestroyContext(context_);
        ImGui::SetCurrentContext(previous == context_ ? nullptr : previous);
    }
    for (uint32_t i = 0; i < page_count_; ++i)
        mem_delete(pages_[i]);
}

sl_result Overlay::init(const sl_ui_desc& desc) {
    if ((desc.flags & ~SL_UI_NO_TOGGLE_KEY) || desc.toggle_key >= SL_INPUT_KEY_COUNT)
        return SL_ERROR_INVALID_ARGUMENT;
    toggle_key_ = (desc.flags & SL_UI_NO_TOGGLE_KEY) ? 0 : desc.toggle_key ? desc.toggle_key : SL_UI_DEFAULT_TOGGLE_KEY;

    ImGui::SetAllocatorFunctions(imgui_alloc, imgui_free, nullptr);
    ImGuiContext* previous = ImGui::GetCurrentContext();
    context_ = ImGui::CreateContext();
    ImGui::SetCurrentContext(previous);
    if (!context_)
        return SL_ERROR_OUT_OF_MEMORY;

    {
        Current current(context_);
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr; // no settings file: nothing reads or writes files
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad | ImGuiBackendFlags_RendererHasTextures |
                           ImGuiBackendFlags_RendererHasVtxOffset;
        io.BackendPlatformName = "sonarlib";
        io.BackendRendererName = "sonarlib";
        io.Fonts->TexDesiredFormat = ImTextureFormat_RGBA32;
        if (!io.Fonts->AddFontDefault())
            return SL_ERROR_OUT_OF_MEMORY;
        ImGui::StyleColorsDark();
        // Copies go to the system's clipboard where there is one, and stay in the overlay's own for its pastes.
        ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();
        platform_io.Platform_ClipboardUserData = this;
        platform_io.Platform_GetClipboardTextFn = get_clipboard;
        platform_io.Platform_SetClipboardTextFn = set_clipboard;
        // ImGui's input queues, sized for a burst of events between frames, so routing them does not allocate.
        context_->InputEventsQueue.reserve(input_queue_capacity);
        context_->InputEventsTrail.reserve(input_queue_capacity);
    }

    Page* page = nullptr;
    sl_result result = add(Kind::settings, "Settings", &page);
    if (result == SL_OK)
        result = add(Kind::stats, "Statistics", &page);
    if (result == SL_OK)
        result = add(Kind::classes, "Classes", &page);
    if (result == SL_OK)
        result = add(Kind::saves, "Saves", &page);
    return result;
}

// ---- Input ----

void Overlay::set_visible(bool visible) {
    if (visible == visible_)
        return;
    visible_ = visible;
    want_mouse_ = false;
    if (!visible) {
        want_classes(false);
        return;
    }
    // ImGui saw nothing while hidden: forget what it held, then tell it what is held now.
    Current current(context_);
    ImGuiIO& io = ImGui::GetIO();
    context_->InputEventsQueue.resize(0); // io.ClearEventsQueue(), keeping the queue's memory
    io.ClearInputKeys();
    io.ClearInputMouse();
    for (uint32_t usage = 224; usage <= 231; ++usage)
        if (modifiers_ & (1u << (usage - 224)))
            io.AddKeyEvent(hid_key(usage), true);
    feed_modifiers();
    if (mouse_known_)
        io.AddMousePosEvent(mouse_x_, mouse_y_);
}

void Overlay::feed_modifiers() {
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(ImGuiMod_Ctrl, (modifiers_ & ctrl_bits) != 0);
    io.AddKeyEvent(ImGuiMod_Shift, (modifiers_ & shift_bits) != 0);
    io.AddKeyEvent(ImGuiMod_Alt, (modifiers_ & alt_bits) != 0);
    io.AddKeyEvent(ImGuiMod_Super, (modifiers_ & super_bits) != 0);
}

// While hidden nothing is queued in ImGui, since no frame would drain it; only the toggle key, the modifiers and
// the pointer are followed.
int Overlay::handle_event(const sl_ui_event& event) {
    const bool down = event.down != 0;
    switch (event.type) {
    case SL_UI_EVENT_KEY: {
        const bool modifier = event.code >= 224 && event.code <= 231;
        if (modifier) {
            const uint32_t bit = 1u << (event.code - 224);
            modifiers_ = down ? modifiers_ | bit : modifiers_ & ~bit;
        }
        if (down && toggle_key_ && event.code == toggle_key_) {
            set_visible(!visible_);
            return 1;
        }
        if (!visible_)
            return 0;
        Current current(context_);
        if (modifier)
            feed_modifiers();
        const ImGuiKey key = hid_key(event.code);
        if (key != ImGuiKey_None)
            ImGui::GetIO().AddKeyEvent(key, down);
        return down ? 1 : 0;
    }
    case SL_UI_EVENT_TEXT: {
        if (!visible_ || !event.text)
            return 0;
        Current current(context_);
        ImGui::GetIO().AddInputCharactersUTF8(event.text);
        return 1;
    }
    case SL_UI_EVENT_MOUSE_MOVE: {
        mouse_x_ = event.x;
        mouse_y_ = event.y;
        mouse_known_ = true;
        if (!visible_)
            return 0;
        Current current(context_);
        ImGui::GetIO().AddMousePosEvent(event.x, event.y);
        return want_mouse_ ? 1 : 0;
    }
    case SL_UI_EVENT_MOUSE_BUTTON: {
        if (!visible_ || event.code >= ImGuiMouseButton_COUNT)
            return 0;
        Current current(context_);
        ImGui::GetIO().AddMouseButtonEvent(static_cast<int>(event.code), down);
        return down && want_mouse_ ? 1 : 0;
    }
    case SL_UI_EVENT_MOUSE_WHEEL: {
        if (!visible_)
            return 0;
        Current current(context_);
        ImGui::GetIO().AddMouseWheelEvent(event.x, event.y);
        return want_mouse_ ? 1 : 0;
    }
    case SL_UI_EVENT_GAMEPAD_BUTTON: {
        if (!visible_)
            return 0;
        Current current(context_);
        const ImGuiKey key = gamepad_key(event.code);
        if (key != ImGuiKey_None)
            ImGui::GetIO().AddKeyEvent(key, down);
        return down ? 1 : 0;
    }
    case SL_UI_EVENT_GAMEPAD_AXIS: {
        if (!visible_)
            return 0;
        Current current(context_);
        ImGuiIO& io = ImGui::GetIO();
        switch (event.code) {
        case SL_INPUT_GAMEPAD_LEFT_X:
            feed_axis(io, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight, event.x);
            break;
        case SL_INPUT_GAMEPAD_LEFT_Y:
            feed_axis(io, ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown, event.x);
            break;
        case SL_INPUT_GAMEPAD_RIGHT_X:
            feed_axis(io, ImGuiKey_GamepadRStickLeft, ImGuiKey_GamepadRStickRight, event.x);
            break;
        case SL_INPUT_GAMEPAD_RIGHT_Y:
            feed_axis(io, ImGuiKey_GamepadRStickUp, ImGuiKey_GamepadRStickDown, event.x);
            break;
        case SL_INPUT_GAMEPAD_LEFT_TRIGGER:
        case SL_INPUT_GAMEPAD_RIGHT_TRIGGER: {
            const float value = clamp(event.x, 0.0f, 1.0f);
            io.AddKeyAnalogEvent(event.code == SL_INPUT_GAMEPAD_LEFT_TRIGGER ? ImGuiKey_GamepadL2 : ImGuiKey_GamepadR2,
                                 value > trigger_dead_zone, value);
            break;
        }
        default: break;
        }
        return 1;
    }
    case SL_UI_EVENT_FOCUS: {
        if (!down)
            modifiers_ = 0; // keys released while unfocused send no event
        if (visible_) {
            Current current(context_);
            ImGui::GetIO().AddFocusEvent(down);
        }
        return 0;
    }
    }
    return 0;
}

uint32_t Overlay::wants_input() const {
    if (!visible_)
        return 0;
    return SL_UI_WANTS_KEYBOARD | SL_UI_WANTS_GAMEPAD | (want_mouse_ ? SL_UI_WANTS_MOUSE : 0u);
}

// ---- Frames ----

sl_result Overlay::frame(const sl_ui_frame_desc& desc) {
    if (desc.width == 0 || desc.height == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    window_ = desc.window;
    if (desc.resolved) {
        std::memcpy(snap_counts_, desc.resolved->snap_counts, sizeof snap_counts_);
        has_snaps_ = true;
    } else if (render::Presented presented; render_presented(presented)) {
        std::memcpy(snap_counts_, presented.snap_counts, sizeof snap_counts_);
        has_snaps_ = true;
    }
    ++frame_;
    sl_result result = SL_OK;
    draw_ = UiDrawData{};
    if (visible_) {
        Current current(context_);
        building_ = true;
        classes_shown_ = false;
        build(desc);
        building_ = false;
        want_classes(visible_ && classes_shown_); // its page did not show: classes are found no more for it
        update_textures();
        if (!flatten()) {
            draw_ = UiDrawData{};
            result = SL_ERROR_OUT_OF_MEMORY;
        }
        want_mouse_ = visible_ && ImGui::GetIO().WantCaptureMouse;
    }
    if (renderer_)
        renderer_->draw(draw_);
    return result;
}

void Overlay::build(const sl_ui_frame_desc& desc) {
    ImGuiIO& io = ImGui::GetIO();
    const float scale = desc.framebuffer_scale > 0 ? desc.framebuffer_scale : 1.0f;
    const float width = static_cast<float>(desc.width), height = static_cast<float>(desc.height);
    io.DisplaySize = ImVec2(width, height);
    io.DisplayFramebufferScale = ImVec2(scale, scale);
    io.DeltaTime = desc.delta_seconds > 0 ? desc.delta_seconds : 1.0f / 60.0f;
    context_->TestEngineHookItems = sl_imgui_item_hook != nullptr;

    ImGui::NewFrame();
    constexpr float margin = 16.0f;
    ImGui::SetNextWindowPos(ImVec2(margin, margin), ImGuiCond_FirstUseEver);
    const float window_w = width - 2 * margin < 640.0f ? width - 2 * margin : 640.0f;
    const float window_h = height - 2 * margin < 520.0f ? height - 2 * margin : 520.0f;
    ImGui::SetNextWindowSize(ImVec2(window_w > 64.0f ? window_w : 64.0f, window_h > 64.0f ? window_h : 64.0f),
                             ImGuiCond_FirstUseEver);
    bool open = true;
    if (ImGui::Begin("sonarlib###sonar.overlay", &open)) {
        if (ImGui::BeginTabBar("pages")) {
            char label[SL_UI_MAX_TITLE + 16];
            // A selection queued before the first tab applies in this frame's layout. A tab the bar has not seen yet
            // is not in that layout: its SetSelected flag below selects it from the next frame.
            if (const Page* selected = select_request_ ? find(select_request_) : nullptr) {
                std::snprintf(label, sizeof label, "%s###p%u", selected->title, selected->id);
                ImGui::TabBarQueueFocus(ImGui::GetCurrentTabBar(), label);
            }
            for (uint32_t i = 0; i < page_count_; ++i) {
                Page& page = *pages_[i];
                // "###p<id>": a tab's id stays its page's whatever the title.
                std::snprintf(label, sizeof label, "%s###p%u", page.title, page.id);
                const ImGuiTabItemFlags flags = select_request_ == page.id ? ImGuiTabItemFlags_SetSelected : 0;
                if (ImGui::BeginTabItem(label, nullptr, flags)) {
                    draw_page(page);
                    ImGui::EndTabItem();
                }
            }
            select_request_ = 0;
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    ImGui::Render();
    if (!open)
        set_visible(false); // the close button: this frame still shows
}

void Overlay::draw_page(Page& page) {
    const bool opened = page.drawn_frame != frame_ - 1;
    page.drawn_frame = frame_;
    switch (page.kind) {
    case Kind::settings: settings_page_.draw(widgets_); break;
    case Kind::stats: stats_page_.draw(*stats_, window_, has_snaps_ ? snap_counts_ : nullptr); break;
    case Kind::classes:
        classes_shown_ = true;
        want_classes(true);
        classes_page_.draw(*classes_);
        break;
    case Kind::saves: saves_page_.draw(opened); break;
    case Kind::items: {
        const uint32_t count = sl_settings_count();
        for (size_t i = 0; i < page.items.size(); ++i) {
            Item& item = page.items[i];
            ImGui::PushID(static_cast<int>(i));
            switch (item.type) {
            case SL_UI_ITEM_SECTION: ImGui::SeparatorText(item.text.c_str()); break;
            case SL_UI_ITEM_TEXT: ImGui::TextWrapped("%s", item.text.c_str()); break;
            case SL_UI_ITEM_SETTING:
                // Settings are never unregistered, so a key found stays found; one not found is looked up again
                // when another setting registers.
                if (!item.setting.id && item.looked_up_at != count) {
                    item.setting = sl_settings_find(item.text.c_str());
                    item.looked_up_at = count;
                }
                if (item.setting.id)
                    widgets_.draw(item.setting);
                else
                    ImGui::TextDisabled("%s (not registered)", item.text.c_str());
                break;
            }
            ImGui::PopID();
        }
        break;
    }
    case Kind::custom:
        ImGui::PushID(static_cast<int>(page.id));
        page.draw(page.user);
        ImGui::PopID();
        break;
    }
}

// ---- Classes and the clipboard ----

void Overlay::want_classes(bool on) {
    if (on != classes_wanted_) {
        classes_wanted_ = on;
        classes_->want(on);
    }
}

void Overlay::set_classes_source(ClassesSource* source) {
    want_classes(false); // the next frame the page shows wants them from the new source
    classes_ = source ? source : &live_classes();
}

const char* Overlay::get_clipboard(ImGuiContext* context) {
    Overlay& self = *static_cast<Overlay*>(context->PlatformIO.Platform_ClipboardUserData);
    (void)platform::clipboard_text(self.clipboard_, sizeof self.clipboard_); // else the overlay's own
    return self.clipboard_;
}

void Overlay::set_clipboard(ImGuiContext* context, const char* text) {
    Overlay& self = *static_cast<Overlay*>(context->PlatformIO.Platform_ClipboardUserData);
    std::snprintf(self.clipboard_, sizeof self.clipboard_, "%s", text ? text : "");
    (void)platform::set_clipboard_text(self.clipboard_);
}

// ---- Pages ----

sl_result Overlay::add(Kind kind, const char* title, Page** out) {
    if (!title || !title[0] || std::strlen(title) >= SL_UI_MAX_TITLE)
        return SL_ERROR_INVALID_ARGUMENT;
    if (building_ || page_count_ == SL_UI_MAX_PAGES)
        return SL_ERROR_BUSY;
    Page* page = mem_new<Page>();
    if (!page)
        return SL_ERROR_OUT_OF_MEMORY;
    page->id = next_page_id_++;
    page->kind = kind;
    std::memcpy(page->title, title, std::strlen(title) + 1);
    pages_[page_count_++] = page;
    *out = page;
    return SL_OK;
}

Overlay::Page* Overlay::find(uint32_t id) const {
    for (uint32_t i = 0; i < page_count_; ++i)
        if (id && pages_[i]->id == id)
            return pages_[i];
    return nullptr;
}

sl_result Overlay::add_page(const sl_ui_page_desc& desc, sl_ui_page* out) {
    if (desc.item_count > SL_UI_MAX_PAGE_ITEMS || (desc.item_count && !desc.items))
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < desc.item_count; ++i) {
        const sl_ui_item& item = desc.items[i];
        if (!item.text ||
            (item.type != SL_UI_ITEM_SETTING && item.type != SL_UI_ITEM_SECTION && item.type != SL_UI_ITEM_TEXT))
            return SL_ERROR_INVALID_ARGUMENT;
    }
    Page* page = nullptr;
    const sl_result result = add(Kind::items, desc.title, &page);
    if (result != SL_OK)
        return result;
    bool ok = page->items.reserve(desc.item_count);
    for (uint32_t i = 0; ok && i < desc.item_count; ++i) {
        Item* item = page->items.emplace_back();
        ok = item && item->text.assign(desc.items[i].text);
        if (ok)
            item->type = desc.items[i].type;
    }
    if (!ok) {
        (void)remove_page(sl_ui_page{page->id});
        return SL_ERROR_OUT_OF_MEMORY;
    }
    if (out)
        *out = sl_ui_page{page->id};
    return SL_OK;
}

sl_result Overlay::add_custom_page(const sl_ui_custom_page_desc& desc, sl_ui_page* out) {
    if (!desc.draw)
        return SL_ERROR_INVALID_ARGUMENT;
    Page* page = nullptr;
    const sl_result result = add(Kind::custom, desc.title, &page);
    if (result != SL_OK)
        return result;
    page->draw = desc.draw;
    page->user = desc.user;
    if (out)
        *out = sl_ui_page{page->id};
    return SL_OK;
}

sl_result Overlay::remove_page(sl_ui_page handle) {
    if (building_)
        return SL_ERROR_BUSY;
    for (uint32_t i = 0; i < page_count_; ++i) {
        Page* page = pages_[i];
        if (!handle.id || page->id != handle.id)
            continue;
        if (page->kind != Kind::items && page->kind != Kind::custom)
            return SL_ERROR_INVALID_ARGUMENT;
        mem_delete(page);
        for (uint32_t j = i + 1; j < page_count_; ++j)
            pages_[j - 1] = pages_[j];
        pages_[--page_count_] = nullptr;
        return SL_OK;
    }
    return SL_ERROR_INVALID_ARGUMENT;
}

sl_ui_page Overlay::find_page(const char* title) const {
    if (title)
        for (uint32_t i = 0; i < page_count_; ++i)
            if (std::strcmp(pages_[i]->title, title) == 0)
                return sl_ui_page{pages_[i]->id};
    return sl_ui_page{0};
}

sl_result Overlay::select_page(sl_ui_page page) {
    if (!find(page.id))
        return SL_ERROR_INVALID_ARGUMENT;
    select_request_ = page.id;
    return SL_OK;
}

// ---- Textures ----

void Overlay::send_texture(ImTextureData& texture, bool whole) {
    if (!renderer_)
        return;
    UiTexture out{};
    out.id = texture.TexID;
    out.generation = generation(texture);
    out.width = static_cast<uint32_t>(texture.Width);
    out.height = static_cast<uint32_t>(texture.Height);
    out.rgba8 = texture.Pixels;
    if (whole) {
        out.update_w = out.width;
        out.update_h = out.height;
    } else {
        out.x = texture.UpdateRect.x;
        out.y = texture.UpdateRect.y;
        out.update_w = texture.UpdateRect.w;
        out.update_h = texture.UpdateRect.h;
    }
    renderer_->texture_update(out);
}

// ImGui's requests, with or without a renderer: the ids and generations are the overlay's, so a renderer
// attached later receives the textures as they are.
void Overlay::update_textures() {
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
        switch (texture->Status) {
        case ImTextureStatus_WantCreate:
            if (texture->TexID != ImTextureID_Invalid && renderer_)
                renderer_->texture_destroy(texture->TexID);
            texture->SetTexID(next_texture_id_++);
            set_generation(*texture, 1);
            send_texture(*texture, true);
            texture->SetStatus(ImTextureStatus_OK);
            break;
        case ImTextureStatus_WantUpdates:
            set_generation(*texture, generation(*texture) + 1);
            send_texture(*texture, false);
            texture->SetStatus(ImTextureStatus_OK);
            break;
        case ImTextureStatus_WantDestroy:
            if (texture->TexID != ImTextureID_Invalid && renderer_)
                renderer_->texture_destroy(texture->TexID);
            texture->SetTexID(ImTextureID_Invalid);
            set_generation(*texture, 0);
            texture->SetStatus(ImTextureStatus_Destroyed);
            break;
        case ImTextureStatus_OK:
        case ImTextureStatus_Destroyed: break;
        }
    }
}

void Overlay::destroy_textures() {
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
        if (texture->TexID == ImTextureID_Invalid)
            continue;
        if (renderer_)
            renderer_->texture_destroy(texture->TexID);
        texture->SetTexID(ImTextureID_Invalid);
        set_generation(*texture, 0);
        texture->SetStatus(ImTextureStatus_Destroyed);
    }
}

void Overlay::set_renderer(Renderer* renderer) {
    if (renderer == renderer_)
        return;
    Current current(context_);
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
        if (texture->TexID == ImTextureID_Invalid)
            continue;
        if (renderer_)
            renderer_->texture_destroy(texture->TexID);
        if (renderer)
            renderer->texture_update(
                UiTexture{texture->TexID, generation(*texture), static_cast<uint32_t>(texture->Width),
                          static_cast<uint32_t>(texture->Height), texture->Pixels, 0, 0,
                          static_cast<uint32_t>(texture->Width), static_cast<uint32_t>(texture->Height)});
    }
    renderer_ = renderer;
}

// ---- Draw data ----

bool Overlay::flatten() {
    vertices_.clear();
    indices_.clear();
    commands_.clear();
    const ImDrawData* data = ImGui::GetDrawData();
    if (!data || !data->Valid)
        return true;
    size_t command_total = 0;
    for (const ImDrawList* list : data->CmdLists)
        command_total += static_cast<size_t>(list->CmdBuffer.Size);
    if (!vertices_.reserve(static_cast<size_t>(data->TotalVtxCount)) ||
        !indices_.reserve(static_cast<size_t>(data->TotalIdxCount)) || !commands_.reserve(command_total))
        return false;
    const ImVec2 origin = data->DisplayPos;
    for (const ImDrawList* list : data->CmdLists) {
        const uint32_t base_vertex = static_cast<uint32_t>(vertices_.size());
        const uint32_t base_index = static_cast<uint32_t>(indices_.size());
        for (const ImDrawVert& v : list->VtxBuffer)
            (void)vertices_.push_back(UiVertex{v.pos.x, v.pos.y, v.uv.x, v.uv.y, v.col}); // reserved
        for (const ImDrawIdx index : list->IdxBuffer)
            (void)indices_.push_back(index); // reserved
        for (const ImDrawCmd& command : list->CmdBuffer) {
            if (command.UserCallback || command.ElemCount == 0)
                continue; // the overlay adds no callbacks
            UiCommand out{};
            out.clip[0] = command.ClipRect.x - origin.x;
            out.clip[1] = command.ClipRect.y - origin.y;
            out.clip[2] = command.ClipRect.z - origin.x;
            out.clip[3] = command.ClipRect.w - origin.y;
            out.texture = command.GetTexID();
            out.first_index = base_index + command.IdxOffset;
            out.index_count = command.ElemCount;
            out.vertex_offset = base_vertex + command.VtxOffset;
            (void)commands_.push_back(out); // reserved
        }
    }
    draw_.vertices = vertices_.data();
    draw_.vertex_count = static_cast<uint32_t>(vertices_.size());
    draw_.indices = indices_.data();
    draw_.index_count = static_cast<uint32_t>(indices_.size());
    draw_.commands = commands_.data();
    draw_.command_count = static_cast<uint32_t>(commands_.size());
    draw_.display_pos[0] = origin.x;
    draw_.display_pos[1] = origin.y;
    draw_.display_size[0] = data->DisplaySize.x;
    draw_.display_size[1] = data->DisplaySize.y;
    draw_.framebuffer_scale[0] = data->FramebufferScale.x;
    draw_.framebuffer_scale[1] = data->FramebufferScale.y;
    return true;
}

} // namespace sonar::ui
