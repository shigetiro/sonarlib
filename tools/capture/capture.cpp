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

#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace sonar::capture {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr std::string_view usage =
    "usage: sl-capture dolphin --dolphin EXE --boot FILE --scenes FILE (--out DIR | --cache DIR)\n"
    "                          --frame LOCATION --lag N --watch NAME=LOCATION[-LOCATION]...\n"
    "                          [--set System.Section.Key=VALUE...] [--game-ini ID Section.Key=VALUE...]\n"
    "                          [--check-counter NAME] [--timeout SECONDS]\n"
    "       sl-capture compare (--reference DIR | --port-reference DIR) --port DIR --scenes FILE [--threshold N]\n"
    "                          [--share FRACTION] [--added COLUMNS [--uniform-sides | --uniform-rows |\n"
    "                          --region NAME,X,Y,W,H,ANCHOR...]]\n"
    "\n"
    "dolphin runs Dolphin headless on FILE with no input, its frame dumps on, and MemoryWatcher reading each\n"
    "LOCATION (hex address, then hex offsets: a pointer chain; A-B is the difference of two). Each change of\n"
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
    "Exit status: 0 done, 1 a failed capture or scene, 2 wrong arguments or an input it cannot read.\n";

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
    "Dolphin.Movie.DumpFrames=True",
    "Dolphin.Movie.DumpFramesSilent=True",
    "Graphics.Settings.DumpFramesAsImages=True",
    "Graphics.Settings.FrameDumpsResolutionType=2",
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

bool write_text(const std::string& path, std::string_view text) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    ok = std::fclose(file) == 0 && ok;
    return ok;
}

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

// The values a flag takes: the words after it up to the next that starts with "--".
std::vector<std::string> flag_values(int argc, const char* const* argv, int& i) {
    std::vector<std::string> values;
    while (i + 1 < argc && std::strncmp(argv[i + 1], "--", 2) != 0)
        values.emplace_back(argv[++i]);
    return values;
}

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

struct Watch {
    std::string name;
    size_t a = 0, b = 0; // locations
    bool difference = false;
};

struct GameSetting {
    std::string id, section, key, value;
};

struct DolphinOptions {
    std::string dolphin, boot, scenes, out, cache, frame, check_counter;
    uint32_t lag = 0, timeout = 300;
    bool has_lag = false;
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
        else if (arg == "--scenes")
            single = &o.scenes;
        else if (arg == "--out")
            single = &o.out;
        else if (arg == "--cache")
            single = &o.cache;
        else if (arg == "--frame")
            single = &o.frame;
        else if (arg == "--check-counter")
            single = &o.check_counter;
        if (single) {
            if (!has_value)
                return bad(std::string(arg) + " needs a value");
            *single = argv[++i];
        } else if (arg == "--lag" || arg == "--timeout") {
            uint32_t& value = arg == "--lag" ? o.lag : o.timeout;
            if (!has_value || !parse_decimal(argv[i + 1], value))
                return bad(std::string(arg) + " needs a number");
            ++i;
            if (arg == "--lag")
                o.has_lag = true;
        } else if (arg == "--watch" || arg == "--set") {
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
    if (o.dolphin.empty() || o.boot.empty() || o.scenes.empty() || o.frame.empty() || !o.has_lag || o.watches.empty())
        return bad("dolphin needs --dolphin, --boot, --scenes, --frame, --lag and --watch");
    if (o.out.empty() == o.cache.empty())
        return bad("dolphin needs one of --out and --cache");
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
        const size_t nul = text.find('\0');
        if (nul != std::string_view::npos)
            text = text.substr(0, nul);
        ++field_;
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
            error = "field " + decimal(field_) + ": a location without a value";
            return false;
        }
        bool frame_changed = false;
        for (size_t i = 0; i < lines.size(); i += 2) {
            const auto found = std::find(locations_.begin(), locations_.end(), lines[i]);
            uint32_t value = 0;
            if (found == locations_.end() || !parse_hex(lines[i + 1], value)) {
                error = "field " + decimal(field_) + ": '" + std::string(lines[i]) + "' '" + std::string(lines[i + 1]) +
                        "' is not a watched location and a value";
                return false;
            }
            const size_t index = static_cast<size_t>(found - locations_.begin());
            frame_changed |= index == frame_location_ && values_[index] != value;
            values_[index] = value;
        }
        for (size_t w = 0; w < watches_.size(); ++w) {
            const Watch& watch = watches_[w];
            const uint32_t value = watch.difference ? values_[watch.a] - values_[watch.b] : values_[watch.a];
            if (value != watched_[w])
                watch_text_ += decimal(field_) + "\t" + watch.name + "\t" + hex(value) + "\n";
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
        fd_ = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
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

int run_capture(const DolphinOptions& o, const std::vector<Scene>& scenes, const std::string& out_dir,
                std::string& err) {
    // The locations, the frame's first, each once, and the watches on them.
    std::vector<std::string> locations;
    auto add_location = [&](std::string_view text, size_t& index) {
        std::string line;
        if (!parse_location(text, line))
            return false;
        const auto found = std::find(locations.begin(), locations.end(), line);
        index = static_cast<size_t>(found - locations.begin());
        if (found == locations.end())
            locations.push_back(line);
        return true;
    };
    size_t frame_location = 0;
    if (!add_location(o.frame, frame_location)) {
        err += "sl-capture: --frame '" + o.frame + "' is not a location\n";
        return 2;
    }
    std::vector<Watch> watches;
    for (const std::string& text : o.watches) {
        const size_t equals = text.find('=');
        Watch watch;
        if (equals != std::string::npos)
            watch.name = text.substr(0, equals);
        const std::string location = equals == std::string::npos ? std::string() : text.substr(equals + 1);
        const size_t minus = location.find('-');
        watch.difference = minus != std::string::npos;
        bool ok = valid_key(watch.name) && watch.name != "frame" && watch.name != "field";
        ok = ok && add_location(std::string_view(location).substr(0, minus), watch.a);
        ok = ok && (!watch.difference || add_location(std::string_view(location).substr(minus + 1), watch.b));
        if (!ok) {
            err += "sl-capture: --watch '" + text + "' is not <name>=<location>[-<location>]\n";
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

    // The output directory and Dolphin's user directory.
    std::error_code ec;
    if (fs::exists(out_dir, ec) && !fs::is_empty(out_dir, ec)) {
        err += "sl-capture: " + out_dir + " exists and is not empty\n";
        return 2;
    }
    const std::string user = out_dir + "/user";
    fs::create_directories(user + "/MemoryWatcher", ec);
    std::string location_text;
    for (const std::string& location : locations)
        location_text += location + "\n";
    if (ec || !write_text(user + "/MemoryWatcher/Locations.txt", location_text)) {
        err += "sl-capture: cannot write " + user + "/MemoryWatcher/Locations.txt\n";
        return 2;
    }
    std::vector<std::string> ids;
    for (const GameSetting& setting : o.game)
        if (std::find(ids.begin(), ids.end(), setting.id) == ids.end())
            ids.push_back(setting.id);
    for (const std::string& id : ids) {
        std::vector<std::string> sections;
        for (const GameSetting& setting : o.game)
            if (setting.id == id && std::find(sections.begin(), sections.end(), setting.section) == sections.end())
                sections.push_back(setting.section);
        std::string text;
        for (const std::string& section : sections) {
            text += "[" + section + "]\n";
            for (const GameSetting& setting : o.game)
                if (setting.id == id && setting.section == section)
                    text += setting.key + " = " + setting.value + "\n";
        }
        fs::create_directories(user + "/GameSettings", ec);
        if (ec || !write_text(user + "/GameSettings/" + id + ".ini", text)) {
            err += "sl-capture: cannot write " + user + "/GameSettings/" + id + ".ini\n";
            return 2;
        }
    }

    Socket socket;
    std::string error;
    if (!socket.bind_to(user + "/MemoryWatcher/MemoryWatcher", error)) {
        err += "sl-capture: " + error + "\n";
        return 2;
    }

    std::vector<std::string> args = {o.dolphin, "-u", user, "-p", "headless", "-v", "Vulkan"};
    for (const char* setting : dolphin_settings) {
        args.emplace_back("-C");
        args.emplace_back(setting);
    }
    for (const std::string& setting : o.sets) {
        args.emplace_back("-C");
        args.push_back(setting);
    }
    args.emplace_back("-e");
    args.push_back(o.boot);

    Capture capture(locations, frame_location, watches, scenes, o.lag);
    pid_t pid = 0;
    if (!spawn(args, -1, pid, error)) {
        err += "sl-capture: Dolphin did not start: " + error + "\n";
        return 1;
    }
    const Clock::time_point deadline = Clock::now() + std::chrono::seconds(o.timeout);
    bool interrupted = false, exited = false, timed_out = false, bad_datagram = false;
    int status = 0;
    std::vector<char> buffer(size_t{1} << 20);
    // Reads every datagram waiting. The fields after the SIGINT are read and left uncounted.
    auto drain = [&] {
        for (;;) {
            iovec io{buffer.data(), buffer.size()};
            msghdr message{};
            message.msg_iov = &io;
            message.msg_iovlen = 1;
            const ssize_t got = recvmsg(socket.fd(), &message, MSG_DONTWAIT);
            if (got < 0 && errno == EINTR)
                continue;
            if (got < 0)
                return;
            if (interrupted || bad_datagram)
                continue;
            if ((message.msg_flags & MSG_TRUNC) != 0) {
                error = "a datagram larger than " + decimal(buffer.size()) + " bytes";
                bad_datagram = true;
            } else if (!capture.datagram(std::string_view(buffer.data(), static_cast<size_t>(got)), error)) {
                bad_datagram = true;
            } else if (capture.ready()) {
                kill(pid, SIGINT);
                interrupted = true;
            }
        }
    };
    while (!exited) {
        pollfd wait{socket.fd(), POLLIN, 0};
        poll(&wait, 1, 50);
        drain();
        if (bad_datagram && !interrupted) {
            kill(pid, SIGINT);
            interrupted = true;
        }
        const pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
            exited = true;
            drain();
        } else if (Clock::now() > deadline) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            timed_out = true;
            break;
        }
    }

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
    if (argc >= 1 && std::strcmp(argv[0], "dolphin") == 0)
        return dolphin_command(argc, argv, out, err);
    if (argc >= 1 && std::strcmp(argv[0], "compare") == 0)
        return compare_command(argc, argv, out, err);
    err += usage;
    return 2;
}

} // namespace sonar::capture
