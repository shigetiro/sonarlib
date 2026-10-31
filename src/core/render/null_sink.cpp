#include "render/null_sink.hpp"

#include <sonar/base/endian.h>
#include <sonar/base/log.h>

#include <cinttypes>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

static_assert(sizeof(sl_draw_class) == sizeof(uint32_t));

// The encoding's version, as the hash's seed: change it with the encoding.
constexpr uint64_t hash_seed = 0x736c6672616d6532ull; // "slframe2"

// Problems logged per frame, and frames whose problems are logged at all; the stats count every one.
constexpr uint32_t max_logged_problems = 4;
constexpr uint32_t max_logged_frames = 32;

// Buffers little-endian values into the hash state.
class Writer {
  public:
    explicit Writer(sl_hash_state& state) : state_(state) {}
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    void u32(uint32_t v) {
        reserve(4);
        sl_store_le32(buffer_ + size_, v);
        size_ += 4;
    }
    void u64(uint64_t v) {
        reserve(8);
        sl_store_le64(buffer_ + size_, v);
        size_ += 8;
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void f32(float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        u32(bits);
    }
    void floats(const float* v, size_t count) {
        for (size_t i = 0; i < count; ++i)
            f32(v[i]);
    }
    void flush() {
        if (size_)
            sl_hash_update(&state_, buffer_, size_);
        size_ = 0;
    }

  private:
    void reserve(size_t n) {
        if (size_ + n > sizeof buffer_)
            flush();
    }

    sl_hash_state& state_;
    unsigned char buffer_[256];
    size_t size_ = 0;
};

bool finite(const float* v, size_t count) {
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(v[i]))
            return false;
    return true;
}

// Counts problems and says which to log.
class Problems {
  public:
    explicit Problems(bool log) : log_(log) {}
    // Counts one; true when it should be logged.
    bool add() { return ++count_ <= max_logged_problems && log_; }
    uint32_t count() const { return count_; }

  private:
    bool log_;
    uint32_t count_ = 0;
};

} // namespace

uint64_t hash_frame(const Frame& f, sl_hash_state& state) {
    sl_hash_reset(&state, hash_seed);
    Writer w(state);
    w.u32(f.view_count);
    w.u32(f.xform_count);
    w.u32(f.draw_count);
    w.u32(f.snap_count);
    w.u32(f.forget_count);
    w.u32(f.snap_all ? 1 : 0);
    for (uint32_t i = 0; i < f.view_count; ++i) {
        const sl_view_desc& v = f.views[i];
        w.u32(v.target);
        w.floats(&v.camera.view.m[0][0], 12);
        w.floats(&v.camera.projection.m[0][0], 16);
        w.f32(v.viewport.x);
        w.f32(v.viewport.y);
        w.f32(v.viewport.width);
        w.f32(v.viewport.height);
        w.f32(v.viewport.min_depth);
        w.f32(v.viewport.max_depth);
        w.i32(v.scissor.x);
        w.i32(v.scissor.y);
        w.u32(v.scissor.width);
        w.u32(v.scissor.height);
        w.u64(v.id);
        w.u32(v.flags);
        w.f32(v.clear_color.x);
        w.f32(v.clear_color.y);
        w.f32(v.clear_color.z);
        w.f32(v.clear_color.w);
        w.f32(v.clear_depth);
        w.u32(f.cut[i]);
    }
    for (uint32_t i = 0; i < f.xform_count; ++i) {
        const XformRecord& x = f.xforms[i];
        w.u64(x.id);
        w.u32(x.flags);
        w.u32(x.root);
        w.floats(&x.world.m[0][0], 12);
    }
    for (uint32_t i = 0; i < f.draw_count; ++i) {
        const sl_frame_draw& d = f.draws[i];
        w.u32(d.view.id);
        w.u32(d.desc.mesh.id);
        w.u32(d.desc.range.first);
        w.u32(d.desc.range.count);
        w.u32(d.desc.material.id);
        w.u32(d.desc.xform_count);
        for (uint32_t r = 0; r < d.desc.xform_count; ++r)
            w.u32(d.desc.xforms[r].id);
        w.f32(d.desc.color.x);
        w.f32(d.desc.color.y);
        w.f32(d.desc.color.z);
        w.f32(d.desc.color.w);
        uint32_t cls; // as its bits: a C caller may store any value
        std::memcpy(&cls, &d.desc.cls, sizeof cls);
        w.u32(cls);
        w.u32(d.desc.flags);
    }
    // Sorted at submit, so the order they were given in does not count.
    for (uint32_t i = 0; i < f.snap_count; ++i)
        w.u64(f.snaps[i]);
    for (uint32_t i = 0; i < f.forget_count; ++i)
        w.u64(f.forgets[i]);
    w.flush();
    return sl_hash_digest(&state);
}

void NullSink::submitted(Frame& f, const Resources& resources) {
    const unsigned long long serial = f.serial;
    Problems p(logged_frames_ < max_logged_frames);

    if (f.owner_underflows && p.add())
        SL_WARN("render", "frame %llu: %u sl_owner_end calls without a begin", serial, f.owner_underflows);
    if (f.owner_depth && p.add())
        SL_WARN("render", "frame %llu: %u owners left open", serial, f.owner_depth);
    if (f.owner_overflows && p.add())
        SL_WARN("render", "frame %llu: owners nested past max_owner_depth %u times", serial, f.owner_overflows);

    for (uint32_t i = 0; i < f.view_count; ++i) {
        const sl_view_desc& v = f.views[i];
        if (v.target != SL_TARGET_MAIN && p.add())
            SL_WARN("render", "frame %llu: view %u renders to unknown target %u", serial, i + 1, v.target);
        if (!(v.viewport.width >= 0.0f && v.viewport.height >= 0.0f) && p.add())
            SL_WARN("render", "frame %llu: view %u has a negative or invalid viewport size", serial, i + 1);
        if ((!finite(&v.camera.view.m[0][0], 12) || !finite(&v.camera.projection.m[0][0], 16)) && p.add())
            SL_WARN("render", "frame %llu: view %u has a camera that is not finite", serial, i + 1);
    }
    for (uint32_t i = 0; i < f.xform_count; ++i)
        if (!finite(&f.xforms[i].world.m[0][0], 12) && p.add())
            SL_WARN("render", "frame %llu: transform %u (id %016" PRIx64 ") is not finite", serial, i + 1,
                    f.xforms[i].id);
    for (uint32_t k = 1; k < f.sorted_count; ++k)
        if (f.sorted[k].id == f.sorted[k - 1].id && (k + 1 == f.sorted_count || f.sorted[k + 1].id != f.sorted[k].id) &&
            p.add())
            SL_WARN("render", "frame %llu: transform id %016" PRIx64 " is set more than once", serial, f.sorted[k].id);

    for (uint32_t i = 0; i < f.draw_count; ++i) {
        const sl_draw_desc& d = f.draws[i].desc;
        const Mesh* mesh = resources.mesh(d.mesh.id, f.serial);
        bool ok = mesh != nullptr;
        if (!mesh) {
            if (p.add())
                SL_WARN("render", "frame %llu: draw %u uses mesh %08x, which is %s", serial, i, d.mesh.id,
                        resources.meshes.valid(d.mesh.id) ? "released" : "stale or invalid");
        } else {
            const uint64_t total = mesh->element_count();
            const uint64_t first = d.range.first;
            const uint64_t count = d.range.count ? d.range.count : (first < total ? total - first : 0);
            ok = count != 0 && first + count <= total;
            if (!ok && p.add())
                SL_WARN("render", "frame %llu: draw %u range %u+%u is outside mesh \"%s\" (%llu)", serial, i,
                        d.range.first, d.range.count, mesh->name, static_cast<unsigned long long>(total));
        }
        if (!resources.material(d.material.id, f.serial)) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: draw %u uses material %08x, which is %s", serial, i, d.material.id,
                        resources.materials.valid(d.material.id) ? "released" : "stale or invalid");
        }
        f.draw_ok[i] = ok;
    }

    f.problems = p.count();
    if (p.count() && logged_frames_ < max_logged_frames) {
        if (p.count() > max_logged_problems)
            SL_WARN("render", "frame %llu: %u more problems", serial, p.count() - max_logged_problems);
        if (++logged_frames_ == max_logged_frames)
            SL_WARN("render", "further frames' problems are counted, not logged (sl_render_get_stats)");
    }
    if (hash_)
        f.hash = hash_frame(f, state_);
}

} // namespace sonar::render
