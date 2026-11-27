// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's draw tests: the library and a draw for one test case, matrices, a texture, and one frame of one chunk
// or Ginja draw on the null sink, read back through its capture.
#pragma once

#include <sonar/base/math.hpp>
#include <sonar/dev/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/kit/ninja/ninja.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cstdint>
#include <vector>

namespace ninja_test {

// sl_init and sl_render_init with frame captures for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "kit-ninja-draw-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_CAPTURE_FRAMES;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// A draw the test owns: declared after the Library, so that it goes first.
class Draw {
  public:
    Draw() : draw_(sl_ninja_draw_create()) { REQUIRE(draw_); }
    ~Draw() { sl_ninja_draw_destroy(draw_); }
    Draw(const Draw&) = delete;
    Draw& operator=(const Draw&) = delete;
    sl_ninja_draw* get() const { return draw_; }

  private:
    sl_ninja_draw* draw_;
};

inline sl_mat34 translate(float x, float y, float z) { return {{{1, 0, 0, x}, {0, 1, 0, y}, {0, 0, 1, z}}}; }
inline sl_mat34 scale(float x, float y, float z) { return {{{x, 0, 0, 0}, {0, y, 0, 0}, {0, 0, z, 0}}}; }
inline const sl_mat34 identity = translate(0, 0, 0);
inline const sl_mat34 rotate_z90 = {{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0}}}; // y to -x
inline const sl_mat34 rotate_y90 = {{{0, 0, 1, 0}, {0, 1, 0, 0}, {-1, 0, 0, 0}}}; // z to x
inline const sl_mat34 singular = {{{1, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 1, 0}}};
inline const sl_light nine_lights[9] = {};

inline void transform(const sl_mat34& m, const float p[3], float out[3]) {
    for (int i = 0; i < 3; ++i)
        out[i] = m.m[i][0] * p[0] + m.m[i][1] * p[1] + m.m[i][2] * p[2] + m.m[i][3];
}

// The draw each desc is for.
inline sl_result record(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                        const sl_ninja_chunk_desc& desc, sl_ninja_chunk_result& out) {
    return sl_ninja_draw_chunk(draw, frame, view, model, &desc, &out);
}
inline sl_result record(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                        const sl_ninja_ginja_desc& desc, sl_ninja_ginja_result& out) {
    return sl_ninja_draw_ginja(draw, frame, view, model, &desc, &out);
}

struct Nothing {
    template <class Desc>
    void operator()(sl_frame*, Desc&) const {}
};

// One frame: a view whose camera's view matrix is the desc's view and whose projection is the identity, so that clip
// space is eye space; prepare(frame, desc) adds what the draw needs of the frame; then the draw, the submit and the
// frame's capture.
template <class Desc, class Result>
class BasicFrame {
  public:
    template <class Prepare>
    BasicFrame(sl_ninja_draw* draw, const sl_ninja_model* model, Desc desc, Prepare&& prepare) {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f);
        sl_view_desc vd{};
        vd.camera.view = desc.view ? *desc.view : identity;
        vd.camera.projection = sonar::Mat44{};
        vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
        const sl_view view = sl_frame_view(f, &vd);
        prepare(f, desc);
        result = record(draw, f, view, model, desc, out);
        CHECK_EQ(sl_frame_submit(f), SL_OK);
        capture_ = sl_capture_take();
        REQUIRE(capture_);
    }
    BasicFrame(sl_ninja_draw* draw, const sl_ninja_model* model, const Desc& desc)
        : BasicFrame(draw, model, desc, Nothing{}) {}
    ~BasicFrame() { sl_capture_destroy(capture_); }
    BasicFrame(const BasicFrame&) = delete;
    BasicFrame& operator=(const BasicFrame&) = delete;

    const sl_capture& capture() const { return *capture_; }
    uint32_t draws() const { return capture_->draw_count; }
    const sl_capture_draw& draw(uint32_t i) const {
        REQUIRE(i < capture_->draw_count);
        return capture_->draws[i];
    }
    // Draw i's triangles, in order.
    std::vector<const sl_capture_triangle*> triangles(uint32_t i) const {
        std::vector<const sl_capture_triangle*> list;
        for (uint32_t t = 0; t < capture_->triangle_count; ++t)
            if (capture_->triangles[t].draw == i)
                list.push_back(&capture_->triangles[t]);
        return list;
    }
    // Draw i's first vertex.
    const sl_capture_vertex& vertex(uint32_t i) const {
        const auto t = triangles(i);
        REQUIRE(!t.empty());
        return t[0]->v[0];
    }

    sl_result result = SL_ERROR_INVALID_ARGUMENT;
    Result out{};

  private:
    sl_capture* capture_ = nullptr;
};
using Frame = BasicFrame<sl_ninja_chunk_desc, sl_ninja_chunk_result>;
using GinjaFrame = BasicFrame<sl_ninja_ginja_desc, sl_ninja_ginja_result>;

// A 2 x 2 RGBA8 texture, described to the draw as format, with info flags.
class Texture {
  public:
    explicit Texture(uint32_t format = SL_GX_TF_RGBA8, uint32_t flags = 0) {
        static const uint8_t texels[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128};
        sl_texture_desc desc{};
        desc.width = 2;
        desc.height = 2;
        desc.format = SL_TEXTURE_RGBA8;
        desc.data = texels;
        entry.texture = sl_texture_create(&desc);
        REQUIRE(entry.texture.id != 0);
        entry.info.format = format;
        entry.info.width = 2;
        entry.info.height = 2;
        entry.info.flags = flags;
    }
    ~Texture() { sl_texture_release(entry.texture); }
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;

    sl_ninja_draw_texture entry{};
};

inline void check_colour(const sl_capture_vertex& v, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    CHECK_EQ(v.color[0][0], r);
    CHECK_EQ(v.color[0][1], g);
    CHECK_EQ(v.color[0][2], b);
    CHECK_EQ(v.color[0][3], a);
}

} // namespace ninja_test
