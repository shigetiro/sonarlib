// SPDX-License-Identifier: GPL-3.0-or-later
// The scene's classes: each draw's class, scene flags and the reason for its class, found from what the frame already
// states, and only while something wants them.
//
// Wanted while the overlay's Classes page is open, while a class is hidden, and through a goldens run. The game
// thread classes each frame at its submit, after the sink's checks and the capture, into the frame's side table
// (sl_frame::classes); a hidden class's draws are then refused (draw_ok), so every sink passes them by. Off, a
// submit checks one flag, as do a mesh's make and formats/gx's cache.
//
// Threads: the free functions on any thread; Classes on the game thread, its rule files loaded on its own worker.
#pragma once

#include "render/frame.hpp"
#include "render/sink.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/jobs.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string_view>

namespace sonar::render {

constexpr uint32_t class_count = SL_DRAW_CLASS_HUD + 1;

// Why a draw has its class, in the order the sources are tried (classes.cpp, classify).
enum class ClassReason : uint8_t {
    none,
    refused,        // the sink refused the draw: unknown
    view_2d,        // HUD: a 2D view
    orthographic,   // HUD: an orthographic projection
    anchored,       // HUD: anchored left or right in a stretched view of the world
    rule,           // a rule file's rule for one of its textures
    kit,            // sl_draw_desc::cls
    scrolling,      // water: blended, its texture matrix moved, its transform still
    decal,          // blob shadow: blended, flat, level, no depth write, a depth offset
    mask,           // blob shadow: the same, writing no color
    reads_alpha,    // blob shadow: the same, its blend reading the target's alpha
    moving_quad,    // blob shadow: the same flat, level quad of 4 vertices, moving
    moving,         // effect: blended and moving
    particles,      // effect: a particle set
    frame_mesh,     // effect: a frame mesh, blended
    skinned,        // character: its owner draws with joints or more than one transform
    follows_camera, // sky: kept its place from the camera for 8 moving ticks, no depth write
    world,          // world: the rest
    shadow_map,     // blob shadow: a draw of the game's own shadow map (SL_VIEW_SHADOW_MAP)
    warped,         // water: an indirect read offsets a scrolled texture's coordinates or a frame copy, its own still
    owned_ground,   // blob shadow, with shadows on: a dark ground effect whose owner draws a character
    count
};

// The names rule files, the setting and the TSV spell: "unknown", "world" ... "hud"; "?" past them.
const char* class_name(uint32_t cls);
const char* class_reason_name(uint32_t reason);
// The class named, or false.
bool class_from_name(std::string_view name, uint32_t* cls);
// The flags rule files spell, joined by '|' into out ("-" for none).
void class_flags_text(uint32_t flags, char (&out)[96]);

// Whether the shapes read a position of format (sl_vertex_format): two to four floats, or two or four snorm16s.
bool shape_position(uint32_t format);
// The position at p in such a format, its missing components 0; false where it is not finite.
bool read_position(const uint8_t* p, uint32_t format, float (&q)[3]);

// ---- Wanted, hidden and the snapshot: any thread --------------------------------------------------------------

constexpr uint32_t classes_want_page = 1;     // the overlay's Classes page is drawn
constexpr uint32_t classes_want_goldens = 2;  // a goldens run is open: its rules load at once, at the submit
constexpr uint32_t classes_want_lights = 8;   // the GPU sink adds lights (SL_LIGHTING_ADDED)
constexpr uint32_t classes_want_shadows = 16; // the GPU sink draws shadows (sl_render_set_shadows); blob shadows hide
constexpr uint32_t classes_want_reflections = 32; // the GPU sink draws reflections (sl_render_set_reflections)
constexpr uint32_t classes_want_rays = 64;        // the GPU sink keeps the scene's ray structures (ray_scene.hpp)
// The player chose reflections, which the GPU sink takes at its next present (window_reflections_chosen): the frames
// recorded before it list their planes too, so the present that turns them on draws the mirror, as a start's does.
constexpr uint32_t classes_want_reflections_chosen = 128;
// The GPU sink draws bloom or ambient occlusion (sl_render_set_bloom, sl_render_set_ambient_occlusion), which the HUD's
// draws are kept out of (effects.hpp, hud_at_point).
constexpr uint32_t classes_want_effects = 256;
// The player chose shadows or added lights, which the GPU sink takes at its next present (window_shadows_chosen /
// window_added_lights_chosen): frames recorded before that present classify casters, blob shadows, and dynamic lights
// so the present that turns them on (and keeps history for screen reflections) draws as a start's does.
constexpr uint32_t classes_want_shadows_chosen = 512;
constexpr uint32_t classes_want_lights_chosen = 1024;
constexpr uint32_t classes_want_improved_effects =
    2048; // the GPU sink draws improved effects (SL_LIGHTING_IMPROVED_EFFECTS)
constexpr uint32_t classes_want_improved_effects_chosen = 4096; // the player chose improved effects (next present)
constexpr uint32_t classes_want_bounce_chosen = 8192;           // the player chose bounce lighting (next present)

// Sets or clears one of the bits that want classes.
void classes_want(uint32_t bit, bool on);
// Whether any bit, or a hidden class, wants them: one atomic read.
bool classes_wanted();
// Whether one of classes_want's bits is set. Any thread.
bool classes_wanted(uint32_t bit);
// The classes hidden, bit 1 << class; unknown is never hidden.
uint32_t classes_hidden();
void classes_set_hidden(uint32_t mask);
// The mask of comma-separated class names, spaces around them ignored; each bad name logged and skipped.
uint32_t classes_parse_hidden(std::string_view names);
// Asks the next submit to load the rule files again.
void classes_reload();
// 0 while classes are not wanted; otherwise a number that changes when they start and when the rules finish loading
// (sl_texture_get_names_generation).
uint32_t classes_names_generation();

constexpr uint32_t class_text_max = 96;

// A classed draw, as the page and the goldens' TSV show it.
struct ClassesRow {
    uint32_t draw;
    uint32_t view;
    uint8_t cls;
    uint8_t reason;
    uint32_t flags;
    uint8_t unseen;            // recorded unseen (sl_frame_unseen)
    char name[class_text_max]; // the first texture's first name; empty: none
    char rule[class_text_max]; // the rule's file and line; empty: none
};

// The latest frame classed.
struct ClassesSnapshot {
    Vector<ClassesRow> rows; // reserved to the frame's capacity at the first wanted submit
    uint32_t row_count = 0;
    uint32_t counts[class_count] = {};
    uint32_t unshaped = 0; // draws in views of the world classed without their mesh's shape
    uint32_t unnamed = 0;  // distinct first textures with no name
    uint32_t rules = 0;    // the rules loaded
    uint32_t bad_lines = 0;
    bool loading = false; // the rule files are loading
    uint64_t serial = 0;  // the frame's; 0: none yet
};

// Calls fn with the snapshot, locked; false, without calling it, while classes have not been classed since they
// were last wanted.
bool classes_read(void (*fn)(void* user, const ClassesSnapshot& snapshot), void* user);
// The snapshot as a goldens TSV, a header then one line a draw: index, view, class, reason, flags, first texture's
// name ("-" for none). SL_ERROR_NOT_FOUND while there is none.
sl_result classes_tsv(String& out);

// ---- Rule files -----------------------------------------------------------------------------------------------

struct ClassRule {
    uint8_t cls;
    uint32_t file; // into RuleSet::files
    uint32_t line; // from 1
    uint32_t add;
    uint32_t remove;
    uint32_t name;  // its texture's name, an offset in RuleSet::chars
    uint32_t light; // light=RRGGBB, as light_color_set | 0xRRGGBB; 0: none, the color the draw shows
    float reach;    // reach=N, in the world's units; 0: none, four times the box's largest side
};

// The rules of a game's rule files.
struct RuleSet {
    Vector<char> chars;     // names and file paths, NUL-terminated
    Vector<uint32_t> files; // offsets in chars
    Vector<ClassRule> rules;
    HashMap<std::string_view, uint32_t> names; // a texture's name: its rule's index; built by finish
    uint32_t bad_lines = 0;

    // Parses one file's text, its path the relative one logged: each bad line logged with the file and line, and
    // skipped. False when out of memory.
    bool parse(std::string_view path, std::string_view text);
    // After the last parse, which moves chars: names, a name ruled twice kept with its first rule and logged. False
    // when out of memory.
    bool finish();
    // The rule's index, or UINT32_MAX.
    uint32_t find(std::string_view name) const;
    std::string_view file(uint32_t i) const { return chars.data() + files[i]; }
};

// Loads the rule files of the game's ID from root ("user:classes" but in tests): the folder of the ID if it exists,
// else of its first three characters, every .txt in it at any depth in the byte order of their paths. Stops,
// returning false, when serial no longer reads wanted; false too when out of memory.
bool load_rules(const char* root, const char* game_id, RuleSet& out, const std::atomic<uint64_t>* serial,
                uint64_t wanted);

// ---- The classifier: game thread ------------------------------------------------------------------------------

class Classes {
  public:
    Classes() = default;
    ~Classes();
    Classes(const Classes&) = delete;
    Classes& operator=(const Classes&) = delete;

    // At each submit, after the sink's checks and the capture: while wanted, classes the frame's draws, refuses
    // the hidden classes' and fills the snapshot; once they stop being wanted, frees everything but the meshes' data,
    // which they keep while they live (Mesh::data).
    void submit(Frame& f, Resources& r);
    // sl_texture_set_names: ignored while not wanted.
    void set_names(Texture& t, const char* const* names, uint32_t count);
    // A texture's first name, as set_names gave it; empty for none.
    std::string_view texture_name(const Texture& t) const;
    // sl_render_stats' classes fields. Any thread.
    void stats(sl_render_stats& out) const;
    // At sl_render_shutdown: as stopping being wanted.
    void shutdown(Resources& r);

    // The root rule files are read from; tests set another before the first want.
    void set_root(const char* root);
    // sl_render_desc.world_meter, at sl_render_init.
    void set_world_meter(float meter) { world_meter_ = meter; }
    // sl_render_desc.companion_shadow_reach, at sl_render_init (0 disables companion promotion).
    void set_companion_shadow_reach(float reach) { companion_shadow_reach_ = reach; }
    // The reach the library gives a light of the scene of a kind, fixed or one that moves, in the world's units by
    // world_meter; 0 without it. Any thread after sl_render_init.
    float light_reach(bool fixed) const;
    // The farthest a light a draw of a radius gives may reach: a rule's reach=, or a fixed light's by world_meter, or
    // without it a fixture's by its largest side. Any thread after sl_render_init.
    float farthest_light(float radius) const;

  private:
    struct State;

    void start(Frame& f);
    void stop(Resources& r);
    void begin_load(bool now);
    static void load_job(void* self);
    void take_loaded();
    void classify(Frame& f, Resources& r); // r's meshes keep their shapes
    void publish(const Frame& f, const Resources& r);

    State* state_ = nullptr;
    JobSystem jobs_;
    JobGroup group_;
    bool jobs_started_ = false;
    std::mutex mutex_;                     // guards loaded_, loading_, root_ and game_id_ with the worker
    std::atomic<uint64_t> load_serial_{0}; // a load is for the serial it began at
    RuleSet* loaded_ = nullptr;            // a finished load, for the next submit
    bool loading_ = false;
    char root_[64] = "user:classes";
    char game_id_[16] = {};
    float world_meter_ = 0.0f;
    float companion_shadow_reach_ = 0.0f;

    // sl_render_stats', which any thread reads.
    std::atomic<uint64_t> frames_{0};
    std::atomic<uint64_t> unshaped_{0};
    std::atomic<uint64_t> named_{0};
    std::atomic<uint32_t> rules_{0};
    std::atomic<float> rule_reach_{0.0f}; // the rules' largest reach=
    std::atomic<uint32_t> bad_lines_{0};
    std::atomic<uint64_t> lights_added_{0};
    std::atomic<uint64_t> lights_dropped_{0};
    std::atomic<uint64_t> lights_unshaped_{0};
    std::atomic<uint64_t> blobs_hidden_{0}; // blob shadows hidden while shadows are drawn
};

} // namespace sonar::render
