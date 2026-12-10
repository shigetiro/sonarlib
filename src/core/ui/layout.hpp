// SPDX-License-Identifier: GPL-3.0-or-later
// What the overlay's sheet holds beyond markup: sonarlib's settings pages with their sections and keys, each page's
// icon and line of what it holds, and the scale the sheet is laid out at.
//
// sonarlib's settings pages are the Game group of the rail. Each names its sections and their keys in the order they
// show, whatever the order they were registered in; a key nothing registered, or one hidden, shows nothing, and a
// section or page left with nothing does not show. The page Other holds every other visible sonar.* setting.
#pragma once

#include <cstdint>

namespace sonar::ui {

struct LayoutSection {
    const char* title;
    const char* const* keys;
    uint32_t key_count;
};

struct LayoutPage {
    const char* title;
    const char* lede; // one line of what it holds
    const char* icon; // the icon's glyph as RML: a character reference into the icon face
    const LayoutSection* sections;
    uint32_t section_count;
};

// The Game group's pages but Other, in the rail's order.
const LayoutPage* layout_pages();
uint32_t layout_page_count();

// True when the key is on one of layout_pages().
bool layout_has_key(const char* key);

// The other pages' icons and lines.
struct PageLook {
    const char* icon;
    const char* lede;
};
extern const PageLook look_players;       // Players & controllers
extern const PageLook look_texture_packs; // Texture Packs
extern const PageLook look_mods;          // Mods
extern const PageLook look_other;         // Other
extern const PageLook look_port;          // a port's declarative page; the lede names the port
extern const PageLook look_saves;         // Saves & memory cards
extern const PageLook look_stats;         // Statistics
extern const PageLook look_classes;       // Classes

// Icons the sheet draws beside its pages'.
namespace icon {
inline constexpr const char undo[] = "&#xE2A1;";
inline constexpr const char reset[] = "&#xE148;";
inline constexpr const char chevron_down[] = "&#xE06D;";
inline constexpr const char chevron_left[] = "&#xE06E;";
inline constexpr const char chevron_right[] = "&#xE06F;";
inline constexpr const char copy[] = "&#xE09E;";
inline constexpr const char refresh[] = "&#xE145;";
inline constexpr const char download[] = "&#xE0B2;";
inline constexpr const char upload[] = "&#xE19E;";
inline constexpr const char remove[] = "&#xE18E;";
} // namespace icon

// RmlUi's density-independent pixel ratio for a viewport `height` units high at `framebuffer_scale` pixels a unit:
// the scale times the height over 1080, rounded to a quarter and at least 0.75.
float dp_ratio(float height, float framebuffer_scale);

} // namespace sonar::ui
