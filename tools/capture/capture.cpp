// SPDX-License-Identifier: GPL-3.0-or-later
// sl-capture's scenes, its run of Dolphin and its comparison (capture.hpp).
#include "capture.hpp"

#include <sonar/base/sha1.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// dolphin and trace run Dolphin, whose MemoryWatcher sends to a Unix datagram socket and whose pad reads a named pipe,
// both on POSIX hosts only. On Windows sl-capture compares.
#ifndef SL_CAPTURE_DOLPHIN
#ifdef _WIN32
#define SL_CAPTURE_DOLPHIN 0
#else
#define SL_CAPTURE_DOLPHIN 1
#endif
#endif

#if SL_CAPTURE_DOLPHIN
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
#endif

namespace sonar::capture {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::string_view usage =
    "usage: sl-capture dolphin --dolphin EXE --boot FILE --scenes FILE (--out DIR | --cache DIR)\n"
    "                          --frame LOCATION --lag N --watch NAME[:BITS]=LOCATION[-LOCATION]...\n"
    "                          [--set System.Section.Key=VALUE...] [--game-ini ID Section.Key=VALUE...]\n"
    "                          [--check-counter NAME] [--timeout SECONDS]\n"
    "       sl-capture trace --dolphin EXE --boot FILE --out DIR --watches FILE [--pad FILE] [--last [PART:]TICK]\n"
    "                        [--set System.Section.Key=VALUE...] [--game-ini ID Section.Key=VALUE...]\n"
    "                        [--timeout SECONDS]\n"
    "       sl-capture compare (--reference DIR | --port-reference DIR) --port DIR --scenes FILE [--threshold N]\n"
    "                          [--share FRACTION] [--added COLUMNS [--uniform-sides | --uniform-rows |\n"
    "                          --region NAME,X,Y,W,H,ANCHOR...]]\n"
    "       sl-capture compare-trace --reference FILE --port FILE\n"
    "\n"
    "dolphin runs Dolphin headless on FILE with no input, its frame dumps on, and MemoryWatcher reading each\n"
    "LOCATION (hex address, then hex offsets: a pointer chain; A-B is the difference of two; :BITS, 8 or 16, keeps\n"
    "that many top bits of the word read, the byte or the half-word at the location). Each change of\n"
    "--frame's value is the next dump; frame n's keys are the watched values at frame n-N's change. Once every\n"
    "scene has a frame and the frame buffer has changed once more, it stops Dolphin and writes frames.tsv,\n"
    "watch.tsv, each scene's dump as SCENE.png and done into the output directory. --cache DIR writes into\n"
    "DIR/KEY, KEY the SHA-1 of Dolphin's version, the disc, the scenes and this command line, and does nothing\n"
    "when DIR/KEY/done exists; either way it prints DIR/KEY.\n"
    "\n"
    "compare compares each scene's reference SCENE.png with the port's SCENE.ppm, pixel by pixel by the largest\n"
    "RGB channel difference: a scene fails when more than FRACTION (default 0.01) of its pixels differ by more\n"
    "than N (default 16). --added COLUMNS, an even count, is for frames of a display wider than the game's: each\n"
    "SCENE.ppm is that many columns wider than its line in scenes.tsv, and its middle is what is compared;\n"
    "--uniform-sides fails a scene whose added columns are not all one color; --uniform-rows, one whose added\n"
    "columns on a side are not one color along each row, as a clear's and a rule's are; a scene whose line gives\n"
    "sides=any is not checked by either, and only its middle is compared. --region compares only its\n"
    "rectangles of the game's picture, X, Y, W and H in its pixels, each moved by its ANCHOR, left, center or\n"
    "right, by none, half or all of the added columns, as a draw anchored to that side of the display is: a\n"
    "region fails as a scene does, and when the reference shows it in one color. --port-reference DIR compares\n"
    "with another run of the port instead of Dolphin's: its scenes.tsv and SCENE.ppm, each frame its line's\n"
    "size, the scene by its name.\n"
    "\n"
    "trace runs Dolphin headless on FILE, frame dumps off, and writes trace.tsv into the output directory: a header\n"
    "of the watches' names, from the --watches file's lines NAME[:BITS]=LOCATION (# starts a comment), then a row\n"
    "for each value the first watch, the game's tick, held: every watch's value in hex at the last field it held.\n"
    "A game may set its tick back (PSO does, to 0, as the game proper starts): a row whose tick is below the row\n"
    "before's begins the trace's next part, and a tick of part 1 on is written PART:TICK, the part in decimal.\n"
    "--pad FILE plays a trace's pad and pad_c columns, the words 0 and 1 of the game's PADStatus of port 0, into\n"
    "Dolphin's first GameCube port through its Pipes controller: row T's pad as soon as the tick holds T-1, so the\n"
    "game's read at the end of tick T-1 takes it, as a console's does, and a part's first row's as soon as the tick\n"
    "holds the row before it; a row of Dolphin's whose pad differs from the file's fails the run. It stops once the\n"
    "row of --last (its tick in hex; with --pad, by default its file's last) is written.\n"
    "\n"
    "compare-trace compares two traces row by row on the part and tick both have and on the columns both name, hex\n"
    "values as numbers and \"-\" matching any; for each column that differs it prints the first tick it differs at,\n"
    "with both values.\n"
    "\n"
    "Exit status: 0 done, 1 a failed capture or scene, 2 wrong arguments or an input it cannot read.\n";

#if SL_CAPTURE_DOLPHIN
// The settings every run gives Dolphin, so a run is the console's as Dolphin plays it, at 1x with enhancements off.
constexpr const char* dolphin_settings[] = {
    "Dolphin.DSP.Backend=No Audio Output",
    "Dolphin.Core.EnableCustomRTC=True",
    "Dolphin.Core.CustomRTCValue=1008331200",
    "Dolphin.Core.SIDevice0=0",
    "Dolphin.Core.SlotA=255",
    "Dolphin.Core.SlotB=255",
    "Dolphin.Core.CPUThread=False",
    "Dolphin.Core.FPRF=True",
    "Dolphin.Core.AccurateNaNs=True",
    "Graphics.Settings.InternalResolution=1",
    "Graphics.Settings.MSAA=1",
    "Graphics.Settings.SSAA=False",
    "Graphics.Enhancements.ForceTrueColor=False",
    "Graphics.Enhancements.DisableCopyFilter=True",
    "Graphics.Enhancements.ArbitraryMipmapDetection=False",
    "Graphics.Enhancements.MaxAnisotropy=-1",
    "Graphics.Enhancements.ForceTextureFiltering=0",
    "Graphics.Settings.FastDepthCalc=False",
    "Graphics.Hacks.EFBToTextureEnable=False",
    "Graphics.Hacks.XFBToTextureEnable=False",
    "Graphics.Hacks.DeferEFBCopies=False",
    "Graphics.Hacks.EFBEmulateFormatChanges=True",
    "Graphics.Hacks.EFBAccessEnable=True",
    "Graphics.Hacks.BBoxEnable=True",
    "Graphics.Hacks.FastTextureSampling=False",
};

// And those of sl-capture dolphin, whose frames are dumped.
constexpr const char* dump_settings[] = {
    "Dolphin.Movie.DumpFrames=True",
    "Dolphin.Movie.DumpFramesSilent=True",
    "Graphics.Settings.DumpFramesAsImages=True",
    "Graphics.Settings.FrameDumpsResolutionType=2",
};

// And those of sl-capture trace --pad, whose input is a GameCube controller on port 1 that follows the pipe pad,
// with the window's focus not asked for: there is no window.
constexpr const char* pad_settings[] = {
    "Dolphin.Core.SIDevice0=6",
    "Dolphin.Input.BackgroundInput=True",
};

#endif

// ---- text ----

bool read_text(const std::string& path, std::string& out) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    char buffer[65536];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0)
        out.append(buffer, got);
    const bool ok = std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}

#if SL_CAPTURE_DOLPHIN
bool write_text(const std::string& path, std::string_view text) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    ok = std::fclose(file) == 0 && ok;
    return ok;
}
#endif

// A blank-separated list's words.
std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t' || text[i] == '\r'))
            ++i;
        const size_t start = i;
        while (i < text.size() && text[i] != ' ' && text[i] != '\t' && text[i] != '\r')
            ++i;
        if (i > start)
            out.push_back(text.substr(start, i - start));
    }
    return out;
}

// Hex digits, with or without 0x, that fit a u32.
bool parse_hex(std::string_view text, uint32_t& out) {
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        text.remove_prefix(2);
    if (text.empty())
        return false;
    uint64_t value = 0;
    for (char c : text) {
        uint32_t digit = 0;
        if (c >= '0' && c <= '9')
            digit = static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f')
            digit = static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            digit = static_cast<uint32_t>(c - 'A' + 10);
        else
            return false;
        value = value * 16 + digit;
        if (value > UINT32_MAX)
            return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

bool parse_decimal(std::string_view text, uint32_t& out) {
    if (text.empty())
        return false;
    uint64_t value = 0;
    for (char c : text) {
        if (c < '0' || c > '9')
            return false;
        value = value * 10 + static_cast<uint32_t>(c - '0');
        if (value > UINT32_MAX)
            return false;
    }
    out = static_cast<uint32_t>(value);
    return true;
}

std::string hex(uint32_t value) {
    char text[16];
    std::snprintf(text, sizeof text, "%x", value);
    return text;
}

std::string decimal(uint64_t value) {
    char text[24];
    std::snprintf(text, sizeof text, "%llu", static_cast<unsigned long long>(value));
    return text;
}

// A row's place in a trace: its part above, the game's tick below. A game may set its tick back, as PSO does to 0 as
// the game proper starts, so a tick names a row only within a part: a row whose tick is below the row before's begins
// the next part.
using Place = uint64_t;

Place place_of(uint32_t part, uint32_t tick) { return uint64_t{part} << 32 | tick; }

// TICK in hex for part 0, PART:TICK from part 1 on.
std::string place_text(Place place) {
    const uint32_t part = static_cast<uint32_t>(place >> 32), tick = static_cast<uint32_t>(place);
    return part == 0 ? hex(tick) : decimal(part) + ":" + hex(tick);
}

#if SL_CAPTURE_DOLPHIN
bool parse_place(std::string_view text, Place& out) {
    uint32_t part = 0, tick = 0;
    const size_t colon = text.find(':');
    if (colon != std::string_view::npos && !parse_decimal(text.substr(0, colon), part))
        return false;
    if (!parse_hex(colon == std::string_view::npos ? text : text.substr(colon + 1), tick))
        return false;
    out = place_of(part, tick);
    return true;
}
#endif

// The places of a trace's ticks in their order.
class Parts {
  public:
    Place next(uint32_t tick) {
        if (any_ && tick < tick_)
            ++part_;
        any_ = true;
        tick_ = tick;
        return place_of(part_, tick);
    }

  private:
    uint32_t part_ = 0, tick_ = 0;
    bool any_ = false;
};

// A key's name: letters, digits and '_'.
bool valid_key(std::string_view name) {
    if (name.empty())
        return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    return true;
}

// A scene's name, which names its files: letters, digits, '_', '-' and '.', not first.
bool valid_scene(std::string_view name) {
    if (name.empty() || name[0] == '.')
        return false;
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
              c == '.'))
            return false;
    return true;
}

// ---- scenes ----

struct Key {
    std::string name;
    uint32_t value = 0;
};

// A scene's keys on each side: the shared ones and the side's own. sides_any: its line gives sides=any, so its added
// columns are not checked (--uniform-sides, --uniform-rows).
struct Scene {
    std::string name;
    std::vector<Key> reference, port;
    bool sides_any = false;
};

bool parse_scenes(std::string_view text, std::vector<Scene>& out, std::string& error) {
    uint32_t number = 0;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++number;
        const size_t comment = line.find('#');
        if (comment != std::string_view::npos)
            line = line.substr(0, comment);
        const std::vector<std::string_view> parts = words(line);
        if (parts.empty())
            continue;
        const std::string where = "line " + decimal(number) + ": ";
        Scene scene;
        scene.name = parts[0];
        if (!valid_scene(scene.name)) {
            error = where + "'" + scene.name + "' is not a scene name (letters, digits, '_', '-' and '.')";
            return false;
        }
        for (const Scene& other : out)
            if (other.name == scene.name) {
                error = where + "scene " + scene.name + " is named twice";
                return false;
            }
        for (size_t i = 1; i < parts.size(); ++i) {
            std::string_view word = parts[i];
            if (word == "sides=any") {
                if (scene.sides_any) {
                    error = where + "scene " + scene.name + " gives sides=any twice";
                    return false;
                }
                scene.sides_any = true;
                continue;
            }
            bool reference = true, port = true;
            if (word.substr(0, 4) == "ref:") {
                port = false;
                word.remove_prefix(4);
            } else if (word.substr(0, 5) == "port:") {
                reference = false;
                word.remove_prefix(5);
            }
            const size_t equals = word.find('=');
            Key key;
            if (equals == std::string_view::npos || !valid_key(word.substr(0, equals)) ||
                !parse_hex(word.substr(equals + 1), key.value)) {
                error = where + "'" + std::string(parts[i]) + "' is not [ref:|port:]<key>=<hex>";
                return false;
            }
            key.name = word.substr(0, equals);
            if (reference)
                scene.reference.push_back(key);
            if (port)
                scene.port.push_back(key);
        }
        if (scene.reference.empty() && scene.port.empty()) {
            error = where + "scene " + scene.name + " gives no key";
            return false;
        }
        out.push_back(std::move(scene));
    }
    if (out.empty()) {
        error = "no scenes";
        return false;
    }
    return true;
}

bool load_scenes(const std::string& path, std::vector<Scene>& out, std::string& err) {
    std::string text, error;
    if (!read_text(path, text)) {
        err += "sl-capture: cannot read " + path + "\n";
        return false;
    }
    if (!parse_scenes(text, out, error)) {
        err += "sl-capture: " + path + ": " + error + "\n";
        return false;
    }
    return true;
}

// One frame of a capture: its number, the field its dump started on, and its keys in the watches' order, if it has
// them.
struct Frame {
    uint32_t number = 0;
    uint64_t field = 0;
    bool has_keys = false;
    std::vector<uint32_t> keys;
};

// Whether a frame holds every value of a side's keys. A key the frame does not have matches nothing.
bool matches(const std::vector<Key>& keys, const std::vector<std::string>& names, const Frame& frame) {
    if (!frame.has_keys)
        return false;
    for (const Key& key : keys) {
        bool found = false;
        for (size_t i = 0; i < names.size() && !found; ++i)
            found = names[i] == key.name && frame.keys[i] == key.value;
        if (!found)
            return false;
    }
    return true;
}

// ---- frames.tsv ----

#if SL_CAPTURE_DOLPHIN
std::string frames_text(const std::vector<std::string>& names, const std::vector<Frame>& frames) {
    std::string text = "frame\tfield";
    for (const std::string& name : names)
        text += "\t" + name;
    text += "\n";
    for (const Frame& frame : frames) {
        text += decimal(frame.number) + "\t" + decimal(frame.field);
        for (size_t i = 0; i < names.size(); ++i)
            text += "\t" + (frame.has_keys ? hex(frame.keys[i]) : std::string("-"));
        text += "\n";
    }
    return text;
}
#endif

bool parse_frames(std::string_view text, std::vector<std::string>& names, std::vector<Frame>& frames,
                  std::string& error) {
    size_t start = 0;
    uint32_t number = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        const std::vector<std::string_view> parts = words(text.substr(start, end - start));
        start = end + 1;
        ++number;
        if (parts.empty())
            continue;
        if (number == 1) {
            if (parts.size() < 2 || parts[0] != "frame" || parts[1] != "field") {
                error = "line 1 is not the header 'frame field <names>'";
                return false;
            }
            for (size_t i = 2; i < parts.size(); ++i)
                names.emplace_back(parts[i]);
            continue;
        }
        Frame frame;
        uint32_t field = 0;
        if (parts.size() != names.size() + 2 || !parse_decimal(parts[0], frame.number) ||
            !parse_decimal(parts[1], field)) {
            error = "line " + decimal(number) + " is not a frame";
            return false;
        }
        frame.field = field;
        frame.has_keys = parts.size() == 2 || parts[2] != "-";
        for (size_t i = 2; i < parts.size() && frame.has_keys; ++i) {
            uint32_t value = 0;
            if (!parse_hex(parts[i], value)) {
                error = "line " + decimal(number) + " is not a frame";
                return false;
            }
            frame.keys.push_back(value);
        }
        frames.push_back(std::move(frame));
    }
    if (number == 0) {
        error = "no header";
        return false;
    }
    return true;
}

// ---- the command line ----

#if SL_CAPTURE_DOLPHIN
// The values a flag takes: the words after it up to the next that starts with "--".
std::vector<std::string> flag_values(int argc, const char* const* argv, int& i) {
    std::vector<std::string> values;
    while (i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0)
        values.emplace_back(argv[++i]);
    return values;
}
#endif

// A MemoryWatcher location, "<hex address> [<hex offset> ...]", as the canonical line sl-capture writes to
// Locations.txt: upper-case hex without 0x, one space apart. MemoryWatcher names a location by its line.
bool parse_location(std::string_view text, std::string& out) {
    const std::vector<std::string_view> parts = words(text);
    if (parts.empty())
        return false;
    out.clear();
    for (std::string_view part : parts) {
        uint32_t value = 0;
        if (!parse_hex(part, value))
            return false;
        char word[16];
        std::snprintf(word, sizeof word, "%X", value);
        if (!out.empty())
            out += ' ';
        out += word;
    }
    return true;
}

// A watched value: a location's word, or the difference of two, of which `bits` top bits are kept: the byte or the
// half-word at the location when 8 or 16.
struct Watch {
    std::string name;
    size_t a = 0, b = 0; // locations
    bool difference = false;
    uint32_t bits = 32;
};

// The locations a run reads, each once, in the order first named.
class Locations {
  public:
    // A location's index, added when new. False when the text is not a location.
    bool add(std::string_view text, size_t& index) {
        std::string line;
        if (!parse_location(text, line))
            return false;
        const auto found = std::find(lines_.begin(), lines_.end(), line);
        index = static_cast<size_t>(found - lines_.begin());
        if (found == lines_.end())
            lines_.push_back(line);
        return true;
    }
    const std::vector<std::string>& lines() const { return lines_; }

  private:
    std::vector<std::string> lines_;
};

#if SL_CAPTURE_DOLPHIN
// "NAME[:BITS]=LOCATION[-LOCATION]", its locations added. False when it is not one or names one of `reserved`.
bool parse_watch(std::string_view text, Locations& locations, const std::vector<std::string_view>& reserved,
                 Watch& watch) {
    const size_t equals = text.find('=');
    if (equals == std::string_view::npos)
        return false;
    std::string_view name = text.substr(0, equals);
    const size_t colon = name.find(':');
    if (colon != std::string_view::npos) {
        if (!parse_decimal(name.substr(colon + 1), watch.bits) || (watch.bits != 8 && watch.bits != 16))
            return false;
        name = name.substr(0, colon);
    }
    watch.name = name;
    if (!valid_key(watch.name) || std::find(reserved.begin(), reserved.end(), name) != reserved.end())
        return false;
    const std::string_view location = text.substr(equals + 1);
    const size_t minus = location.find('-');
    watch.difference = minus != std::string_view::npos;
    return locations.add(location.substr(0, minus), watch.a) &&
           (!watch.difference || locations.add(location.substr(minus + 1), watch.b));
}

// A watch's value from its locations' words.
uint32_t watch_value(const Watch& watch, const std::vector<uint32_t>& values) {
    const uint32_t shift = 32 - watch.bits;
    const uint32_t a = values[watch.a] >> shift;
    return watch.difference ? a - (values[watch.b] >> shift) : a;
}

struct GameSetting {
    std::string id, section, key, value;
};

// The options of sl-capture dolphin, or of trace (`trace`), which takes --dolphin, --boot, --out, --watches, --pad,
// --last, --set, --game-ini and --timeout.
struct DolphinOptions {
    bool trace = false;
    std::string dolphin, boot, scenes, out, cache, frame, check_counter, watches_file, pad;
    uint32_t lag = 0, timeout = 300;
    Place last = 0;
    bool has_lag = false, has_last = false;
    std::vector<std::string> watches, sets;
    std::vector<GameSetting> game;
};

bool parse_dolphin_options(int argc, const char* const* argv, DolphinOptions& o, std::string& err) {
    auto bad = [&](const std::string& what) {
        err += "sl-capture: " + what + "\n" + std::string(usage);
        return false;
    };
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        std::string* single = nullptr;
        if (arg == "--dolphin")
            single = &o.dolphin;
        else if (arg == "--boot")
            single = &o.boot;
        else if (arg == "--out")
            single = &o.out;
        else if (arg == "--scenes" && !o.trace)
            single = &o.scenes;
        else if (arg == "--cache" && !o.trace)
            single = &o.cache;
        else if (arg == "--frame" && !o.trace)
            single = &o.frame;
        else if (arg == "--check-counter" && !o.trace)
            single = &o.check_counter;
        else if (arg == "--watches" && o.trace)
            single = &o.watches_file;
        else if (arg == "--pad" && o.trace)
            single = &o.pad;
        if (single) {
            if (!has_value)
                return bad(std::string(arg) + " needs a value");
            *single = argv[++i];
        } else if (arg == "--last" && o.trace) {
            if (!has_value || !parse_place(argv[i + 1], o.last))
                return bad("--last needs a tick in hex, after its part and a colon from part 1 on");
            ++i;
            o.has_last = true;
        } else if ((arg == "--lag" && !o.trace) || arg == "--timeout") {
            uint32_t& value = arg == "--lag" ? o.lag : o.timeout;
            if (!has_value || !parse_decimal(argv[i + 1], value))
                return bad(std::string(arg) + " needs a number");
            ++i;
            if (arg == "--lag")
                o.has_lag = true;
        } else if ((arg == "--watch" && !o.trace) || arg == "--set") {
            const std::vector<std::string> values = flag_values(argc, argv, i);
            if (values.empty())
                return bad(std::string(arg) + " needs a value");
            std::vector<std::string>& list = arg == "--watch" ? o.watches : o.sets;
            list.insert(list.end(), values.begin(), values.end());
        } else if (arg == "--game-ini") {
            const std::vector<std::string> values = flag_values(argc, argv, i);
            if (values.size() < 2)
                return bad("--game-ini needs an id and settings");
            for (size_t v = 1; v < values.size(); ++v) {
                const std::string& setting = values[v];
                const size_t dot = setting.find('.'), equals = setting.find('=');
                if (dot == 0 || dot == std::string::npos || equals == std::string::npos || dot + 1 >= equals)
                    return bad("'" + setting + "' is not <Section.Key>=<value>");
                o.game.push_back({values[0], setting.substr(0, dot), setting.substr(dot + 1, equals - dot - 1),
                                  setting.substr(equals + 1)});
            }
        } else {
            return bad("unknown argument '" + std::string(arg) + "'");
        }
    }
    if (o.trace) {
        if (o.dolphin.empty() || o.boot.empty() || o.out.empty() || o.watches_file.empty())
            return bad("trace needs --dolphin, --boot, --out and --watches");
        if (!o.has_last && o.pad.empty())
            return bad("trace needs --last or --pad");
    } else if (o.dolphin.empty() || o.boot.empty() || o.scenes.empty() || o.frame.empty() || !o.has_lag ||
               o.watches.empty()) {
        return bad("dolphin needs --dolphin, --boot, --scenes, --frame, --lag and --watch");
    } else if (o.out.empty() == o.cache.empty()) {
        return bad("dolphin needs one of --out and --cache");
    }
    if (o.timeout == 0)
        return bad("--timeout needs a number of seconds above 0");
    for (const std::string& set : o.sets)
        if (set.find('=') == std::string::npos || set.find('=') == 0)
            return bad("'" + set + "' is not <System.Section.Key>=<value>");
    return true;
}

// ---- running a program ----

// Starts a program with the host's environment, its standard output to `out_fd` when that is not -1. False when it
// does not start.
bool spawn(const std::vector<std::string>& args, int out_fd, pid_t& pid, std::string& error) {
    std::vector<char*> argv;
    for (const std::string& arg : args)
        argv.push_back(const_cast<char*>(arg.c_str()));
    argv.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (out_fd != -1)
        posix_spawn_file_actions_adddup2(&actions, out_fd, STDOUT_FILENO);
    const int status = posix_spawn(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (status != 0) {
        error = args[0] + ": " + std::strerror(status);
        return false;
    }
    return true;
}

std::string exit_text(int status) {
    if (WIFEXITED(status))
        return "status " + decimal(static_cast<uint32_t>(WEXITSTATUS(status)));
    if (WIFSIGNALED(status))
        return "signal " + decimal(static_cast<uint32_t>(WTERMSIG(status)));
    return "status ?";
}

// A program's standard output. False when it does not start or exits other than 0.
bool run_for_output(const std::vector<std::string>& args, std::string& out, std::string& error) {
    int fds[2];
    if (pipe(fds) != 0) {
        error = std::strerror(errno);
        return false;
    }
    pid_t pid = 0;
    if (!spawn(args, fds[1], pid, error)) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    close(fds[1]);
    char buffer[4096];
    ssize_t got = 0;
    while ((got = read(fds[0], buffer, sizeof buffer)) != 0) {
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
            break;
        out.append(buffer, static_cast<size_t>(got));
    }
    close(fds[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        error = args[0] + " exited with " + exit_text(status);
        return false;
    }
    return true;
}

// ---- the cache ----

void hash_bytes(sl_sha1_state& state, std::string_view tag, std::string_view bytes) {
    const uint64_t size = bytes.size();
    sl_sha1_update(&state, tag.data(), tag.size());
    sl_sha1_update(&state, &size, sizeof size);
    sl_sha1_update(&state, bytes.data(), bytes.size());
}

bool hash_file(sl_sha1_state& state, const fs::path& path, std::string_view name) {
    std::error_code ec;
    const uint64_t size = fs::file_size(path, ec);
    if (ec)
        return false;
    hash_bytes(state, "file", name);
    sl_sha1_update(&state, &size, sizeof size);
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    std::vector<char> buffer(size_t{1} << 20);
    uint64_t total = 0;
    size_t got = 0;
    while ((got = std::fread(buffer.data(), 1, buffer.size(), file)) > 0) {
        sl_sha1_update(&state, buffer.data(), got);
        total += got;
    }
    const bool ok = std::ferror(file) == 0 && total == size;
    std::fclose(file);
    return ok;
}

// The cache's key: Dolphin's version, the disc (every file under the directory above the boot file's sys/, by
// relative path and content in path order, or the boot file itself when it is not in a sys/), the scenes file and
// the command line.
bool cache_key(const DolphinOptions& o, int argc, const char* const* argv, std::string& key, std::string& err) {
    sl_sha1_state state;
    sl_sha1_reset(&state);
    std::string version, error;
    if (!run_for_output({o.dolphin, "--version"}, version, error)) {
        err += "sl-capture: Dolphin did not start: " + error + "\n";
        return false;
    }
    hash_bytes(state, "version", version);

    const fs::path boot(o.boot);
    const fs::path parent = boot.parent_path();
    std::error_code ec;
    if (parent.filename() == "sys") {
        const fs::path disc = parent.parent_path().empty() ? fs::path(".") : parent.parent_path();
        std::vector<std::string> files;
        for (fs::recursive_directory_iterator it(disc, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file())
                files.push_back(fs::relative(it->path(), disc, ec).generic_string());
        if (ec) {
            err += "sl-capture: cannot list " + disc.string() + ": " + ec.message() + "\n";
            return false;
        }
        std::sort(files.begin(), files.end());
        for (const std::string& file : files)
            if (!hash_file(state, disc / file, file)) {
                err += "sl-capture: cannot read " + (disc / file).string() + "\n";
                return false;
            }
    } else if (!hash_file(state, boot, boot.filename().string())) {
        err += "sl-capture: cannot read " + o.boot + "\n";
        return false;
    }

    std::string scenes;
    if (!read_text(o.scenes, scenes)) {
        err += "sl-capture: cannot read " + o.scenes + "\n";
        return false;
    }
    hash_bytes(state, "scenes", scenes);
    for (int i = 0; i < argc; ++i)
        hash_bytes(state, "argument", argv[i]);

    unsigned char digest[SL_SHA1_SIZE];
    char text[2 * SL_SHA1_SIZE + 1];
    sl_sha1_digest(&state, digest);
    sl_sha1_hex(digest, text);
    key = text;
    return true;
}

// ---- MemoryWatcher ----

// One MemoryWatcher datagram, field `field`'s: "<location>\n<hex>\n" for each location whose value changed, and a NUL.
// The values into `values`, by the locations' order. False, with error set, for one that is not MemoryWatcher's.
bool read_field(std::string_view text, uint64_t field, const std::vector<std::string>& locations,
                std::vector<uint32_t>& values, std::string& error) {
    const size_t nul = text.find('\0');
    if (nul != std::string_view::npos)
        text = text.substr(0, nul);
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    if (lines.size() % 2 != 0) {
        error = "field " + decimal(field) + ": a location without a value";
        return false;
    }
    for (size_t i = 0; i < lines.size(); i += 2) {
        const auto found = std::find(locations.begin(), locations.end(), lines[i]);
        uint32_t value = 0;
        if (found == locations.end() || !parse_hex(lines[i + 1], value)) {
            error = "field " + decimal(field) + ": '" + std::string(lines[i]) + "' '" + std::string(lines[i + 1]) +
                    "' is not a watched location and a value";
            return false;
        }
        values[static_cast<size_t>(found - locations.begin())] = value;
    }
    return true;
}

// ---- sl-capture dolphin ----

// What MemoryWatcher's datagrams have told a capture so far.
class Capture {
  public:
    Capture(std::vector<std::string> locations, size_t frame_location, std::vector<Watch> watches,
            const std::vector<Scene>& scenes, uint32_t lag)
        : locations_(std::move(locations)), frame_location_(frame_location), watches_(std::move(watches)),
          scenes_(scenes), lag_(lag), values_(locations_.size(), 0), watched_(watches_.size(), 0),
          scene_frames_(scenes.size(), 0) {
        for (const Watch& watch : watches_)
            names_.push_back(watch.name);
    }

    // One datagram: a field. False, with error set, for one that is not MemoryWatcher's.
    bool datagram(std::string_view text, std::string& error) {
        ++field_;
        const uint32_t frame_before = values_[frame_location_];
        if (!read_field(text, field_, locations_, values_, error))
            return false;
        const bool frame_changed = values_[frame_location_] != frame_before;
        for (size_t w = 0; w < watches_.size(); ++w) {
            const uint32_t value = watch_value(watches_[w], values_);
            if (value != watched_[w])
                watch_text_ += decimal(field_) + "\t" + watches_[w].name + "\t" + hex(value) + "\n";
            watched_[w] = value;
        }
        if (frame_changed)
            next_frame();
        return true;
    }

    // Every scene has a frame and the frame buffer has changed once more.
    bool ready() const {
        uint32_t last = 0;
        for (uint32_t frame : scene_frames_) {
            if (frame == 0)
                return false;
            last = std::max(last, frame);
        }
        return frames_.size() > last;
    }

    uint32_t dumps() const { return static_cast<uint32_t>(frames_.size()); }
    const std::vector<std::string>& names() const { return names_; }
    const std::vector<Frame>& frames() const { return frames_; }
    const std::vector<uint32_t>& scene_frames() const { return scene_frames_; }
    const std::string& watch_text() const { return watch_text_; }

  private:
    // The frame buffer changed: the next dump, whose keys are the watched values at frame n - lag's change.
    void next_frame() {
        snapshots_.push_back(watched_);
        Frame frame;
        frame.number = static_cast<uint32_t>(frames_.size() + 1);
        frame.field = field_;
        if (frame.number > lag_) {
            frame.has_keys = true;
            frame.keys = snapshots_[frame.number - lag_ - 1];
        }
        for (size_t s = 0; s < scenes_.size(); ++s)
            if (scene_frames_[s] == 0 && matches(scenes_[s].reference, names_, frame))
                scene_frames_[s] = frame.number;
        frames_.push_back(std::move(frame));
    }

    std::vector<std::string> locations_;
    size_t frame_location_;
    std::vector<Watch> watches_;
    const std::vector<Scene>& scenes_;
    uint32_t lag_;
    std::vector<std::string> names_;
    std::vector<uint32_t> values_, watched_, scene_frames_;
    std::vector<std::vector<uint32_t>> snapshots_;
    std::vector<Frame> frames_;
    std::string watch_text_;
    uint64_t field_ = 0;
};

// A bound datagram socket, closed and unlinked when it ends.
class Socket {
  public:
    ~Socket() {
        if (fd_ >= 0) {
            close(fd_);
            unlink(path_.c_str());
        }
    }
    bool bind_to(const std::string& path, std::string& error) {
        sockaddr_un address{};
        if (path.size() >= sizeof address.sun_path) {
            error = "the socket path " + path + " is longer than a Unix socket's " +
                    decimal(sizeof address.sun_path - 1) + " bytes; give a shorter output directory";
            return false;
        }
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        fd_ = socket(AF_UNIX, SOCK_DGRAM, 0); // SOCK_CLOEXEC is not macOS's
        if (fd_ >= 0)
            fcntl(fd_, F_SETFD, FD_CLOEXEC);
        if (fd_ < 0 || bind(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
            error = "cannot bind " + path + ": " + std::strerror(errno);
            if (fd_ >= 0)
                close(fd_);
            fd_ = -1;
            return false;
        }
        path_ = path;
        return true;
    }
    int fd() const { return fd_; }

  private:
    int fd_ = -1;
    std::string path_;
};

// Dolphin's user directory under an output directory that is new or empty: MemoryWatcher's locations and the games'
// settings. The user directory's path, or empty with err set.
std::string make_user(const std::string& out_dir, const std::vector<std::string>& locations,
                      const std::vector<GameSetting>& game, std::string& err) {
    std::error_code ec;
    if (fs::exists(out_dir, ec) && !fs::is_empty(out_dir, ec)) {
        err += "sl-capture: " + out_dir + " exists and is not empty\n";
        return {};
    }
    const std::string user = out_dir + "/user";
    fs::create_directories(user + "/MemoryWatcher", ec);
    std::string location_text;
    for (const std::string& location : locations)
        location_text += location + "\n";
    if (ec || !write_text(user + "/MemoryWatcher/Locations.txt", location_text)) {
        err += "sl-capture: cannot write " + user + "/MemoryWatcher/Locations.txt\n";
        return {};
    }
    std::vector<std::string> ids;
    for (const GameSetting& setting : game)
        if (std::find(ids.begin(), ids.end(), setting.id) == ids.end())
            ids.push_back(setting.id);
    for (const std::string& id : ids) {
        std::vector<std::string> sections;
        for (const GameSetting& setting : game)
            if (setting.id == id && std::find(sections.begin(), sections.end(), setting.section) == sections.end())
                sections.push_back(setting.section);
        std::string text;
        for (const std::string& section : sections) {
            text += "[" + section + "]\n";
            for (const GameSetting& setting : game)
                if (setting.id == id && setting.section == section)
                    text += setting.key + " = " + setting.value + "\n";
        }
        fs::create_directories(user + "/GameSettings", ec);
        if (ec || !write_text(user + "/GameSettings/" + id + ".ini", text)) {
            err += "sl-capture: cannot write " + user + "/GameSettings/" + id + ".ini\n";
            return {};
        }
    }
    return user;
}

// Dolphin's command line: headless on Vulkan, the settings every run gives it, then a command's, then the user's.
std::vector<std::string> dolphin_args(const std::string& dolphin, const std::string& user,
                                      const std::vector<const char*>& own, const std::vector<std::string>& sets,
                                      const std::string& boot) {
    std::vector<std::string> args = {dolphin, "-u", user, "-p", "headless", "-v", "Vulkan"};
    for (const char* setting : dolphin_settings) {
        args.emplace_back("-C");
        args.emplace_back(setting);
    }
    for (const char* setting : own) {
        args.emplace_back("-C");
        args.emplace_back(setting);
    }
    for (const std::string& setting : sets) {
        args.emplace_back("-C");
        args.push_back(setting);
    }
    args.emplace_back("-e");
    args.push_back(boot);
    return args;
}

// How a run of Dolphin ended.
struct Run {
    bool interrupted = false, timed_out = false, bad_datagram = false;
    int status = 0;
    std::string error;
};

// What a run does with a field: go on, stop Dolphin (SIGINT), or stop it on an error.
enum class Next { go_on, stop, fail };

// Runs Dolphin on `args`, giving each of MemoryWatcher's datagrams on `socket` to `field`, until it says stop or
// fail, then waits for Dolphin to exit: SIGINT, and SIGKILL past `timeout` seconds from the start. The fields after a
// stop are read and left uncounted. False when Dolphin does not start.
template <typename Field>
bool run_dolphin(const std::vector<std::string>& args, int socket, uint32_t timeout, Field&& field, Run& run) {
    pid_t pid = 0;
    if (!spawn(args, -1, pid, run.error))
        return false;
    const Clock::time_point deadline = Clock::now() + std::chrono::seconds(timeout);
    bool exited = false;
    std::vector<char> buffer(size_t{1} << 20);
    // Reads every datagram waiting.
    auto drain = [&] {
        for (;;) {
            iovec io{buffer.data(), buffer.size()};
            msghdr message{};
            message.msg_iov = &io;
            message.msg_iovlen = 1;
            const ssize_t got = recvmsg(socket, &message, MSG_DONTWAIT);
            if (got < 0 && errno == EINTR)
                continue;
            if (got < 0)
                return;
            if (run.interrupted || run.bad_datagram)
                continue;
            Next next = Next::fail;
            if ((message.msg_flags & MSG_TRUNC) != 0)
                run.error = "a datagram larger than " + decimal(buffer.size()) + " bytes";
            else
                next = field(std::string_view(buffer.data(), static_cast<size_t>(got)), run.error);
            if (next == Next::fail) {
                run.bad_datagram = true;
            } else if (next == Next::stop) {
                kill(pid, SIGINT);
                run.interrupted = true;
            }
        }
    };
    while (!exited) {
        pollfd wait{socket, POLLIN, 0};
        poll(&wait, 1, 50);
        drain();
        if (run.bad_datagram && !run.interrupted) {
            kill(pid, SIGINT);
            run.interrupted = true;
        }
        const pid_t done = waitpid(pid, &run.status, WNOHANG);
        if (done == pid) {
            exited = true;
            drain();
        } else if (Clock::now() > deadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &run.status, 0) < 0 && errno == EINTR) {}
            run.timed_out = true;
            break;
        }
    }
    return true;
}

int run_capture(const DolphinOptions& o, const std::vector<Scene>& scenes, const std::string& out_dir,
                std::string& err) {
    // The locations, the frame's first, each once, and the watches on them.
    Locations locations;
    size_t frame_location = 0;
    if (!locations.add(o.frame, frame_location)) {
        err += "sl-capture: --frame '" + o.frame + "' is not a location\n";
        return 2;
    }
    std::vector<Watch> watches;
    for (const std::string& text : o.watches) {
        Watch watch;
        if (!parse_watch(text, locations, {"frame", "field"}, watch)) {
            err += "sl-capture: --watch '" + text + "' is not <name>[:<bits>]=<location>[-<location>]\n";
            return 2;
        }
        for (const Watch& other : watches)
            if (other.name == watch.name) {
                err += "sl-capture: --watch " + watch.name + " is given twice\n";
                return 2;
            }
        watches.push_back(std::move(watch));
    }
    auto watched = [&](const std::string& name) {
        return std::any_of(watches.begin(), watches.end(), [&](const Watch& w) { return w.name == name; });
    };
    if (!o.check_counter.empty() && !watched(o.check_counter)) {
        err += "sl-capture: --check-counter " + o.check_counter + " is not watched\n";
        return 2;
    }
    // A reference key no watch gives matches no frame, so its scene would have none.
    bool unmatched = false;
    for (const Scene& scene : scenes)
        for (const Key& key : scene.reference)
            if (!watched(key.name)) {
                err += "sl-capture: scene " + scene.name + " has no frame: no --watch gives its key " + key.name + "\n";
                unmatched = true;
            }
    if (unmatched)
        return 1;

    const std::string user = make_user(out_dir, locations.lines(), o.game, err);
    if (user.empty())
        return 2;
    Socket socket;
    std::string error;
    if (!socket.bind_to(user + "/MemoryWatcher/MemoryWatcher", error)) {
        err += "sl-capture: " + error + "\n";
        return 2;
    }
    const std::vector<std::string> args =
        dolphin_args(o.dolphin, user, {std::begin(dump_settings), std::end(dump_settings)}, o.sets, o.boot);

    Capture capture(locations.lines(), frame_location, watches, scenes, o.lag);
    Run run;
    if (!run_dolphin(
            args, socket.fd(), o.timeout,
            [&](std::string_view datagram, std::string& field_error) {
                if (!capture.datagram(datagram, field_error))
                    return Next::fail;
                return capture.ready() ? Next::stop : Next::go_on;
            },
            run)) {
        err += "sl-capture: Dolphin did not start: " + run.error + "\n";
        return 1;
    }
    const bool bad_datagram = run.bad_datagram, timed_out = run.timed_out, interrupted = run.interrupted;
    const int status = run.status;
    error = run.error;
    std::error_code ec;

    std::vector<std::string> failures;
    if (bad_datagram)
        failures.push_back("MemoryWatcher sent " + error);
    if (timed_out)
        failures.push_back("Dolphin ran past --timeout's " + decimal(o.timeout) + " s and was killed");
    else if (!interrupted)
        failures.push_back("Dolphin exited before every scene had a frame, with " + exit_text(status));
    for (size_t s = 0; s < scenes.size(); ++s)
        if (capture.scene_frames()[s] == 0)
            failures.push_back("scene " + scenes[s].name + " has no frame");

    if (!write_text(out_dir + "/frames.tsv", frames_text(capture.names(), capture.frames())) ||
        !write_text(out_dir + "/watch.tsv", capture.watch_text())) {
        err += "sl-capture: cannot write " + out_dir + "/frames.tsv or watch.tsv\n";
        return 1;
    }

    if (failures.empty()) {
        // Every dump up to the SIGINT's, the last of which Dolphin writes on it.
        const std::string dumps = user + "/Dump/Frames/framedump_";
        uint32_t missing = 0, first_missing = 0;
        for (uint32_t n = 1; n <= capture.dumps(); ++n)
            if (!fs::exists(dumps + decimal(n) + ".png", ec)) {
                first_missing = missing == 0 ? n : first_missing;
                ++missing;
            }
        if (missing > 0)
            failures.push_back("dump framedump_" + decimal(first_missing) + ".png is missing (" + decimal(missing) +
                               " of " + decimal(capture.dumps()) + " dumps)");

        // From the first frame with keys, the counter is the frame's number while it grows by 1: the lag is right.
        if (!o.check_counter.empty()) {
            size_t index = 0;
            while (capture.names()[index] != o.check_counter)
                ++index;
            const std::vector<Frame>& frames = capture.frames();
            size_t first = 0;
            while (first < frames.size() && !frames[first].has_keys)
                ++first;
            for (size_t f = first; f < frames.size(); ++f) {
                const Frame& frame = frames[f];
                if (f > first && (!frame.has_keys || frame.keys[index] != frames[f - 1].keys[index] + 1))
                    break;
                if (frame.keys[index] != frame.number) {
                    failures.push_back("--check-counter " + o.check_counter + ": frame " + decimal(frame.number) +
                                       " has " + decimal(frame.keys[index]) + ", not its number");
                    break;
                }
            }
        }
    }
    if (failures.empty())
        for (size_t s = 0; s < scenes.size(); ++s) {
            const std::string from = user + "/Dump/Frames/framedump_" + decimal(capture.scene_frames()[s]) + ".png";
            fs::copy_file(from, out_dir + "/" + scenes[s].name + ".png", fs::copy_options::overwrite_existing, ec);
            if (ec)
                failures.push_back("cannot copy " + from + ": " + ec.message());
        }
    if (failures.empty() && !write_text(out_dir + "/done", ""))
        failures.push_back("cannot write " + out_dir + "/done");
    for (const std::string& failure : failures)
        err += "sl-capture: " + failure + "\n";
    return failures.empty() ? 0 : 1;
}

int dolphin_command(int argc, const char* const* argv, std::string& out, std::string& err) {
    DolphinOptions o;
    if (!parse_dolphin_options(argc, argv, o, err))
        return 2;
    std::vector<Scene> scenes;
    if (!load_scenes(o.scenes, scenes, err))
        return 2;
    if (o.out.empty()) {
        std::string key;
        if (!cache_key(o, argc, argv, key, err))
            return 1;
        const std::string dir = o.cache + "/" + key;
        std::error_code ec;
        if (fs::exists(dir + "/done", ec)) {
            out += dir + "\n";
            return 0;
        }
        // A capture that did not finish.
        fs::remove_all(dir, ec);
        if (ec) {
            err += "sl-capture: cannot remove " + dir + ": " + ec.message() + "\n";
            return 2;
        }
        const int status = run_capture(o, scenes, dir, err);
        if (status == 0)
            out += dir + "\n";
        return status;
    }
    return run_capture(o, scenes, o.out, err);
}

#endif // SL_CAPTURE_DOLPHIN

// ---- sl-capture trace ----

// A trace: its columns' names, the first the tick's, and its rows, each a tick's values as text, with their places.
struct Table {
    std::vector<std::string> names;
    std::vector<std::vector<std::string>> rows;
    std::vector<Place> places;
};

bool parse_table(std::string_view text, Table& out, std::string& error) {
    size_t start = 0;
    uint32_t number = 0, before = 0;
    Parts parts_of;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        const std::vector<std::string_view> parts = words(text.substr(start, end - start));
        start = end + 1;
        ++number;
        if (parts.empty())
            continue;
        std::vector<std::string> row(parts.begin(), parts.end());
        if (out.names.empty()) {
            out.names = std::move(row);
            continue;
        }
        uint32_t tick = 0;
        if (row.size() != out.names.size() || !parse_hex(row[0], tick)) {
            error =
                "line " + decimal(number) + " is not a row of " + decimal(out.names.size()) + " values, a tick first";
            return false;
        }
        if (!out.rows.empty() && tick == before) {
            error = "line " + decimal(number) + " has the tick of the row before";
            return false;
        }
        before = tick;
        out.places.push_back(parts_of.next(tick));
        out.rows.push_back(std::move(row));
    }
    if (out.names.empty()) {
        error = "no header";
        return false;
    }
    return true;
}

bool load_table(const std::string& path, Table& out, std::string& err) {
    std::string text, error;
    if (!read_text(path, text)) {
        err += "sl-capture: cannot read " + path + "\n";
        return false;
    }
    if (!parse_table(text, out, error)) {
        err += "sl-capture: " + path + ": " + error + "\n";
        return false;
    }
    return true;
}

#if SL_CAPTURE_DOLPHIN
// A row of --pad's file: its place and the words 0 and 1 of PADStatus the game reads at the end of the row before.
struct PadRow {
    Place place = 0;
    uint32_t pad = 0, pad_c = 0;
};

// PADStatus's buttons as Dolphin's pipe names them.
constexpr struct {
    uint32_t bit;
    const char* name;
} pad_buttons[] = {{0x0001, "D_LEFT"}, {0x0002, "D_RIGHT"}, {0x0004, "D_DOWN"}, {0x0008, "D_UP"},
                   {0x0010, "Z"},      {0x0020, "R"},       {0x0040, "L"},      {0x0100, "A"},
                   {0x0200, "B"},      {0x0400, "X"},       {0x0800, "Y"},      {0x1000, "START"}};

// The bits of the words a pipe pad drives: the buttons above and the sticks, and every bit of word 1.
constexpr uint32_t pad_mask = 0x1F7FFFFFu;

// A stick's or a trigger's value as the pipe takes it, so that Dolphin's mapping, 127 * x + 128 for a stick with the
// gate and calibration GCPadNew.ini gives it and 255 * x for a trigger, rounded, gives the byte back.
std::string axis_value(int32_t value, double scale, double center) {
    char text[32];
    std::snprintf(text, sizeof text, "%.9g", center + value / scale);
    return text;
}

// The pipe's commands that take the pad from words `from` to words `to`.
std::string pad_commands(const PadRow& from, const PadRow& to) {
    std::string text;
    const uint32_t from_buttons = from.pad >> 16, to_buttons = to.pad >> 16;
    for (const auto& button : pad_buttons)
        if ((from_buttons & button.bit) != (to_buttons & button.bit))
            text += std::string((to_buttons & button.bit) != 0 ? "PRESS " : "RELEASE ") + button.name + "\n";
    auto signed_byte = [](uint32_t word, uint32_t shift) {
        return static_cast<int32_t>(static_cast<int8_t>(static_cast<uint8_t>(word >> shift)));
    };
    if ((from.pad & 0xFFFF) != (to.pad & 0xFFFF))
        text += "SET MAIN " + axis_value(signed_byte(to.pad, 8), 254.0, 0.5) + " " +
                axis_value(signed_byte(to.pad, 0), 254.0, 0.5) + "\n";
    if ((from.pad_c >> 16) != (to.pad_c >> 16))
        text += "SET C " + axis_value(signed_byte(to.pad_c, 24), 254.0, 0.5) + " " +
                axis_value(signed_byte(to.pad_c, 16), 254.0, 0.5) + "\n";
    if (((from.pad_c >> 8) & 0xFF) != ((to.pad_c >> 8) & 0xFF))
        text += "SET L " + axis_value(static_cast<int32_t>((to.pad_c >> 8) & 0xFF), 255.0, 0.0) + "\n";
    if ((from.pad_c & 0xFF) != (to.pad_c & 0xFF))
        text += "SET R " + axis_value(static_cast<int32_t>(to.pad_c & 0xFF), 255.0, 0.0) + "\n";
    return text;
}

// GCPadNew.ini's GameCube controller on port 1, on the pipe pad: each button and axis on its pipe input, the sticks'
// gates and calibrations alike and without dead zones, so the pipe's values reach PADStatus unchanged.
std::string pad_ini() {
    auto stick = [](const char* group, const char* axis) {
        const std::string g = group, a = axis;
        return g + "/Up = `Axis " + a + " Y +`\n" + g + "/Down = `Axis " + a + " Y -`\n" + g + "/Left = `Axis " + a +
               " X -`\n" + g + "/Right = `Axis " + a + " X +`\n" + g +
               "/Calibration = 100.00 100.00 100.00 100.00 100.00 100.00 100.00 100.00\n" + g + "/Gate Size = 100.0\n" +
               g + "/Dead Zone = 0.0\n" + g + "/Virtual Notches = 0\n";
    };
    return "[GCPad1]\nDevice = Pipe/0/pad\nButtons/A = `Button A`\nButtons/B = `Button B`\nButtons/X = `Button X`\n"
           "Buttons/Y = `Button Y`\nButtons/Z = `Button Z`\nButtons/Start = `Button START`\n" +
           stick("Main Stick", "MAIN") + stick("C-Stick", "C") +
           "Triggers/L = `Button L`\nTriggers/R = `Button R`\nTriggers/L-Analog = `Axis L +`\n"
           "Triggers/R-Analog = `Axis R +`\nTriggers/Dead Zone = 0.0\nD-Pad/Up = `Button D_UP`\n"
           "D-Pad/Down = `Button D_DOWN`\nD-Pad/Left = `Button D_LEFT`\nD-Pad/Right = `Button D_RIGHT`\n";
}

// What MemoryWatcher's datagrams have told a trace so far, and the pad it plays.
class Trace {
  public:
    Trace(std::vector<std::string> locations, std::vector<Watch> watches, std::vector<PadRow> pads, size_t pad_watch,
          size_t pad_c_watch, std::string fifo, Place last)
        : locations_(std::move(locations)), watches_(std::move(watches)), pads_(std::move(pads)), pad_watch_(pad_watch),
          pad_c_watch_(pad_c_watch), fifo_(std::move(fifo)), last_(last), values_(locations_.size(), 0) {
        for (size_t w = 0; w < watches_.size(); ++w)
            text_ += (w == 0 ? "" : "\t") + watches_[w].name;
        text_ += "\n";
    }
    ~Trace() {
        if (fd_ >= 0)
            close(fd_);
    }

    // One datagram: a field.
    Next datagram(std::string_view text, std::string& error) {
        ++field_;
        if (!read_field(text, field_, locations_, values_, error))
            return Next::fail;
        std::vector<uint32_t> now(watches_.size());
        for (size_t w = 0; w < watches_.size(); ++w)
            now[w] = watch_value(watches_[w], values_);
        const bool first = field_ == 1, new_tick = first || now[0] != held_[0];
        if (!first && new_tick) {
            // held_ is the last field of its tick: its row.
            const Place at = held_place_;
            for (size_t w = 0; w < held_.size(); ++w)
                text_ += (w == 0 ? "" : "\t") + hex(held_[w]);
            text_ += "\n";
            const auto pad = std::find_if(pads_.begin(), pads_.end(), [&](const PadRow& r) { return r.place == at; });
            if (pad != pads_.end() && pad_watch_ < watches_.size()) {
                const uint32_t c = pad_c_watch_ < watches_.size() ? held_[pad_c_watch_] : pad->pad_c;
                if ((held_[pad_watch_] & pad_mask) != (pad->pad & pad_mask) || c != pad->pad_c) {
                    error = "tick " + place_text(at) + ": the game read pad " + hex(held_[pad_watch_]) + " " + hex(c) +
                            ", not --pad's " + hex(pad->pad) + " " + hex(pad->pad_c) + ": the press came late";
                    pad_failed_ = true;
                    return Next::fail;
                }
            }
            if (at >= last_) {
                done_ = true;
                held_ = std::move(now);
                return Next::stop;
            }
        }
        held_ = std::move(now);
        // The pads of the ticks up to the next, which the game reads at the end of this one: in this part, up to this
        // tick + 1; a later part's first row once this tick is the row before it.
        if (new_tick) {
            held_place_ = parts_.next(held_[0]);
            const auto due = [&](size_t i) {
                const Place p = pads_[i].place;
                return p <= held_place_ + 1 ||
                       (i > 0 && pads_[i - 1].place <= held_place_ && p >> 32 > held_place_ >> 32);
            };
            PadRow to = sent_;
            while (next_pad_ < pads_.size() && due(next_pad_))
                to = pads_[next_pad_++];
            const std::string commands = pad_commands(sent_, to);
            if (!commands.empty() && !write_pipe(commands, error))
                return Next::fail;
            sent_ = to;
        }
        return Next::go_on;
    }

    bool done() const { return done_; }
    bool pad_failed() const { return pad_failed_; }
    const std::string& text() const { return text_; }

  private:
    bool write_pipe(const std::string& commands, std::string& error) {
        if (fd_ < 0)
            fd_ = open(fifo_.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd_ < 0) {
            error = "field " + decimal(field_) + ": cannot open the pipe " + fifo_ + ": " + std::strerror(errno);
            return false;
        }
        if (write(fd_, commands.data(), commands.size()) != static_cast<ssize_t>(commands.size())) {
            error = "field " + decimal(field_) + ": cannot write the pipe " + fifo_ + ": " + std::strerror(errno);
            return false;
        }
        return true;
    }

    std::vector<std::string> locations_;
    std::vector<Watch> watches_;
    std::vector<PadRow> pads_;
    size_t pad_watch_, pad_c_watch_, next_pad_ = 0;
    std::string fifo_;
    Place last_, held_place_ = 0;
    Parts parts_;
    std::vector<uint32_t> values_, held_;
    PadRow sent_;
    std::string text_;
    uint64_t field_ = 0;
    int fd_ = -1;
    bool done_ = false, pad_failed_ = false;
};

int trace_command(int argc, const char* const* argv, std::string& out, std::string& err) {
    (void)out;
    DolphinOptions o;
    o.trace = true;
    if (!parse_dolphin_options(argc, argv, o, err))
        return 2;

    // The watches, the tick's first.
    std::string text, error;
    if (!read_text(o.watches_file, text)) {
        err += "sl-capture: cannot read " + o.watches_file + "\n";
        return 2;
    }
    Locations locations;
    std::vector<Watch> watches;
    uint32_t number = 0;
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos)
            end = text.size();
        std::string_view line = std::string_view(text).substr(start, end - start);
        start = end + 1;
        ++number;
        const size_t comment = line.find('#');
        if (comment != std::string_view::npos)
            line = line.substr(0, comment);
        const std::vector<std::string_view> parts = words(line);
        if (parts.empty())
            continue;
        // The line without its blanks at either end: a pointer chain's location has blanks inside.
        line = line.substr(static_cast<size_t>(parts.front().data() - line.data()));
        line = line.substr(0, static_cast<size_t>(parts.back().data() + parts.back().size() - line.data()));
        Watch watch;
        if (!parse_watch(line, locations, {}, watch)) {
            err += "sl-capture: " + o.watches_file + ": line " + decimal(number) +
                   " is not <name>[:<bits>]=<location>[-<location>]\n";
            return 2;
        }
        for (const Watch& other : watches)
            if (other.name == watch.name) {
                err += "sl-capture: " + o.watches_file + ": " + watch.name + " is named twice\n";
                return 2;
            }
        watches.push_back(std::move(watch));
    }
    if (watches.empty()) {
        err += "sl-capture: " + o.watches_file + " names no watch\n";
        return 2;
    }
    auto watch_index = [&](std::string_view name) {
        size_t w = 0;
        while (w < watches.size() && watches[w].name != name)
            ++w;
        return w;
    };

    // --pad's rows.
    std::vector<PadRow> pads;
    const size_t pad_watch = watch_index("pad"), pad_c_watch = watch_index("pad_c");
    if (!o.pad.empty()) {
        Table table;
        if (!load_table(o.pad, table, err))
            return 2;
        size_t pad = 0, pad_c = 0;
        while (pad < table.names.size() && table.names[pad] != "pad")
            ++pad;
        while (pad_c < table.names.size() && table.names[pad_c] != "pad_c")
            ++pad_c;
        if (pad == table.names.size()) {
            err += "sl-capture: --pad " + o.pad + " has no column pad\n";
            return 2;
        }
        if (pad_watch == watches.size()) {
            err += "sl-capture: --pad needs a watch named pad, the game's pad's word 0\n";
            return 2;
        }
        for (size_t r = 0; r < table.rows.size(); ++r) {
            const std::vector<std::string>& row = table.rows[r];
            PadRow p;
            p.place = table.places[r];
            if (!parse_hex(row[pad], p.pad) || (pad_c < table.names.size() && !parse_hex(row[pad_c], p.pad_c))) {
                err += "sl-capture: --pad " + o.pad + ": tick " + place_text(p.place) + " has no pad\n";
                return 2;
            }
            pads.push_back(p);
        }
        if (!o.has_last && pads.empty()) {
            err += "sl-capture: --pad " + o.pad + " has no rows\n";
            return 2;
        }
        if (!o.has_last)
            o.last = pads.back().place;
    }

    const std::string user = make_user(o.out, locations.lines(), o.game, err);
    if (user.empty())
        return 2;
    std::vector<const char*> own;
    const std::string fifo = user + "/Pipes/pad";
    if (!o.pad.empty()) {
        std::error_code ec;
        fs::create_directories(user + "/Config", ec);
        fs::create_directories(user + "/Pipes", ec);
        if (ec || !write_text(user + "/Config/GCPadNew.ini", pad_ini()) || mkfifo(fifo.c_str(), 0600) != 0) {
            err += "sl-capture: cannot make " + user + "/Config/GCPadNew.ini and the pipe " + fifo + "\n";
            return 2;
        }
        own.assign(std::begin(pad_settings), std::end(pad_settings));
    }
    Socket socket;
    if (!socket.bind_to(user + "/MemoryWatcher/MemoryWatcher", error)) {
        err += "sl-capture: " + error + "\n";
        return 2;
    }
    const std::vector<std::string> args = dolphin_args(o.dolphin, user, own, o.sets, o.boot);

    // A write to the pipe after Dolphin has gone fails with EPIPE rather than ending sl-capture.
    struct sigaction ignore{}, before{};
    ignore.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ignore, &before);
    Trace trace(locations.lines(), watches, std::move(pads), pad_watch, pad_c_watch, fifo, o.last);
    Run run;
    const bool started = run_dolphin(
        args, socket.fd(), o.timeout,
        [&](std::string_view datagram, std::string& field_error) { return trace.datagram(datagram, field_error); },
        run);
    sigaction(SIGPIPE, &before, nullptr);
    if (!started) {
        err += "sl-capture: Dolphin did not start: " + run.error + "\n";
        return 1;
    }

    std::vector<std::string> failures;
    if (run.bad_datagram)
        failures.push_back(trace.pad_failed() ? run.error : "MemoryWatcher sent " + run.error);
    if (run.timed_out)
        failures.push_back("Dolphin ran past --timeout's " + decimal(o.timeout) + " s and was killed");
    else if (!run.bad_datagram && !trace.done())
        failures.push_back("Dolphin exited before tick " + place_text(o.last) + "'s row, with " +
                           exit_text(run.status));
    if (!write_text(o.out + "/trace.tsv", trace.text()))
        failures.push_back("cannot write " + o.out + "/trace.tsv");
    for (const std::string& failure : failures)
        err += "sl-capture: " + failure + "\n";
    return failures.empty() ? 0 : 1;
}

#endif // SL_CAPTURE_DOLPHIN

// ---- sl-capture compare-trace ----

int compare_trace_command(int argc, const char* const* argv, std::string& out, std::string& err) {
    std::string reference_path, port_path;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        std::string* single = arg == "--reference" ? &reference_path : arg == "--port" ? &port_path : nullptr;
        if (single == nullptr || i + 1 >= argc) {
            err += "sl-capture: unknown argument or a flag without a value: '" + std::string(arg) + "'\n" +
                   std::string(usage);
            return 2;
        }
        *single = argv[++i];
    }
    if (reference_path.empty() || port_path.empty()) {
        err += "sl-capture: compare-trace needs --reference and --port\n" + std::string(usage);
        return 2;
    }
    Table reference, port;
    if (!load_table(reference_path, reference, err) || !load_table(port_path, port, err))
        return 2;
    if (reference.names[0] != port.names[0]) {
        err += "sl-capture: the traces' ticks are named " + reference.names[0] + " and " + port.names[0] + "\n";
        return 2;
    }
    // The columns both name: the reference's and the port's index of each.
    std::vector<std::pair<size_t, size_t>> columns;
    for (size_t r = 1; r < reference.names.size(); ++r)
        for (size_t p = 1; p < port.names.size(); ++p)
            if (reference.names[r] == port.names[p])
                columns.emplace_back(r, p);
    std::map<Place, size_t> port_rows;
    for (size_t p = 0; p < port.rows.size(); ++p)
        port_rows.emplace(port.places[p], p);
    // Each column's first difference: the place and both values.
    struct Difference {
        Place place = 0;
        size_t column = 0;
        std::string reference, port;
    };
    std::vector<Difference> differences;
    std::vector<bool> differs(columns.size(), false);
    uint64_t compared = 0;
    Place first = 0, last = 0;
    for (size_t r = 0; r < reference.rows.size(); ++r) {
        const std::vector<std::string>& row = reference.rows[r];
        const Place at = reference.places[r];
        const auto found = port_rows.find(at);
        if (found == port_rows.end())
            continue;
        first = compared == 0 ? at : first;
        last = at;
        ++compared;
        const std::vector<std::string>& other = port.rows[found->second];
        for (size_t c = 0; c < columns.size(); ++c) {
            const std::string &a = row[columns[c].first], &b = other[columns[c].second];
            uint32_t value_a = 0, value_b = 0;
            const bool same = a == b || a == "-" || b == "-" ||
                              (parse_hex(a, value_a) && parse_hex(b, value_b) && value_a == value_b);
            if (!differs[c] && !same) {
                differs[c] = true;
                differences.push_back({at, c, a, b});
            }
        }
    }
    if (compared == 0) {
        err += "sl-capture: the traces have no tick in common\n";
        return 1;
    }
    out += "sl-capture: ticks " + place_text(first) + " to " + place_text(last) + ", " + decimal(compared) +
           " of them, columns " + decimal(columns.size()) + ", differing " + decimal(differences.size()) + "\n";
    for (const Difference& d : differences)
        out += "sl-capture: " + reference.names[columns[d.column].first] + " differs from tick " + place_text(d.place) +
               ": reference " + d.reference + " port " + d.port + "\n";
    return differences.empty() ? 0 : 1;
}

// ---- sl-capture compare ----

struct Image {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgb;
};

bool load_png(const std::string& path, Image& out) {
    SDL_Surface* loaded = SDL_LoadPNG(path.c_str());
    if (!loaded)
        return false;
    SDL_Surface* rgb = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGB24);
    SDL_DestroySurface(loaded);
    if (!rgb)
        return false;
    out.width = static_cast<uint32_t>(rgb->w);
    out.height = static_cast<uint32_t>(rgb->h);
    const size_t row = size_t{out.width} * 3;
    out.rgb.resize(row * out.height);
    for (uint32_t y = 0; y < out.height; ++y)
        std::memcpy(out.rgb.data() + y * row,
                    static_cast<const uint8_t*>(rgb->pixels) + y * static_cast<size_t>(rgb->pitch), row);
    SDL_DestroySurface(rgb);
    return true;
}

bool save_png(const std::string& path, const Image& image) {
    SDL_Surface* surface =
        SDL_CreateSurfaceFrom(static_cast<int>(image.width), static_cast<int>(image.height), SDL_PIXELFORMAT_RGB24,
                              const_cast<uint8_t*>(image.rgb.data()), static_cast<int>(image.width * 3));
    if (!surface)
        return false;
    const bool saved = SDL_SavePNG(surface, path.c_str());
    SDL_DestroySurface(surface);
    return saved;
}

// A binary PPM (P6) of 8-bit channels.
bool load_ppm(const std::string& path, Image& out) {
    std::string text;
    if (!read_text(path, text) || text.size() < 2 || text[0] != 'P' || text[1] != '6')
        return false;
    size_t pos = 2;
    uint32_t fields[3] = {};
    for (uint32_t& field : fields) {
        for (;;) {
            while (pos < text.size() &&
                   (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\n' || text[pos] == '\r'))
                ++pos;
            if (pos < text.size() && text[pos] == '#') {
                while (pos < text.size() && text[pos] != '\n')
                    ++pos;
                continue;
            }
            break;
        }
        const size_t start = pos;
        while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9')
            ++pos;
        if (!parse_decimal(std::string_view(text).substr(start, pos - start), field))
            return false;
    }
    if (fields[2] != 255 || pos >= text.size())
        return false;
    ++pos; // the one blank before the pixels
    out.width = fields[0];
    out.height = fields[1];
    const size_t size = size_t{out.width} * out.height * 3;
    if (text.size() - pos != size)
        return false;
    out.rgb.assign(text.begin() + static_cast<std::ptrdiff_t>(pos), text.end());
    return true;
}

// A line of the port's scenes.tsv.
struct PortScene {
    uint32_t frame = 0, x = 0, y = 0, width = 0, height = 0;
};

bool parse_port_scenes(std::string_view text, std::map<std::string, PortScene>& out, std::string& error) {
    size_t start = 0;
    uint32_t number = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        const std::vector<std::string_view> parts = words(text.substr(start, end - start));
        start = end + 1;
        ++number;
        if (parts.empty())
            continue;
        PortScene scene;
        if (parts.size() != 6 || !parse_decimal(parts[1], scene.frame) || !parse_decimal(parts[2], scene.x) ||
            !parse_decimal(parts[3], scene.y) || !parse_decimal(parts[4], scene.width) ||
            !parse_decimal(parts[5], scene.height)) {
            error = "line " + decimal(number) + " is not '<scene> <frame> <x> <y> <width> <height>'";
            return false;
        }
        out[std::string(parts[0])] = scene;
    }
    return true;
}

// A rectangle of the game's picture that compare looks at on its own (--region), at its place in a wider frame by its
// anchor: `shift` halves of the added columns to its right, 0 for left, 1 for center and 2 for right.
struct Region {
    std::string name;
    uint32_t x = 0, y = 0, width = 0, height = 0, shift = 0;
};

// "NAME,X,Y,W,H,ANCHOR", its size not zero and its anchor left, center or right.
bool parse_region(std::string_view text, Region& out) {
    std::vector<std::string_view> parts;
    for (size_t start = 0;;) {
        const size_t comma = text.find(',', start);
        parts.push_back(text.substr(start, comma == std::string_view::npos ? comma : comma - start));
        if (comma == std::string_view::npos)
            break;
        start = comma + 1;
    }
    if (parts.size() != 6 || !valid_scene(parts[0]) || !parse_decimal(parts[1], out.x) ||
        !parse_decimal(parts[2], out.y) || !parse_decimal(parts[3], out.width) ||
        !parse_decimal(parts[4], out.height) || out.width == 0 || out.height == 0)
        return false;
    if (parts[5] == "left")
        out.shift = 0;
    else if (parts[5] == "center")
        out.shift = 1;
    else if (parts[5] == "right")
        out.shift = 2;
    else
        return false;
    out.name = parts[0];
    return true;
}

// Two frames' rectangles, `width` x `height` from row `top`, from column `mine_x` of the port's and `ref_x` of the
// reference's, compared pixel by pixel by the largest RGB channel difference: the largest, the pixels past
// `threshold`, and a picture of the rectangle, each pixel its difference in gray or red past the threshold.
struct Difference {
    uint32_t largest = 0;
    uint64_t differing = 0;
    Image picture;
};

Difference difference(const Image& mine, uint32_t mine_x, const Image& ref, uint32_t ref_x, uint32_t top,
                      uint32_t width, uint32_t height, uint32_t threshold) {
    Difference out;
    out.picture.width = width;
    out.picture.height = height;
    out.picture.rgb.resize(size_t{width} * height * 3);
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const uint8_t* a = mine.rgb.data() + (size_t{top + y} * mine.width + mine_x + x) * 3;
            const uint8_t* b = ref.rgb.data() + (size_t{top + y} * ref.width + ref_x + x) * 3;
            uint32_t d = 0;
            for (uint32_t c = 0; c < 3; ++c)
                d = std::max(d, static_cast<uint32_t>(a[c] > b[c] ? a[c] - b[c] : b[c] - a[c]));
            out.largest = std::max(out.largest, d);
            uint8_t* pixel = out.picture.rgb.data() + (size_t{y} * width + x) * 3;
            if (d > threshold) {
                ++out.differing;
                pixel[0] = 255;
                pixel[1] = pixel[2] = 0;
            } else {
                pixel[0] = pixel[1] = pixel[2] = static_cast<uint8_t>(d);
            }
        }
    return out;
}

// Whether a frame's rectangle, `width` x `height` from (`left`, `top`), is all one color.
bool one_color(const Image& frame, uint32_t left, uint32_t top, uint32_t width, uint32_t height) {
    const uint8_t* first = frame.rgb.data() + (size_t{top} * frame.width + left) * 3;
    for (uint32_t y = top; y < top + height; ++y)
        for (uint32_t x = left; x < left + width; ++x)
            if (std::memcmp(frame.rgb.data() + (size_t{y} * frame.width + x) * 3, first, 3) != 0)
                return false;
    return true;
}

// The first pixel of a frame's added columns, an even count half on each side of its middle `width` wide, that is not
// the color of the frame's first, as "<x> <y> is <rgb>, not <rgb>"; "" when every one is that color.
std::string sides_off_color(const Image& frame, uint32_t width) {
    const uint32_t left = (frame.width - width) / 2;
    const uint8_t* first = frame.rgb.data();
    for (uint32_t y = 0; y < frame.height; ++y)
        for (uint32_t x = 0; x < frame.width; ++x) {
            if (x == left)
                x += width;
            if (x >= frame.width)
                break;
            const uint8_t* p = frame.rgb.data() + (size_t{y} * frame.width + x) * 3;
            if (std::memcmp(p, first, 3) != 0) {
                char text[64];
                std::snprintf(text, sizeof text, "%u %u is %02x%02x%02x, not %02x%02x%02x", x, y, p[0], p[1], p[2],
                              first[0], first[1], first[2]);
                return text;
            }
        }
    return "";
}

// The first pixel of a frame's added columns, an even count half on each side of its middle `width` wide, that is not
// the color of its side's first pixel in its row, as "<x> <y> is <rgb>, not <rgb>"; "" when each side's every row is
// one color.
std::string rows_off_color(const Image& frame, uint32_t width) {
    const uint32_t left = (frame.width - width) / 2;
    for (uint32_t y = 0; y < frame.height; ++y)
        for (const uint32_t start : {0u, left + width}) {
            const uint8_t* row = frame.rgb.data() + size_t{y} * frame.width * 3;
            const uint8_t* first = row + size_t{start} * 3;
            for (uint32_t x = start; x < start + left; ++x) {
                const uint8_t* p = row + size_t{x} * 3;
                if (std::memcmp(p, first, 3) != 0) {
                    char text[64];
                    std::snprintf(text, sizeof text, "%u %u is %02x%02x%02x, not %02x%02x%02x", x, y, p[0], p[1], p[2],
                                  first[0], first[1], first[2]);
                    return text;
                }
            }
        }
    return "";
}

int compare_command(int argc, const char* const* argv, std::string& out, std::string& err) {
    std::string reference, port_reference, port, scenes_path;
    uint32_t threshold = 16, added = 0;
    bool uniform_sides = false, uniform_rows = false;
    double share = 0.01;
    std::vector<Region> regions;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "--reference" && has_value)
            reference = argv[++i];
        else if (arg == "--port-reference" && has_value)
            port_reference = argv[++i];
        else if (arg == "--uniform-sides")
            uniform_sides = true;
        else if (arg == "--uniform-rows")
            uniform_rows = true;
        else if (arg == "--port" && has_value)
            port = argv[++i];
        else if (arg == "--scenes" && has_value)
            scenes_path = argv[++i];
        else if (arg == "--threshold" && has_value && parse_decimal(argv[i + 1], threshold))
            ++i;
        else if (arg == "--added" && has_value && parse_decimal(argv[i + 1], added))
            ++i;
        else if (arg == "--region" && has_value) {
            Region region;
            if (!parse_region(argv[++i], region)) {
                err += "sl-capture: --region needs NAME,X,Y,W,H,ANCHOR, its size not zero and its anchor left, center "
                       "or right, not '" +
                       std::string(argv[i]) + "'\n" + std::string(usage);
                return 2;
            }
            regions.push_back(region);
        } else if (arg == "--share" && has_value) {
            char* end = nullptr;
            share = std::strtod(argv[++i], &end);
            if (end == argv[i] || *end != '\0' || !(share >= 0.0 && share <= 1.0)) {
                err += "sl-capture: --share needs a fraction from 0 to 1\n" + std::string(usage);
                return 2;
            }
        } else {
            err += "sl-capture: unknown argument or missing value '" + std::string(arg) + "'\n" + std::string(usage);
            return 2;
        }
    }
    if (reference.empty() == port_reference.empty() || port.empty() || scenes_path.empty()) {
        err += "sl-capture: compare needs one of --reference and --port-reference, --port and --scenes\n" +
               std::string(usage);
        return 2;
    }
    if (added % 2 != 0) {
        err += "sl-capture: --added needs an even count of columns, half on each side\n" + std::string(usage);
        return 2;
    }
    const char* const sides = uniform_sides ? "--uniform-sides" : "--uniform-rows";
    if (uniform_sides && uniform_rows) {
        err += "sl-capture: --uniform-sides and --uniform-rows are two checks of the added columns: give one\n" +
               std::string(usage);
        return 2;
    }
    if ((uniform_sides || uniform_rows) && added == 0) {
        err += "sl-capture: " + std::string(sides) + " needs --added's columns\n" + std::string(usage);
        return 2;
    }
    if ((uniform_sides || uniform_rows) && !regions.empty()) {
        err += "sl-capture: " + std::string(sides) +
               " cannot go with --region, whose anchored draws reach the added columns\n" + std::string(usage);
        return 2;
    }
    std::vector<Scene> scenes;
    if (!load_scenes(scenes_path, scenes, err))
        return 2;
    std::string text, error;
    // Dolphin's frames, by their keys, or another run's scenes, by their names.
    std::vector<std::string> names;
    std::vector<Frame> frames;
    std::map<std::string, PortScene> reference_scenes;
    if (!reference.empty() &&
        (!read_text(reference + "/frames.tsv", text) || !parse_frames(text, names, frames, error))) {
        err += "sl-capture: " + reference + "/frames.tsv: " + (error.empty() ? "cannot read" : error) + "\n";
        return 2;
    }
    if (!port_reference.empty() &&
        (!read_text(port_reference + "/scenes.tsv", text) || !parse_port_scenes(text, reference_scenes, error))) {
        err += "sl-capture: " + port_reference + "/scenes.tsv: " + (error.empty() ? "cannot read" : error) + "\n";
        return 2;
    }
    text.clear();
    std::map<std::string, PortScene> port_scenes;
    if (!read_text(port + "/scenes.tsv", text) || !parse_port_scenes(text, port_scenes, error)) {
        err += "sl-capture: " + port + "/scenes.tsv: " + (error.empty() ? "cannot read" : error) + "\n";
        return 2;
    }

    uint32_t passed = 0, failed = 0;
    for (const Scene& scene : scenes) {
        const std::string head = "sl-capture: scene " + scene.name + " ";
        auto fail = [&](const std::string& why) {
            out += head + why + "\n";
            ++failed;
        };
        uint32_t reference_number = 0;
        Image ref, mine;
        if (!reference.empty()) {
            const auto frame = std::find_if(frames.begin(), frames.end(),
                                            [&](const Frame& f) { return matches(scene.reference, names, f); });
            if (frame == frames.end()) {
                fail("has no frame in the reference");
                continue;
            }
            reference_number = frame->number;
            if (!load_png(reference + "/" + scene.name + ".png", ref)) {
                fail("cannot read " + reference + "/" + scene.name + ".png");
                continue;
            }
        } else {
            const auto line = reference_scenes.find(scene.name);
            if (line == reference_scenes.end()) {
                fail("has no frame in the reference");
                continue;
            }
            reference_number = line->second.frame;
            if (!load_ppm(port_reference + "/" + scene.name + ".ppm", ref)) {
                fail("cannot read " + port_reference + "/" + scene.name + ".ppm");
                continue;
            }
            if (ref.width != line->second.width || ref.height != line->second.height) {
                fail("reference " + decimal(ref.width) + " x " + decimal(ref.height) + " is not its line's " +
                     decimal(line->second.width) + " x " + decimal(line->second.height));
                continue;
            }
        }
        const auto port_scene = port_scenes.find(scene.name);
        if (port_scene == port_scenes.end()) {
            fail("has no frame in the port");
            continue;
        }
        if (!load_ppm(port + "/" + scene.name + ".ppm", mine)) {
            fail("cannot read " + port + "/" + scene.name + ".ppm");
            continue;
        }
        // The port's frame is its line's rectangle, with the columns a wider display adds half on each side
        // (sonar/dev/goldens.h). The rectangle, the frame's middle, is what the reference shows.
        const uint32_t width = port_scene->second.width, height = port_scene->second.height;
        if (mine.width != uint64_t{width} + added || mine.height != height) {
            fail("port " + decimal(mine.width) + " x " + decimal(mine.height) + " is not its line's " + decimal(width) +
                 " x " + decimal(height) + " and " + decimal(added) + " added columns");
            continue;
        }
        const uint32_t left = added / 2;
        // Another run's frame is the same scene's at the console's size.
        if (!port_reference.empty() && (ref.width != width || ref.height != height)) {
            fail("reference " + decimal(ref.width) + " x " + decimal(ref.height) + " is not port " + decimal(width) +
                 " x " + decimal(height));
            continue;
        }
        // A larger reference is the frame buffer's whole words, which start at the shown rectangle's x less x mod 16.
        uint32_t column = 0;
        if (ref.width != width || ref.height != height) {
            column = port_scene->second.x % 16;
            if (ref.height != height || ref.width < width || ref.width - width < column) {
                fail("reference " + decimal(ref.width) + " x " + decimal(ref.height) + " does not hold port " +
                     decimal(width) + " x " + decimal(height) + " from column " + decimal(column));
                continue;
            }
        }
        char line[160];
        bool ok = true;
        // Without regions, the frame's middle, `width` wide, the game's picture.
        if (regions.empty()) {
            const Difference d = difference(mine, left, ref, column, 0, width, height, threshold);
            const uint64_t pixels = uint64_t{width} * height;
            const double fraction = pixels == 0 ? 0.0 : static_cast<double>(d.differing) / static_cast<double>(pixels);
            std::snprintf(line, sizeof line, "port %u reference %u largest %u differing %.6f", port_scene->second.frame,
                          reference_number, d.largest, fraction);
            out += head + line + "\n";
            if (fraction > share) {
                ok = false;
                const std::string diff_path = port + "/" + scene.name + "_diff.png";
                if (!save_png(diff_path, d.picture))
                    out += "sl-capture: cannot write " + diff_path + "\n";
            }
        }
        // Each region, in the game's picture, at its anchor's place in the port's frame.
        for (const Region& region : regions) {
            const std::string at = head + "region " + region.name + " ";
            if (uint64_t{region.x} + region.width > width || uint64_t{region.y} + region.height > height) {
                out += at + "is not inside the game's " + decimal(width) + " x " + decimal(height) + "\n";
                ok = false;
                continue;
            }
            if (one_color(ref, column + region.x, region.y, region.width, region.height)) {
                out += at + "is one color in the reference, so it shows nothing to find\n";
                ok = false;
                continue;
            }
            const uint32_t mine_x = added / 2 * region.shift + region.x;
            const Difference d =
                difference(mine, mine_x, ref, column + region.x, region.y, region.width, region.height, threshold);
            const double fraction =
                static_cast<double>(d.differing) / (static_cast<double>(region.width) * region.height);
            std::snprintf(line, sizeof line, "port %u reference %u at %u largest %u differing %.6f",
                          port_scene->second.frame, reference_number, mine_x, d.largest, fraction);
            out += at + line + "\n";
            if (fraction > share) {
                ok = false;
                const std::string diff_path = port + "/" + scene.name + "_" + region.name + "_diff.png";
                if (!save_png(diff_path, d.picture))
                    out += "sl-capture: cannot write " + diff_path + "\n";
            }
        }
        if ((uniform_sides || uniform_rows) && scene.sides_any)
            out += head + "added columns not checked: sides=any\n";
        else if (uniform_sides) {
            const std::string off = sides_off_color(mine, width);
            if (!off.empty()) {
                out += head + "added columns are not one color: " + off + "\n";
                ok = false;
            }
        } else if (uniform_rows) {
            const std::string off = rows_off_color(mine, width);
            if (!off.empty()) {
                out += head + "added columns are not one color along a row: " + off + "\n";
                ok = false;
            }
        }
        if (ok)
            ++passed;
        else
            ++failed;
    }
    out += "sl-capture: scenes " + decimal(scenes.size()) + " passed " + decimal(passed) + " failed " +
           decimal(failed) + "\n";
    return failed == 0 ? 0 : 1;
}

} // namespace

int run(int argc, const char* const* argv, std::string& out, std::string& err) {
#if SL_CAPTURE_DOLPHIN
    if (argc >= 1 && std::strcmp(argv[0], "dolphin") == 0)
        return dolphin_command(argc, argv, out, err);
    if (argc >= 1 && std::strcmp(argv[0], "trace") == 0)
        return trace_command(argc, argv, out, err);
#else
    if (argc >= 1 && (std::strcmp(argv[0], "dolphin") == 0 || std::strcmp(argv[0], "trace") == 0)) {
        err += std::string("sl-capture: ") + argv[0] +
               " runs Dolphin on POSIX hosts only, as Dolphin's MemoryWatcher and pipe input are POSIX only; compare "
               "and compare-trace run here\n";
        return 2;
    }
#endif
    if (argc >= 1 && std::strcmp(argv[0], "compare") == 0)
        return compare_command(argc, argv, out, err);
    if (argc >= 1 && std::strcmp(argv[0], "compare-trace") == 0)
        return compare_trace_command(argc, argv, out, err);
    err += usage;
    return 2;
}

} // namespace sonar::capture
