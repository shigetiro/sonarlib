// SPDX-License-Identifier: GPL-3.0-or-later
// RmlUi's system and file interfaces for the overlay. RmlUi's state is global: the overlay installs these at sl_ui_init
// and RmlUi keeps them until sl_ui_shutdown.
//
// Time is the overlay's own clock, the sum of its frames' deltas, so what RmlUi times follows the frames it is given
// and nothing else. Its log goes to sonarlib's, module "ui", and a message it repeats word for word goes to debug. The
// clipboard is the system's where there is one, and the overlay's own as well, so a copy pastes back without one. The
// file interface opens nothing: every file the overlay uses is built into the library (ui/embedded.hpp), and an open
// RmlUi asks for fails and is logged.
#pragma once

#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#include <cstdint>

namespace sonar::ui {

class RmlSystem final : public Rml::SystemInterface {
  public:
    void advance(double seconds) { time_ += seconds; }

    double GetElapsedTime() override { return time_; }
    bool LogMessage(Rml::Log::Type type, const Rml::String& message) override;
    void SetClipboardText(const Rml::String& text) override;
    void GetClipboardText(Rml::String& text) override;

    // What the overlay copies itself (the Classes page's Copy), by the same path as RmlUi's copies.
    void copy(const char* text);
    const char* clipboard() const { return clipboard_; }
    // RmlUi's warnings and errors so far: a port's stylesheet is refused when parsing it adds one.
    uint32_t faults() const { return faults_; }

  private:
    static constexpr uint32_t said_limit = 64; // the distinct messages remembered, oldest forgotten first

    double time_ = 0;
    uint32_t faults_ = 0;
    uint64_t said_[said_limit] = {}; // the messages said at their own level, hashed with their type
    uint32_t said_next_ = 0;
    char clipboard_[1024] = {}; // the text copied or pasted last, cut to fit
};

class RmlFiles final : public Rml::FileInterface {
  public:
    Rml::FileHandle Open(const Rml::String& path) override;
    void Close(Rml::FileHandle) override {}
    size_t Read(void*, size_t, Rml::FileHandle) override { return 0; }
    bool Seek(Rml::FileHandle, long, int) override { return false; }
    size_t Tell(Rml::FileHandle) override { return 0; }

    uint32_t opens() const { return opens_; }

  private:
    uint32_t opens_ = 0;
};

} // namespace sonar::ui
