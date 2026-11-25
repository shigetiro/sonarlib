// SPDX-License-Identifier: GPL-3.0-or-later
// The frame-rate sweep on an animated scene with the events that break interpolation: spawns, marked
// and unmarked teleports, a turn past 90 degrees, an owner forgotten and reused, a marked camera cut and one nobody
// marked, a scene load, a load that submits no frames, and tick-rate changes. At every presentation rate it checks
// the four requirements:
//   1. the simulation state and the recorded frame are the same per tick;
//   2. at alpha 1 the presented frame, its draws' colors included, is bit-identical to the recorded one, which is
//      what interpolation off shows;
//   3. no transform or camera moves backward in simulation time between presents, except where it snaps;
//   4. every snap has the cause the scene planned for it, and nothing else snaps.
// Every body moves in +x and turns one way, and every camera pans in +x, so going backward is a smaller x or angle.
// The second view also draws a particle set, a particle on each marker, which snaps with the view and whose particles
// blend each from its own previous record, in whatever order the frame gives them.
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/runtime.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace {

constexpr uint32_t ticks = 150;
constexpr uint32_t body_count = 8;   // in the world view
constexpr uint32_t marker_count = 5; // in the second view, enough uses for a detected cut
constexpr uint32_t item_count = body_count + marker_count;
constexpr uint32_t view_count = 2;
constexpr float snap_distance = 10.0f;
constexpr float pi = 3.14159265358979f;

// The scene's events, by tick.
constexpr uint32_t spawn_tick = 10;         // body 5 first appears
constexpr uint32_t teleport_tick = 20;      // body 0 jumps back, sl_xform_snap
constexpr uint32_t cut_tick = 30;           // the world camera jumps back, sl_view_snap
constexpr uint32_t slow_tick = 40;          // three retraces a tick from the next tick: 20 Hz
constexpr uint32_t flag_teleport_tick = 50; // body 1 jumps back, SL_XFORM_SNAP
constexpr uint32_t jump_tick = 60;          // body 2 jumps ahead past snap_distance, unmarked
constexpr uint32_t turn_tick = 70;          // body 3 turns half a turn, unmarked
constexpr uint32_t fast_tick = 80;          // two retraces a tick again from the next tick
constexpr uint32_t forget_tick = 90;        // body 4's owner is forgotten and a new body takes its id
constexpr uint32_t auto_cut_tick = 100;     // every marker jumps ahead, unmarked: a cut nobody marked
constexpr uint32_t load_tick = 110;         // a scene load: everything restarts, sl_frame_snap_all
constexpr uint32_t despawn_tick = 120;      // body 6 is no longer drawn
constexpr uint32_t gap_first = 125;         // ticks gap_first to gap_last submit no frame
constexpr uint32_t gap_last = 135;

constexpr uint64_t owner_body = 100;    // body i is SL_ID(owner_body + i, 0)
constexpr uint64_t owner_markers = 200; // marker i is SL_ID(owner_markers, i)
constexpr uint64_t owner_particles =
    201; // the particle set is SL_ID(owner_particles, 0); marker i's particle has id i + 1

struct Rate {
    const char* name;
    sl_rate rate;
};

constexpr Rate rates[] = {
    {"30 Hz", {30, 1}},   {"60 Hz", {60, 1}},   {"90 Hz", {90, 1}},   {"120 Hz", {120, 1}},
    {"144 Hz", {144, 1}}, {"240 Hz", {240, 1}}, {"360 Hz", {360, 1}}, {"interpolation off", {0, 0}},
};

// ---- The game ------------------------------------------------------------------------------------------------

struct Body {
    float x, y, speed, angle, spin;
};

struct Game {
    Body bodies[body_count];
    Body markers[marker_count];
    float eye[view_count];
    float seconds; // simulation time the game has stepped
    uint64_t ticks;
};

void restart(Game& g) {
    for (uint32_t i = 0; i < body_count; ++i)
        g.bodies[i] = {-20.0f + 2.0f * static_cast<float>(i), static_cast<float>(i),
                       1.0f + 0.5f * static_cast<float>(i), 0.1f * static_cast<float>(i),
                       0.5f + 0.2f * static_cast<float>(i)};
    for (uint32_t i = 0; i < marker_count; ++i)
        g.markers[i] = {static_cast<float>(i) * 3.0f, -5.0f, 1.0f, 0.0f, 0.0f};
    g.eye[0] = -10.0f;
    g.eye[1] = 0.0f;
}

void step(Game& g, uint64_t tick, float dt) {
    for (Body& b : g.bodies) {
        b.x += b.speed * dt;
        b.angle += b.spin * dt;
    }
    for (Body& m : g.markers)
        m.x += m.speed * dt;
    g.eye[0] += 2.0f * dt;
    g.eye[1] += 0.5f * dt;
    if (tick == teleport_tick)
        g.bodies[0].x -= 30.0f;
    if (tick == cut_tick)
        g.eye[0] -= 50.0f;
    if (tick == flag_teleport_tick)
        g.bodies[1].x -= 30.0f;
    if (tick == jump_tick)
        g.bodies[2].x += 30.0f;
    if (tick == turn_tick)
        g.bodies[3].angle += pi;
    if (tick == forget_tick)
        g.bodies[4].x = -20.0f;
    if (tick == auto_cut_tick)
        for (Body& m : g.markers)
            m.x += 30.0f;
    if (tick == load_tick)
        restart(g);
    g.seconds += dt;
    g.ticks = tick;
}

uint64_t hash_bytes(uint64_t h, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i)
        h = (h ^ bytes[i]) * 0x100000001b3ull;
    return h;
}

uint64_t hash_state(const Game& g) { return hash_bytes(0xcbf29ce484222325ull, &g, sizeof g); }

bool drawn(uint32_t body, uint64_t tick) {
    if (body == 5)
        return tick >= spawn_tick;
    if (body == 6)
        return tick < despawn_tick;
    return true;
}

sl_mat34 world_of(const Body& b) {
    const float c = std::cos(b.angle), s = std::sin(b.angle);
    return {{{c, -s, 0.0f, b.x}, {s, c, 0.0f, b.y}, {0.0f, 0.0f, 1.0f, 0.0f}}};
}

// A perspective camera, so the transforms placing the views' draws snap by distance (an orthographic view's do not).
sl_camera camera_at(float eye) {
    sl_camera c{};
    c.view = {{{1.0f, 0.0f, 0.0f, -eye}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, -10.0f}}};
    c.projection = {
        {{0.75f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f, -0.2f}, {0.0f, 0.0f, -1.0f, 0.0f}}};
    return c;
}

// ---- What the test expects of each submitted frame -----------------------------------------------------------

struct Item {
    uint64_t id;
    uint32_t index; // sl_frame_number(sl_xform.id) - 1
    uint32_t slot;  // the body, or body_count + the marker
    sl_mat34 world;
    sl_vec4 color; // its draw's, which changes every tick
    uint8_t cause; // sl_snap_cause the presenter must report
};

struct FrameRecord {
    uint64_t tick;
    uint64_t sim_ns;
    uint32_t count;
    Item items[item_count];
    sl_camera cameras[view_count];
    bool view_snaps[view_count];         // the camera shows this frame unblended
    sl_particle particles[marker_count]; // in reverse order on odd ticks
    uint8_t particle_cause;
};

struct Result {
    uint64_t hashes[ticks + 1];
    uint64_t frame_hashes[ticks + 1]; // 0 for a tick that submitted no frame
    uint64_t tick_count;
    uint64_t last_sim_ns;
    uint32_t presents;
    uint32_t dropped;
    uint32_t holds;        // loop presents at alpha 1 while interpolating: no frame for the current tick yet
    uint32_t blended;      // loop presents strictly between 0 and 1
    uint32_t backward;     // requirement 3
    uint32_t wrong_causes; // requirement 4
    uint32_t not_exact;    // requirement 2, and snapped values that are not the current frame's
    uint32_t not_blended;  // blended values off the blend of the two frames
    uint32_t render_problems;
    uint32_t cause_seen[SL_SNAP_CAUSE_COUNT];
};

struct Run {
    Game game{};
    Result* result = nullptr;
    sl_mesh mesh{};
    sl_material material{};
    // Indexed by serial; serials count from 1.
    std::unique_ptr<FrameRecord[]> frames;
    uint64_t submitted = 0;
    bool forget_pending = false;
    // The last loop present's values per slot and view, for requirement 3.
    bool shown[item_count] = {};
    float shown_x[item_count] = {};
    float shown_angle[item_count] = {};
    bool shown_view[view_count] = {};
    float shown_eye[view_count] = {};
    bool shown_particle[marker_count] = {};
    float shown_particle_x[marker_count] = {};
    uint32_t reports = 0;
};

void report(Run& run, const char* what, uint64_t serial, float alpha, uint32_t slot) {
    if (run.reports++ < 8)
        std::printf("  %s: frame of tick %llu, alpha %.4f, slot %u\n", what,
                    static_cast<unsigned long long>(run.frames[serial].tick), static_cast<double>(alpha), slot);
}

const Item* find(const FrameRecord& f, uint64_t id) {
    for (uint32_t i = 0; i < f.count; ++i)
        if (f.items[i].id == id)
            return &f.items[i];
    return nullptr;
}

float angle_of(const sl_mat34& m) { return std::atan2(m.m[1][0], m.m[0][0]); }

float wrapped(float a) {
    while (a > pi)
        a -= 2.0f * pi;
    while (a <= -pi)
        a += 2.0f * pi;
    return a;
}

float eye_of(const sl_camera& c) { return -c.view.m[0][3]; }

bool same(const void* a, const void* b, size_t size) { return std::memcmp(a, b, size) == 0; }

// The causes the presenter must give this frame's transforms, from what the scene did.
void plan_causes(FrameRecord& f, const FrameRecord* prev, uint64_t tick, bool forgot) {
    const bool gap = prev && f.sim_ns - prev->sim_ns > 250'000'000;
    for (uint32_t i = 0; i < f.count; ++i) {
        Item& item = f.items[i];
        const bool marker = item.slot >= body_count;
        uint8_t cause = SL_SNAP_NONE;
        if (tick == cut_tick && !marker)
            cause = SL_SNAP_CUT;
        if (forgot && item.slot == 4)
            cause = SL_SNAP_FORGET;
        if ((tick == teleport_tick && item.slot == 0) || (tick == flag_teleport_tick && item.slot == 1))
            cause = SL_SNAP_EXPLICIT;
        if (tick == load_tick)
            cause = SL_SNAP_ALL;
        if (cause == SL_SNAP_NONE && gap)
            cause = SL_SNAP_GAP;
        if (cause == SL_SNAP_NONE && (!prev || !find(*prev, item.id)))
            cause = SL_SNAP_UNMATCHED;
        if (cause == SL_SNAP_NONE && tick == jump_tick && item.slot == 2)
            cause = SL_SNAP_DISTANCE;
        if (cause == SL_SNAP_NONE && tick == turn_tick && item.slot == 3)
            cause = SL_SNAP_ROTATION;
        if (cause == SL_SNAP_NONE && tick == auto_cut_tick && marker)
            cause = SL_SNAP_AUTO_CUT;
        item.cause = cause;
    }
    for (uint32_t v = 0; v < view_count; ++v)
        f.view_snaps[v] =
            !prev || gap || tick == load_tick || (v == 0 && tick == cut_tick) || (v == 1 && tick == auto_cut_tick);
    f.particle_cause = tick == load_tick       ? SL_SNAP_ALL
                       : gap                   ? SL_SNAP_GAP
                       : !prev                 ? SL_SNAP_UNMATCHED
                       : tick == auto_cut_tick ? SL_SNAP_AUTO_CUT
                                               : SL_SNAP_NONE;
}

const sl_particle* find_particle(const sl_particle* particles, uint64_t id) {
    for (uint32_t k = 0; k < marker_count; ++k)
        if (particles[k].id == id)
            return &particles[k];
    return nullptr;
}

// What the GPU sink's vertex shader makes of the particle's x (particles.hlsli).
float blend(float previous, float current, float a) {
    return a < 0.5f ? previous + a * (current - previous) : current + (1.0f - a) * (previous - current);
}

void record(Run& run, const sl_tick_info& info) {
    const Game& g = run.game;
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame);
    FrameRecord& f = run.frames[++run.submitted];
    f = {};
    f.tick = info.index;
    f.sim_ns = info.sim_time_ns;
    sl_view view[view_count];
    for (uint32_t v = 0; v < view_count; ++v) {
        sl_view_desc desc{};
        desc.camera = f.cameras[v] = camera_at(g.eye[v]);
        desc.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
        desc.id = v + 1;
        view[v] = sl_frame_view(frame, &desc);
    }
    if (info.index == cut_tick)
        CHECK_EQ(sl_view_snap(frame, view[0]), SL_OK);
    if (info.index == load_tick)
        sl_frame_snap_all(frame);
    const auto draw = [&](uint32_t slot, uint64_t id, const Body& b, uint32_t v, uint32_t flags) {
        Item& item = f.items[f.count++];
        item.id = id;
        item.slot = slot;
        item.world = world_of(b);
        const sl_xform x = sl_xform_set(frame, id, &item.world, flags);
        item.index = sl_frame_number(x.id) - 1;
        sl_draw_desc desc{};
        desc.mesh = run.mesh;
        desc.material = run.material;
        desc.xforms = &x;
        desc.xform_count = 1;
        item.color = {1.0f, static_cast<float>((info.index + slot) % 32) / 32.0f, 0.5f, 1.0f};
        desc.color = item.color;
        CHECK_EQ(sl_frame_draw(frame, view[v], &desc), SL_OK);
    };
    for (uint32_t i = 0; i < body_count; ++i)
        if (drawn(i, info.index))
            draw(i, SL_ID(owner_body + i, 0), g.bodies[i], 0,
                 info.index == flag_teleport_tick && i == 1 ? SL_XFORM_SNAP : 0u);
    for (uint32_t i = 0; i < marker_count; ++i)
        draw(body_count + i, SL_ID(owner_markers, i), g.markers[i], 1, 0);
    for (uint32_t i = 0; i < marker_count; ++i) {
        sl_particle& p = f.particles[info.index % 2 ? marker_count - 1 - i : i];
        p = {};
        p.id = i + 1;
        p.position = {g.markers[i].x, g.markers[i].y, 0.0f};
        p.size = {1.0f, 1.0f};
        p.color = {1.0f, 1.0f, 1.0f, 1.0f};
    }
    sl_draw_desc particles{};
    particles.mesh = sl_frame_particles(frame, SL_ID(owner_particles, 0), f.particles, marker_count);
    particles.material = run.material;
    particles.color = {1.0f, 1.0f, 1.0f, 1.0f};
    CHECK_EQ(sl_frame_draw(frame, view[1], &particles), SL_OK);
    if (info.index == teleport_tick)
        CHECK_EQ(sl_xform_snap(frame, SL_ID(owner_body, 0)), SL_OK);
    plan_causes(f, run.submitted > 1 ? &run.frames[run.submitted - 1] : nullptr, info.index, run.forget_pending);
    run.forget_pending = false;
    CHECK_EQ(sl_frame_submit(frame), SL_OK);
}

// Checks one present against the frames it blends; loop presents also check requirement 3.
void check_present(Run& run, const sl_resolved_frame& r, bool loop) {
    Result& res = *run.result;
    REQUIRE(r.serial >= 1 && r.serial <= run.submitted);
    const FrameRecord& cur = run.frames[r.serial];
    const FrameRecord* prev = r.previous_serial ? &run.frames[r.previous_serial] : nullptr;
    CHECK(r.previous_serial == 0 || r.previous_serial + 1 == r.serial);
    REQUIRE_EQ(r.xform_count, cur.count);
    REQUIRE_EQ(r.draw_count, cur.count + 1); // item i's draw is draw i; the particles' is the last
    const float a = r.alpha;
    for (uint32_t i = 0; i < cur.count; ++i) {
        const Item& item = cur.items[i];
        const sl_mat34& shown = r.xforms[item.index];
        const uint8_t cause = r.snaps[item.index];
        const Item* p = prev ? find(*prev, item.id) : nullptr;
        if (!loop)
            ++res.cause_seen[cause];
        if (cause != item.cause) {
            ++res.wrong_causes;
            report(run, "wrong snap cause", r.serial, a, item.slot);
        }
        // The draw's color blends with its transform, and snaps with it.
        const sl_vec4& color = r.draws[i].desc.color;
        const bool flagged = r.draw_blends && r.draw_blends[i];
        if (cause != SL_SNAP_NONE || a >= 1.0f) {
            if (!same(&color, &item.color, sizeof color) || flagged) {
                ++res.not_exact;
                report(run, "not the current frame's color", r.serial, a, item.slot);
            }
        } else if (p && (!flagged || std::fabs(color.y - (p->color.y + (item.color.y - p->color.y) * a)) > 1e-5f)) {
            ++res.not_blended;
            report(run, "color not the blend of its two frames", r.serial, a, item.slot);
        }
        if (cause != SL_SNAP_NONE || a >= 1.0f) {
            if (!same(&shown, &item.world, sizeof shown)) {
                ++res.not_exact;
                report(run, "not the current frame's matrix", r.serial, a, item.slot);
            }
        } else if (p) {
            const float x = p->world.m[0][3] + (item.world.m[0][3] - p->world.m[0][3]) * a;
            const float angle = angle_of(p->world) + wrapped(angle_of(item.world) - angle_of(p->world)) * a;
            if (std::fabs(shown.m[0][3] - x) > 1e-3f || std::fabs(wrapped(angle_of(shown) - angle)) > 1e-3f) {
                ++res.not_blended;
                report(run, "not the blend of its two frames", r.serial, a, item.slot);
            }
        } else {
            ++res.not_blended;
            report(run, "blended without a previous frame", r.serial, a, item.slot);
        }
        if (!loop)
            continue;
        const uint32_t s = item.slot;
        if (run.shown[s] && cause == SL_SNAP_NONE &&
            (shown.m[0][3] < run.shown_x[s] - 1e-4f || wrapped(angle_of(shown) - run.shown_angle[s]) < -1e-4f)) {
            ++res.backward;
            report(run, "moved backward", r.serial, a, s);
        }
        run.shown[s] = true;
        run.shown_x[s] = shown.m[0][3];
        run.shown_angle[s] = angle_of(shown);
    }
    // The particle set: its records as recorded, and each particle's previous record its own from the last frame.
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    const uint8_t set_cause = r.frame_mesh_snaps[0];
    const auto* records = static_cast<const sl_particle*>(r.frame_meshes[0].vertices);
    const auto* previous = static_cast<const sl_particle*>(r.previous_frame_meshes[0].vertices);
    if (set_cause != cur.particle_cause) {
        ++res.wrong_causes;
        report(run, "wrong snap cause", r.serial, a, item_count + view_count);
    }
    if (!same(records, cur.particles, sizeof cur.particles) || (set_cause != SL_SNAP_NONE) != !previous) {
        ++res.not_exact;
        report(run, "not the current frame's particles", r.serial, a, item_count + view_count);
    }
    for (uint32_t k = 0; k < marker_count; ++k) {
        const sl_particle& particle = cur.particles[k];
        const sl_particle* was = previous && prev ? find_particle(prev->particles, particle.id) : nullptr;
        if (previous && (!was || !same(&previous[k], was, sizeof *was))) {
            ++res.not_blended;
            report(run, "not the particle's previous record", r.serial, a, item_count + view_count);
        }
        const float x = previous ? blend(previous[k].position.x, particle.position.x, a) : particle.position.x;
        if (a >= 1.0f && x != particle.position.x) {
            ++res.not_exact;
            report(run, "not the current frame's particle", r.serial, a, item_count + view_count);
        }
        if (!loop)
            continue;
        const uint32_t m = static_cast<uint32_t>(particle.id - 1);
        if (run.shown_particle[m] && set_cause == SL_SNAP_NONE && x < run.shown_particle_x[m] - 1e-4f) {
            ++res.backward;
            report(run, "particle moved backward", r.serial, a, item_count + view_count);
        }
        run.shown_particle[m] = true;
        run.shown_particle_x[m] = x;
    }
    REQUIRE_EQ(r.view_count, view_count);
    for (uint32_t v = 0; v < view_count; ++v) {
        const sl_camera& shown = r.views[v].camera;
        const bool snapped = cur.view_snaps[v] || !prev;
        if (snapped || a >= 1.0f) {
            if (!same(&shown, &cur.cameras[v], sizeof shown)) {
                ++res.not_exact;
                report(run, "not the current frame's camera", r.serial, a, item_count + v);
            }
        } else {
            const float eye = eye_of(prev->cameras[v]) + (eye_of(cur.cameras[v]) - eye_of(prev->cameras[v])) * a;
            if (std::fabs(eye_of(shown) - eye) > 1e-3f) {
                ++res.not_blended;
                report(run, "camera not the blend of its two frames", r.serial, a, item_count + v);
            }
        }
        if (!loop)
            continue;
        if (run.shown_view[v] && !snapped && eye_of(shown) < run.shown_eye[v] - 1e-4f) {
            ++res.backward;
            report(run, "camera moved backward", r.serial, a, item_count + v);
        }
        run.shown_view[v] = true;
        run.shown_eye[v] = eye_of(shown);
    }
}

// ---- The loop ------------------------------------------------------------------------------------------------

void on_tick(void* user, const sl_tick_info* info) {
    Run& run = *static_cast<Run*>(user);
    Result& res = *run.result;
    res.dropped += info->dropped;
    const float dt = static_cast<float>(info->rate.den) / static_cast<float>(info->rate.num);
    if (info->index == forget_tick) {
        CHECK_EQ(sl_owner_forget(owner_body + 4), SL_OK);
        run.forget_pending = true;
    }
    step(run.game, info->index, dt);
    if (info->index == slow_tick)
        CHECK_EQ(sl_clock_set_retraces_per_tick(3), SL_OK);
    if (info->index == fast_tick)
        CHECK_EQ(sl_clock_set_retraces_per_tick(2), SL_OK);
    if (info->index == slow_tick + 1 || info->index == fast_tick + 1) {
        const uint64_t retraces = info->index == slow_tick + 1 ? 3 : 2;
        CHECK_EQ(uint64_t{info->rate.num} * 1001u * retraces, uint64_t{info->rate.den} * 60000u);
    }
    const bool submits = info->index < gap_first || info->index > gap_last;
    if (submits) {
        record(run, *info);
        // Requirement 2, at every rate: the frame at alpha 1 is the frame recorded. Only motion history, which this
        // test does not read, remembers this present.
        sl_resolved_frame r;
        REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
        check_present(run, r, false);
    }
    if (info->index <= ticks) {
        res.hashes[info->index] = hash_state(run.game);
        res.frame_hashes[info->index] = submits ? sl_render_frame_hash() : 0;
        res.tick_count = info->index + 1;
        res.last_sim_ns = info->sim_time_ns;
    }
    if (info->index >= ticks)
        sl_runtime_quit();
}

void on_present(void* user, float alpha, uint64_t) {
    Run& run = *static_cast<Run*>(user);
    sl_resolved_frame r;
    REQUIRE_EQ(sl_render_present_resolved(alpha, &r), SL_OK);
    ++run.result->presents;
    if (r.alpha >= 1.0f && alpha < 1.0f)
        ++run.result->holds;
    if (r.alpha > 0.0f && r.alpha < 1.0f)
        ++run.result->blended;
    check_present(run, r, true);
}

// Uncapped runs in real time, since virtual time moves only to deadlines and an uncapped loop has none.
std::unique_ptr<Result> run_sweep(sl_rate present_rate, bool uncapped = false) {
    auto result = std::make_unique<Result>();
    *result = {};
    auto run = std::make_unique<Run>();
    run->result = result.get();
    run->frames = std::make_unique<FrameRecord[]>(ticks + 2);

    sl_init_desc init{};
    init.app_name = "sweep_scene";
    init.log_level = SL_LOG_WARN;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc rd{};
    rd.max_views = view_count;
    rd.max_draws = item_count + 1;
    rd.max_xforms = item_count;
    rd.flags = SL_RENDER_HASH_FRAMES;
    rd.snap_distance = snap_distance;
    REQUIRE_EQ(sl_render_init(&rd), SL_OK);
    static const float vertices[3][3] = {{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
    const sl_vertex_attribute position = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    sl_mesh_desc mesh{};
    mesh.vertex_count = 3;
    mesh.vertex_stride = sizeof vertices[0];
    mesh.attributes = &position;
    mesh.attribute_count = 1;
    mesh.vertices = vertices;
    run->mesh = sl_mesh_create(&mesh);
    sl_material_desc material{};
    material.flags = SL_MATERIAL_UNLIT;
    run->material = sl_material_create(&material);
    REQUIRE(run->mesh.id && run->material.id);

    sl_runtime_desc runtime{};
    runtime.tick_rate = {60000, 1001 * 2};
    runtime.deterministic = uncapped ? 0 : 1;
    REQUIRE_EQ(sl_runtime_start(&runtime), SL_OK);
    restart(run->game);
    sl_tick_info first{};
    first.index = 0;
    first.rate = runtime.tick_rate;
    on_tick(run.get(), &first); // tick 0 began in sl_runtime_start
    sl_loop_desc loop{};
    loop.tick = on_tick;
    loop.present = on_present;
    loop.present_rate = present_rate;
    loop.uncapped = uncapped ? 1 : 0;
    loop.user = run.get();
    CHECK_EQ(sl_runtime_run(&loop), SL_OK);

    sl_render_stats stats;
    sl_render_get_stats(&stats);
    result->render_problems = static_cast<uint32_t>(stats.problems + stats.overflows);
    sl_mesh_release(run->mesh);
    sl_material_release(run->material);
    sl_runtime_stop();
    sl_shutdown();
    return result;
}

} // namespace

TEST_CASE("an animated scene with cuts, teleports, loads and rate changes passes the sweep at every rate") {
    const auto reference = run_sweep(rates[1].rate);
    REQUIRE_EQ(reference->tick_count, uint64_t{ticks + 1});
    // The scene really gives every cause a game can: each shows in the frames' alpha-1 presents.
    for (uint32_t c = SL_SNAP_UNMATCHED; c < SL_SNAP_CAUSE_COUNT; ++c)
        if (c != SL_SNAP_DUPLICATE) {
            if (reference->cause_seen[c] == 0)
                std::printf("  no snap of cause %u\n", c);
            CHECK(reference->cause_seen[c] > 0);
        }

    for (const Rate& r : rates) {
        std::printf("%s\n", r.name);
        const auto run = run_sweep(r.rate);
        REQUIRE_EQ(run->tick_count, uint64_t{ticks + 1});
        // Requirement 1.
        uint32_t differs = ticks + 1, frame_differs = ticks + 1;
        for (uint32_t t = ticks + 1; t-- > 0;) {
            if (run->hashes[t] != reference->hashes[t])
                differs = t;
            if (run->frame_hashes[t] != reference->frame_hashes[t])
                frame_differs = t;
        }
        CHECK_EQ(differs, ticks + 1);
        CHECK_EQ(frame_differs, ticks + 1);
        CHECK_EQ(run->last_sim_ns, reference->last_sim_ns);
        // Requirements 2 to 4.
        CHECK_EQ(run->backward, 0u);
        CHECK_EQ(run->wrong_causes, 0u);
        CHECK_EQ(run->not_exact, 0u);
        CHECK_EQ(run->not_blended, 0u);
        CHECK_EQ(run->render_problems, 0u);
        if (r.rate.num == 0) {
            CHECK_EQ(run->presents, ticks); // one after each tick the loop ran
            CHECK_EQ(run->blended, 0u);
            continue;
        }
        // An image at each of the rate's event times up to the last tick's start, the first at its start.
        const double expected = static_cast<double>(run->last_sim_ns) * 1e-9 * r.rate.num / r.rate.den;
        CHECK(run->presents + 2 >= static_cast<uint32_t>(expected));
        CHECK(run->presents <= static_cast<uint32_t>(expected) + 2);
        CHECK(run->holds > 0); // the load's ticks hold the last frame
        if (r.rate.num > 30)
            CHECK(run->blended > run->presents / 2);
    }
}

TEST_CASE("uncapped presentation in real time passes the sweep too") {
    const auto reference = run_sweep(rates[1].rate);
    const auto run = run_sweep({0, 0}, true);
    REQUIRE_EQ(run->tick_count, uint64_t{ticks + 1});
    CHECK(run->presents > ticks);
    CHECK_EQ(run->backward, 0u);
    CHECK_EQ(run->wrong_causes, 0u);
    CHECK_EQ(run->not_exact, 0u);
    CHECK_EQ(run->not_blended, 0u);
    CHECK_EQ(run->render_problems, 0u);
    if (run->dropped) {
        // The host stalled past the catch-up limit, so simulation slowed and the deadlines moved: nothing to compare.
        std::printf("  uncapped: the host dropped %u ticks; skipped the comparison\n", run->dropped);
        return;
    }
    for (uint32_t t = 0; t <= ticks; ++t) {
        CHECK_EQ(run->hashes[t], reference->hashes[t]);
        CHECK_EQ(run->frame_hashes[t], reference->frame_hashes[t]);
    }
}
