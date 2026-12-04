// SPDX-License-Identifier: GPL-3.0-or-later
// RmlUi's system and file interfaces (ui/rml_system.hpp).
#include "ui/rml_system.hpp"

#include <platform/platform.hpp>
#include <sonar/base/hash.hpp>
#include <sonar/log.h>

#include <cstdio>

namespace sonar::ui {

bool RmlSystem::LogMessage(Rml::Log::Type type, const Rml::String& message) {
    sl_log_level level = SL_LOG_DEBUG;
    switch (type) {
    case Rml::Log::LT_ALWAYS:
    case Rml::Log::LT_ERROR:
    case Rml::Log::LT_ASSERT: level = SL_LOG_ERROR; break;
    case Rml::Log::LT_WARNING: level = SL_LOG_WARN; break;
    case Rml::Log::LT_INFO: level = SL_LOG_INFO; break;
    default: break;
    }
    if (level == SL_LOG_ERROR || level == SL_LOG_WARN)
        ++faults_;
    // A message said before, word for word, goes to debug: RmlUi says some on every layout or texture it makes again
    // (a box-shadow larger than the window, each time the sheet is laid out at one size), and once tells all.
    const uint64_t key = hash_bytes(message.data(), message.size(), static_cast<uint64_t>(type));
    bool said = false;
    for (uint64_t k : said_)
        said = said || k == key;
    if (said) {
        level = SL_LOG_DEBUG;
    } else {
        said_[said_next_] = key;
        said_next_ = (said_next_ + 1) % said_limit;
    }
    SL_LOG(level, "ui", "RmlUi: %s", message.c_str());
    return true;
}

void RmlSystem::copy(const char* text) {
    std::snprintf(clipboard_, sizeof clipboard_, "%s", text ? text : "");
    (void)platform::set_clipboard_text(clipboard_);
}

void RmlSystem::SetClipboardText(const Rml::String& text) { copy(text.c_str()); }

void RmlSystem::GetClipboardText(Rml::String& text) {
    (void)platform::clipboard_text(clipboard_, sizeof clipboard_); // else the overlay's own
    text = clipboard_;
}

Rml::FileHandle RmlFiles::Open(const Rml::String& path) {
    ++opens_;
    SL_LOG(SL_LOG_WARN, "ui", "RmlUi asked for the file \"%s\"; the overlay reads no files", path.c_str());
    return 0;
}

} // namespace sonar::ui
