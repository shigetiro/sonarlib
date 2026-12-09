// SPDX-License-Identifier: GPL-3.0-or-later
// OpenGL 1.2 fixed-function FixedDriver implementation (gpu/fixed_driver.hpp).
//
// Targets:
//   - Dreamcast (KallistiOS + kos-ports GLdc): direct GL 1.2 + PowerVR2 2x FSAA + PVR VQ / 16-bit textures.
//   - GameCube / Wii (libogc + opengx), PSP (pspgl), 3DS (picaGL), PS2 (ps2gl), PS Vita (vitaGL): direct GL 1.x.
//   - Desktop (Linux / Windows / macOS with SONAR_WITH_SDL3): SDL3 OpenGL 2.1 Compatibility context with dynamic
//     SDL_GL_GetProcAddress loading (zero direct libGL link dependency), enabling full PC testing of FixedSink
//     and FixedUiRenderer.
//   - Headless builds without SDL3 or a console GL SDK: returns SL_ERROR_UNSUPPORTED cleanly.
#include "gpu/fixed_driver.hpp"
#include "gpu/gl_state_cache.hpp"

#include <sonar/base/config.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/log.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#if defined(SL_PLATFORM_DREAMCAST)
#define SL_GL1_DIRECT 1
#include <dc/pvr.h>
#include <kos.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glkos.h>
#elif defined(SL_PLATFORM_VITA)
#define SL_GL1_DIRECT 1
#include <vitaGL.h>
#elif defined(SL_PLATFORM_GAMECUBE) || defined(SL_PLATFORM_WII) || defined(SL_PLATFORM_PSP) ||                         \
    defined(SL_PLATFORM_3DS) || defined(SL_PLATFORM_PS2)
#define SL_GL1_DIRECT 1
#include <GL/gl.h>
#elif defined(SONAR_WITH_SDL3)
#define SL_GL1_SDL3 1
#include <SDL3/SDL.h>
#ifdef GL_GLEXT_PROTOTYPES
#undef GL_GLEXT_PROTOTYPES
#endif
#include <SDL3/SDL_opengl.h>
#else
#define SL_GL1_NONE 1
#endif

namespace sonar::gpu {
namespace {

constexpr const char* log_module = "gl1";

#if defined(SL_GL1_DIRECT) || defined(SL_GL1_SDL3)

#ifndef GL_ADD
#define GL_ADD 0x0104
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_UNSIGNED_SHORT_5_6_5
#define GL_UNSIGNED_SHORT_5_6_5 0x8363
#endif
#ifndef GL_UNSIGNED_SHORT_4_4_4_4
#define GL_UNSIGNED_SHORT_4_4_4_4 0x8033
#endif
#ifndef GL_UNSIGNED_SHORT_5_5_5_1
#define GL_UNSIGNED_SHORT_5_5_5_1 0x8034
#endif
#ifndef GL_MULTISAMPLE
#define GL_MULTISAMPLE 0x809D
#endif
#ifndef GL_TEXTURE0
#define GL_TEXTURE0 0x84C0
#endif
#ifndef GL_FUNC_ADD
#define GL_FUNC_ADD 0x8006
#endif
#ifndef GL_FUNC_REVERSE_SUBTRACT
#define GL_FUNC_REVERSE_SUBTRACT 0x800B
#endif
#ifndef GL_COMPRESSED_RGB_565_VQ_TWID_KOS
#define GL_COMPRESSED_RGB_565_VQ_TWID_KOS 0x03000001
#endif
#ifndef GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS
#define GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS 0x03000002
#endif
#ifndef GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS
#define GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS 0x03000003
#endif

GLenum gl_primitive(Primitive p) {
    switch (p) {
    case Primitive::triangle_list: return GL_TRIANGLES;
    case Primitive::triangle_strip: return GL_TRIANGLE_STRIP;
    case Primitive::line_list: return GL_LINES;
    case Primitive::line_strip: return GL_LINE_STRIP;
    case Primitive::point_list: return GL_POINTS;
    }
    return GL_TRIANGLES;
}

GLenum gl_compare(CompareOp op) {
    switch (op) {
    case CompareOp::never: return GL_NEVER;
    case CompareOp::less: return GL_LESS;
    case CompareOp::equal: return GL_EQUAL;
    case CompareOp::less_equal: return GL_LEQUAL;
    case CompareOp::greater: return GL_GREATER;
    case CompareOp::not_equal: return GL_NOTEQUAL;
    case CompareOp::greater_equal: return GL_GEQUAL;
    case CompareOp::always: return GL_ALWAYS;
    }
    return GL_LEQUAL;
}

GLenum gl_blend_factor(BlendFactor f) {
    switch (f) {
    case BlendFactor::zero: return GL_ZERO;
    case BlendFactor::one: return GL_ONE;
    case BlendFactor::src_color: return GL_SRC_COLOR;
    case BlendFactor::one_minus_src_color: return GL_ONE_MINUS_SRC_COLOR;
    case BlendFactor::dst_color: return GL_DST_COLOR;
    case BlendFactor::one_minus_dst_color: return GL_ONE_MINUS_DST_COLOR;
    case BlendFactor::src_alpha: return GL_SRC_ALPHA;
    case BlendFactor::one_minus_src_alpha: return GL_ONE_MINUS_SRC_ALPHA;
    case BlendFactor::dst_alpha: return GL_DST_ALPHA;
    case BlendFactor::one_minus_dst_alpha: return GL_ONE_MINUS_DST_ALPHA;
    case BlendFactor::src_alpha_saturate: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

GLenum gl_wrap(AddressMode m) {
    switch (m) {
    case AddressMode::repeat: return GL_REPEAT;
    case AddressMode::mirrored_repeat:
#if defined(SL_PLATFORM_DREAMCAST) || defined(SL_PLATFORM_PSP) || defined(SL_PLATFORM_PS2)
        return GL_REPEAT;
#else
        return GL_MIRRORED_REPEAT;
#endif
    case AddressMode::clamp_to_edge: return GL_CLAMP_TO_EDGE;
    }
    return GL_REPEAT;
}

GLenum gl_tex_env(FixedTexEnv e) {
    switch (e) {
    case FixedTexEnv::replace: return GL_REPLACE;
    case FixedTexEnv::modulate: return GL_MODULATE;
    case FixedTexEnv::decal: return GL_DECAL;
    case FixedTexEnv::add: return GL_ADD;
    }
    return GL_MODULATE;
}

#if defined(SL_GL1_SDL3)

struct Gl1Procs {
    using PfnGetString = const GLubyte*(APIENTRY*)(GLenum);
    using PfnGetIntegerv = void(APIENTRY*)(GLenum, GLint*);
    using PfnEnable = void(APIENTRY*)(GLenum);
    using PfnDisable = void(APIENTRY*)(GLenum);
    using PfnViewport = void(APIENTRY*)(GLint, GLint, GLsizei, GLsizei);
    using PfnScissor = void(APIENTRY*)(GLint, GLint, GLsizei, GLsizei);
    using PfnClearColor = void(APIENTRY*)(GLfloat, GLfloat, GLfloat, GLfloat);
    using PfnClearDepth = void(APIENTRY*)(GLdouble);
    using PfnClear = void(APIENTRY*)(GLbitfield);
    using PfnCullFace = void(APIENTRY*)(GLenum);
    using PfnFrontFace = void(APIENTRY*)(GLenum);
    using PfnDepthFunc = void(APIENTRY*)(GLenum);
    using PfnDepthMask = void(APIENTRY*)(GLboolean);
    using PfnBlendFunc = void(APIENTRY*)(GLenum, GLenum);
    using PfnBlendFuncSeparate = void(APIENTRY*)(GLenum, GLenum, GLenum, GLenum);
    using PfnBlendEquation = void(APIENTRY*)(GLenum);
    using PfnAlphaFunc = void(APIENTRY*)(GLenum, GLfloat);
    using PfnColorMask = void(APIENTRY*)(GLboolean, GLboolean, GLboolean, GLboolean);
    using PfnPolygonOffset = void(APIENTRY*)(GLfloat, GLfloat);
    using PfnMatrixMode = void(APIENTRY*)(GLenum);
    using PfnLoadMatrixf = void(APIENTRY*)(const GLfloat*);
    using PfnShadeModel = void(APIENTRY*)(GLenum);
    using PfnFogi = void(APIENTRY*)(GLenum, GLint);
    using PfnFogf = void(APIENTRY*)(GLenum, GLfloat);
    using PfnFogfv = void(APIENTRY*)(GLenum, const GLfloat*);
    using PfnLightModelfv = void(APIENTRY*)(GLenum, const GLfloat*);
    using PfnLightfv = void(APIENTRY*)(GLenum, GLenum, const GLfloat*);
    using PfnLightf = void(APIENTRY*)(GLenum, GLenum, GLfloat);
    using PfnColorMaterial = void(APIENTRY*)(GLenum, GLenum);
    using PfnGenTextures = void(APIENTRY*)(GLsizei, GLuint*);
    using PfnDeleteTextures = void(APIENTRY*)(GLsizei, const GLuint*);
    using PfnBindTexture = void(APIENTRY*)(GLenum, GLuint);
    using PfnActiveTexture = void(APIENTRY*)(GLenum);
    using PfnClientActiveTexture = void(APIENTRY*)(GLenum);
    using PfnPixelStorei = void(APIENTRY*)(GLenum, GLint);
    using PfnTexParameteri = void(APIENTRY*)(GLenum, GLenum, GLint);
    using PfnTexImage2D = void(APIENTRY*)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
    using PfnTexSubImage2D = void(APIENTRY*)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum,
                                             const void*);
    using PfnTexEnvi = void(APIENTRY*)(GLenum, GLenum, GLint);
    using PfnEnableClientState = void(APIENTRY*)(GLenum);
    using PfnDisableClientState = void(APIENTRY*)(GLenum);
    using PfnVertexPointer = void(APIENTRY*)(GLint, GLenum, GLsizei, const void*);
    using PfnNormalPointer = void(APIENTRY*)(GLenum, GLsizei, const void*);
    using PfnTexCoordPointer = void(APIENTRY*)(GLint, GLenum, GLsizei, const void*);
    using PfnColorPointer = void(APIENTRY*)(GLint, GLenum, GLsizei, const void*);
    using PfnColor4ub = void(APIENTRY*)(GLubyte, GLubyte, GLubyte, GLubyte);
    using PfnDrawArrays = void(APIENTRY*)(GLenum, GLint, GLsizei);
    using PfnDrawElements = void(APIENTRY*)(GLenum, GLsizei, GLenum, const void*);
    using PfnFlush = void(APIENTRY*)();

    PfnGetString get_string = nullptr;
    PfnGetIntegerv get_integerv = nullptr;
    PfnEnable enable = nullptr;
    PfnDisable disable = nullptr;
    PfnViewport viewport = nullptr;
    PfnScissor scissor = nullptr;
    PfnClearColor clear_color = nullptr;
    PfnClearDepth clear_depth = nullptr;
    PfnClear clear = nullptr;
    PfnCullFace cull_face = nullptr;
    PfnFrontFace front_face = nullptr;
    PfnDepthFunc depth_func = nullptr;
    PfnDepthMask depth_mask = nullptr;
    PfnBlendFunc blend_func = nullptr;
    PfnBlendFuncSeparate blend_func_separate = nullptr;
    PfnBlendEquation blend_equation = nullptr;
    PfnAlphaFunc alpha_func = nullptr;
    PfnColorMask color_mask = nullptr;
    PfnPolygonOffset polygon_offset = nullptr;
    PfnMatrixMode matrix_mode = nullptr;
    PfnLoadMatrixf load_matrixf = nullptr;
    PfnShadeModel shade_model = nullptr;
    PfnFogi fogi = nullptr;
    PfnFogf fogf = nullptr;
    PfnFogfv fogfv = nullptr;
    PfnLightModelfv light_modelfv = nullptr;
    PfnLightfv lightfv = nullptr;
    PfnLightf lightf = nullptr;
    PfnColorMaterial color_material = nullptr;
    PfnGenTextures gen_textures = nullptr;
    PfnDeleteTextures delete_textures = nullptr;
    PfnBindTexture bind_texture = nullptr;
    PfnActiveTexture active_texture = nullptr;
    PfnClientActiveTexture client_active_texture = nullptr;
    PfnPixelStorei pixel_storei = nullptr;
    PfnTexParameteri tex_parameteri = nullptr;
    PfnTexImage2D tex_image_2d = nullptr;
    PfnTexSubImage2D tex_sub_image_2d = nullptr;
    PfnTexEnvi tex_envi = nullptr;
    PfnEnableClientState enable_client_state = nullptr;
    PfnDisableClientState disable_client_state = nullptr;
    PfnVertexPointer vertex_pointer = nullptr;
    PfnNormalPointer normal_pointer = nullptr;
    PfnTexCoordPointer tex_coord_pointer = nullptr;
    PfnColorPointer color_pointer = nullptr;
    PfnColor4ub color4ub = nullptr;
    PfnDrawArrays draw_arrays = nullptr;
    PfnDrawElements draw_elements = nullptr;
    PfnFlush flush = nullptr;

    template <typename Fn>
    static bool load(Fn& fn, const char* name) {
        fn = reinterpret_cast<Fn>(SDL_GL_GetProcAddress(name));
        return fn != nullptr;
    }

    bool load_all() {
        bool ok = true;
        ok = load(get_string, "glGetString") && ok;
        ok = load(get_integerv, "glGetIntegerv") && ok;
        ok = load(enable, "glEnable") && ok;
        ok = load(disable, "glDisable") && ok;
        ok = load(viewport, "glViewport") && ok;
        ok = load(scissor, "glScissor") && ok;
        ok = load(clear_color, "glClearColor") && ok;
        ok = load(clear_depth, "glClearDepth") && ok;
        ok = load(clear, "glClear") && ok;
        ok = load(cull_face, "glCullFace") && ok;
        ok = load(front_face, "glFrontFace") && ok;
        ok = load(depth_func, "glDepthFunc") && ok;
        ok = load(depth_mask, "glDepthMask") && ok;
        ok = load(blend_func, "glBlendFunc") && ok;
        ok = load(alpha_func, "glAlphaFunc") && ok;
        ok = load(color_mask, "glColorMask") && ok;
        ok = load(polygon_offset, "glPolygonOffset") && ok;
        ok = load(matrix_mode, "glMatrixMode") && ok;
        ok = load(load_matrixf, "glLoadMatrixf") && ok;
        ok = load(shade_model, "glShadeModel") && ok;
        ok = load(fogi, "glFogi") && ok;
        ok = load(fogf, "glFogf") && ok;
        ok = load(fogfv, "glFogfv") && ok;
        ok = load(light_modelfv, "glLightModelfv") && ok;
        ok = load(lightfv, "glLightfv") && ok;
        ok = load(lightf, "glLightf") && ok;
        ok = load(color_material, "glColorMaterial") && ok;
        ok = load(gen_textures, "glGenTextures") && ok;
        ok = load(delete_textures, "glDeleteTextures") && ok;
        ok = load(bind_texture, "glBindTexture") && ok;
        ok = load(pixel_storei, "glPixelStorei") && ok;
        ok = load(tex_parameteri, "glTexParameteri") && ok;
        ok = load(tex_image_2d, "glTexImage2D") && ok;
        ok = load(tex_sub_image_2d, "glTexSubImage2D") && ok;
        ok = load(tex_envi, "glTexEnvi") && ok;
        ok = load(enable_client_state, "glEnableClientState") && ok;
        ok = load(disable_client_state, "glDisableClientState") && ok;
        ok = load(vertex_pointer, "glVertexPointer") && ok;
        ok = load(normal_pointer, "glNormalPointer") && ok;
        ok = load(tex_coord_pointer, "glTexCoordPointer") && ok;
        ok = load(color_pointer, "glColorPointer") && ok;
        ok = load(color4ub, "glColor4ub") && ok;
        ok = load(draw_arrays, "glDrawArrays") && ok;
        ok = load(draw_elements, "glDrawElements") && ok;
        ok = load(flush, "glFlush") && ok;
        // Optional GL 1.3 / 1.4 entry points.
        (void)load(active_texture, "glActiveTexture");
        (void)load(client_active_texture, "glClientActiveTexture");
        (void)load(blend_func_separate, "glBlendFuncSeparate");
        (void)load(blend_equation, "glBlendEquation");
        return ok;
    }
};

#endif // SL_GL1_SDL3

class Gl1Driver final : public FixedDriver {
  public:
    Gl1Driver() = default;
    ~Gl1Driver() override { shutdown(); }

    sl_result init(const FixedDriverDesc& desc) {
        caps_.width = desc.width ? desc.width : 640;
        caps_.height = desc.height ? desc.height : 480;
        samples_ = desc.samples > 1 ? desc.samples : 1;

#if defined(SL_PLATFORM_DREAMCAST)
        std::snprintf(caps_.driver, sizeof caps_.driver, "gldc");
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "PowerVR2 CLX2 (Dreamcast GLdc)");
        caps_.width = 640;
        caps_.height = 480;
        caps_.max_samples = 2; // PowerVR2 hardware 2x horizontal FSAA
        caps_.max_texture_units = 2;
        caps_.max_texture_size = 1024;
        caps_.prefer_16bit_textures = true;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_tex_env_combine = false;
        caps_.has_native_strips = true;
        caps_.has_pvr_vq = true;
        caps_.has_vsync = true;
        samples_ = samples_ >= 2 ? 2 : 1;
#if defined(GL_NEARZ_CLIPPING_KOS)
        GLdcConfig config;
        glKosInitConfig(&config);
        config.autosort_enabled = GL_FALSE;
        config.fsaa_enabled = samples_ >= 2 ? GL_TRUE : GL_FALSE;
        config.initial_op_capacity = 1024;
        config.initial_tr_capacity = 512;
        config.initial_pt_capacity = 128;
        config.initial_immediate_capacity = 64;
        glKosInitEx(&config);
#else
        glKosInit();
#endif
        {
            GLint free_vram = 0;
            glGetIntegerv(GL_FREE_TEXTURE_MEMORY_KOS, &free_vram);
            SL_INFO(log_module, "Dreamcast GLdc initialized: %d KiB free PowerVR2 texture VRAM", free_vram >> 10);
        }
        glShadeModel(GL_SMOOTH);
        glEnable(GL_COLOR_MATERIAL);
        glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
        initialized_ = true;
        return SL_OK;

#elif defined(SL_PLATFORM_VITA)
        std::snprintf(caps_.driver, sizeof caps_.driver, "vitagl");
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "PowerVR SGX543MP4+ (PS Vita vitaGL)");
        caps_.width = 960;
        caps_.height = 544;
        caps_.max_samples = 4;
        caps_.max_texture_units = 2;
        caps_.max_texture_size = 4096;
        caps_.prefer_16bit_textures = false;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_tex_env_combine = true;
        caps_.has_native_strips = true;
        caps_.has_vsync = true;
        samples_ = samples_ >= 4 ? 4 : (samples_ >= 2 ? 2 : 1);
        const SceGxmMultisampleMode msaa = samples_ >= 4   ? SCE_GXM_MULTISAMPLE_4X
                                           : samples_ >= 2 ? SCE_GXM_MULTISAMPLE_2X
                                                           : SCE_GXM_MULTISAMPLE_NONE;
        vglInitExtended(0, 960, 544, 16 * 1024 * 1024, msaa);
        glShadeModel(GL_SMOOTH);
        initialized_ = true;
        return SL_OK;

#elif defined(SL_GL1_DIRECT)
        std::snprintf(caps_.driver, sizeof caps_.driver, "gl1");
#if defined(SL_PLATFORM_GAMECUBE) || defined(SL_PLATFORM_WII)
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "Flipper/Hollywood GX (opengx)");
        caps_.max_samples = 2;
        caps_.prefer_16bit_textures = true;
        caps_.max_texture_size = 1024;
#elif defined(SL_PLATFORM_PSP)
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "PSP GU (pspgl)");
        caps_.width = 480;
        caps_.height = 272;
        caps_.max_samples = 1;
        caps_.prefer_16bit_textures = true;
        caps_.max_texture_size = 512;
#elif defined(SL_PLATFORM_3DS)
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "DMP PICA200 (picaGL)");
        caps_.width = 400;
        caps_.height = 240;
        caps_.max_samples = 1;
        caps_.prefer_16bit_textures = true;
        caps_.max_texture_size = 1024;
#elif defined(SL_PLATFORM_PS2)
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "PS2 Graphics Synthesizer (ps2gl)");
        caps_.max_samples = 1;
        caps_.prefer_16bit_textures = true;
        caps_.max_texture_size = 1024;
#endif
        caps_.max_texture_units = 2;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_native_strips = true;
        caps_.has_vsync = true;
        glShadeModel(GL_SMOOTH);
        initialized_ = true;
        return SL_OK;

#elif defined(SL_GL1_SDL3)
        if (!SDL_WasInit(SDL_INIT_VIDEO)) {
            if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
                SL_ERROR(log_module, "SDL video init failed: %s", SDL_GetError());
                return SL_ERROR_UNSUPPORTED;
            }
            owns_sdl_video_ = true;
        }
        SDL_GL_ResetAttributes();
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_COMPATIBILITY);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
        if (samples_ > 1) {
            SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
            SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, static_cast<int>(samples_));
        }

        SDL_Window* win = static_cast<SDL_Window*>(desc.native_window);
        if (!win) {
            dummy_window_ = SDL_CreateWindow("sonar_gl1", static_cast<int>(caps_.width), static_cast<int>(caps_.height),
                                             SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
            if (!dummy_window_ && samples_ > 1) {
                // Retry without MSAA if the host visual doesn't advertise the requested sample count.
                SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
                SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
                samples_ = 1;
                dummy_window_ = SDL_CreateWindow("sonar_gl1", static_cast<int>(caps_.width),
                                                 static_cast<int>(caps_.height), SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
            }
            win = dummy_window_;
        }
        if (!win) {
            SL_ERROR(log_module, "failed to create GL 1.2 compatibility window: %s", SDL_GetError());
            return SL_ERROR_UNSUPPORTED;
        }
        gl_ctx_ = SDL_GL_CreateContext(win);
        if (!gl_ctx_) {
            SL_ERROR(log_module, "failed to create OpenGL 1.2 compatibility context: %s", SDL_GetError());
            return SL_ERROR_UNSUPPORTED;
        }
        active_window_ = win;
        if (!gl_.load_all()) {
            SL_ERROR(log_module, "OpenGL 1.2 fixed-function entry points are unavailable on this driver");
            return SL_ERROR_UNSUPPORTED;
        }
        std::snprintf(caps_.driver, sizeof caps_.driver, "gl1");
        const auto* renderer_str = reinterpret_cast<const char*>(gl_.get_string(GL_RENDERER));
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "%s (GL1 Fixed)",
                      renderer_str ? renderer_str : "OpenGL 1.2");
        GLint max_tex = 1024;
        gl_.get_integerv(GL_MAX_TEXTURE_SIZE, &max_tex);
        caps_.max_texture_size = max_tex > 0 ? static_cast<uint32_t>(max_tex) : 1024u;
        caps_.max_texture_units = gl_.active_texture && gl_.client_active_texture ? 2u : 1u;
        caps_.max_samples = 4;
        caps_.prefer_16bit_textures = false;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_tex_env_combine = true;
        caps_.has_native_strips = true;
        caps_.has_vsync = true;

        gl_.shade_model(GL_SMOOTH);
        gl_.enable(GL_COLOR_MATERIAL);
        gl_.color_material(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
        initialized_ = true;
        return SL_OK;
#endif
    }

    void destroy() override { mem_delete(this); }

    const FixedCaps& caps() const override { return caps_; }

    bool begin_frame() override {
#if defined(SL_GL1_SDL3)
        if (!gl_ctx_ || !active_window_)
            return false;
        if (!SDL_GL_MakeCurrent(active_window_, gl_ctx_))
            return false;
#endif
        cache_.invalidate();
        client_arrays_valid_ = false;
        use_const_color_ = false;
        const_color_ = 0xFFFFFFFFu;
        const_color_applied_ = false;
        fog_params_valid_ = false;
        lighting_params_valid_ = false;
        return true;
    }

    void end_frame() override {
        // Nothing to flush yet; overlay renders straight over the backbuffer before swap_buffers().
    }

    bool swap_buffers() override {
#if defined(SL_PLATFORM_DREAMCAST)
        glKosSwapBuffers();
        return true;
#elif defined(SL_PLATFORM_VITA)
        vglSwapBuffers(GL_FALSE);
        return true;
#elif defined(SL_GL1_SDL3)
        if (!active_window_)
            return false;
        return SDL_GL_SwapWindow(active_window_);
#else
        return true;
#endif
    }

    bool set_vsync(bool enabled) override {
#if defined(SL_GL1_SDL3)
        return SDL_GL_SetSwapInterval(enabled ? 1 : 0);
#elif defined(SL_PLATFORM_VITA)
        vglWaitVblankStart(enabled ? GL_TRUE : GL_FALSE);
        return true;
#else
        (void)enabled;
        return true;
#endif
    }

    bool set_samples(uint32_t samples) override {
        const uint32_t clamped = std::min<uint32_t>(std::max<uint32_t>(samples, 1u), caps_.max_samples);
        samples_ = clamped;
        return true;
    }

    uint32_t active_samples() const override { return samples_; }

    bool attach_window(void* native_window, uint32_t width, uint32_t height) override {
#if defined(SL_GL1_SDL3)
        if (!native_window)
            return false;
        SDL_Window* win = static_cast<SDL_Window*>(native_window);
        if (!SDL_GL_MakeCurrent(win, gl_ctx_))
            return false;
        active_window_ = win;
        if (width && height) {
            caps_.width = width;
            caps_.height = height;
        }
        cache_.invalidate();
        client_arrays_valid_ = false;
        use_const_color_ = false;
        const_color_ = 0xFFFFFFFFu;
        const_color_applied_ = false;
        fog_params_valid_ = false;
        lighting_params_valid_ = false;
        return true;
#else
        (void)native_window;
        if (width && height) {
            caps_.width = width;
            caps_.height = height;
        }
        return true;
#endif
    }

    void detach_window() override {
#if defined(SL_GL1_SDL3)
        active_window_ = dummy_window_;
        if (active_window_ && gl_ctx_)
            (void)SDL_GL_MakeCurrent(active_window_, gl_ctx_);
#endif
    }

    bool window_size(uint32_t& width, uint32_t& height) const override {
#if defined(SL_GL1_SDL3)
        if (active_window_) {
            int pw = 0, ph = 0;
            if (SDL_GetWindowSizeInPixels(active_window_, &pw, &ph) && pw > 0 && ph > 0) {
                width = static_cast<uint32_t>(pw);
                height = static_cast<uint32_t>(ph);
                return true;
            }
        }
#endif
        width = caps_.width;
        height = caps_.height;
        return true;
    }

    void set_viewport(int32_t x, int32_t y, int32_t width, int32_t height) override {
        if (!cache_.should_set_viewport(x, y, width, height))
            return;
        call_viewport(x, y, width, height);
    }

    void set_scissor(bool enabled, int32_t x, int32_t y, int32_t width, int32_t height) override {
        if (cache_.should_set_scissor_enabled(enabled)) {
            if (enabled)
                call_enable(GL_SCISSOR_TEST);
            else
                call_disable(GL_SCISSOR_TEST);
        }
        if (enabled && cache_.should_set_scissor_rect(x, y, width, height))
            call_scissor(x, y, width, height);
    }

    void clear(bool color, const float rgba[4], bool depth, float depth_value) override {
        GLbitfield mask = 0;
        if (color) {
            if (cache_.should_set_color_mask(0x0Fu))
                call_color_mask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            call_clear_color(rgba[0], rgba[1], rgba[2], rgba[3]);
            mask |= GL_COLOR_BUFFER_BIT;
        }
        if (depth) {
            if (cache_.should_set_depth_write(true))
                call_depth_mask(GL_TRUE);
            call_clear_depth(depth_value);
            mask |= GL_DEPTH_BUFFER_BIT;
        }
        if (mask)
            call_clear(mask);
    }

    void set_projection(const float matrix[16]) override {
        call_matrix_mode(GL_PROJECTION);
        call_load_matrixf(matrix);
    }

    void set_modelview(const float matrix[16]) override {
        call_matrix_mode(GL_MODELVIEW);
        call_load_matrixf(matrix);
    }

    void set_raster_state(const FixedRasterState& s) override {
        const bool cull = s.cull != CullMode::none;
        if (cache_.should_set_cull_enabled(cull)) {
            if (cull)
                call_enable(GL_CULL_FACE);
            else
                call_disable(GL_CULL_FACE);
        }
        if (cull) {
            const GLenum mode = s.cull == CullMode::front ? GL_FRONT : GL_BACK;
            if (cache_.should_set_cull_mode(mode))
                call_cull_face(mode);
        }
        const GLenum face = s.front_face == FrontFace::clockwise ? GL_CW : GL_CCW;
        if (cache_.should_set_front_face(face))
            call_front_face(face);

        if (cache_.should_set_depth_test(s.depth_test)) {
            if (s.depth_test)
                call_enable(GL_DEPTH_TEST);
            else
                call_disable(GL_DEPTH_TEST);
        }
        if (s.depth_test) {
            const GLenum df = gl_compare(s.depth_compare);
            if (cache_.should_set_depth_func(df))
                call_depth_func(df);
        }
        if (cache_.should_set_depth_write(s.depth_write))
            call_depth_mask(s.depth_write ? GL_TRUE : GL_FALSE);

        if (cache_.should_set_blend_enabled(s.blend)) {
            if (s.blend)
                call_enable(GL_BLEND);
            else
                call_disable(GL_BLEND);
        }
        if (s.blend) {
            const GLenum sr = gl_blend_factor(s.src_color), dr = gl_blend_factor(s.dst_color);
            const GLenum sa = gl_blend_factor(s.src_alpha), da = gl_blend_factor(s.dst_alpha);
            if (cache_.should_set_blend_func(sr, dr, sa, da))
                call_blend_func(sr, dr, sa, da);
            const GLenum eq = s.color_op == BlendOp::reverse_subtract ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD;
            if (cache_.should_set_blend_eq(eq, eq))
                call_blend_equation(eq);
        }

        if (cache_.should_set_alpha_test(s.alpha_test)) {
            if (s.alpha_test)
                call_enable(GL_ALPHA_TEST);
            else
                call_disable(GL_ALPHA_TEST);
        }
        if (s.alpha_test) {
            const GLenum af = gl_compare(s.alpha_compare);
            if (cache_.should_set_alpha_func(af, s.alpha_ref))
                call_alpha_func(af, s.alpha_ref);
        }

        if (cache_.should_set_color_mask(s.color_mask)) {
            call_color_mask((s.color_mask & 1u) ? GL_TRUE : GL_FALSE, (s.color_mask & 2u) ? GL_TRUE : GL_FALSE,
                            (s.color_mask & 4u) ? GL_TRUE : GL_FALSE, (s.color_mask & 8u) ? GL_TRUE : GL_FALSE);
        }

        const bool msaa = s.multisample && samples_ > 1;
        if (cache_.should_set_multisample(msaa)) {
#if !defined(SL_PLATFORM_DREAMCAST) && !defined(SL_PLATFORM_PSP) && !defined(SL_PLATFORM_PS2)
            if (msaa)
                call_enable(GL_MULTISAMPLE);
            else
                call_disable(GL_MULTISAMPLE);
#endif
        }

        const bool poly_off = s.depth_offset != 0.0f;
        if (cache_.poly_offset_enabled != poly_off || !cache_.valid) {
            cache_.poly_offset_enabled = poly_off;
            if (poly_off)
                call_enable(GL_POLYGON_OFFSET_FILL);
            else
                call_disable(GL_POLYGON_OFFSET_FILL);
        }
        if (poly_off && (!cache_.poly_offset_valid || cache_.poly_const != s.depth_offset)) {
            cache_.poly_offset_valid = true;
            cache_.poly_slope = 0.0f;
            cache_.poly_const = s.depth_offset;
            call_polygon_offset(0.0f, s.depth_offset);
        }

        cache_.valid = true;
    }

    void set_fog(const FixedFogState& fog) override {
        if (!caps_.has_fog)
            return;
        if (cache_.should_set_fog_enabled(fog.enabled)) {
            if (fog.enabled)
                call_enable(GL_FOG);
            else
                call_disable(GL_FOG);
        }
        if (!fog.enabled)
            return;
        if (fog_params_valid_ && std::memcmp(&last_fog_, &fog, sizeof fog) == 0) {
            cache_.avoided += 4;
            return;
        }
        last_fog_ = fog;
        fog_params_valid_ = true;
        const GLint mode = fog.exp2 ? GL_EXP2 : (fog.exp ? GL_EXP : GL_LINEAR);
        call_fogi(GL_FOG_MODE, mode);
        if (mode == GL_LINEAR) {
            call_fogf(GL_FOG_START, fog.start);
            call_fogf(GL_FOG_END, fog.end);
        } else {
            call_fogf(GL_FOG_DENSITY, fog.density);
        }
        call_fogfv(GL_FOG_COLOR, fog.color);
    }

    void set_lighting(const FixedLightingState& lighting) override {
        if (cache_.should_set_lighting(lighting.enabled)) {
            if (lighting.enabled)
                call_enable(GL_LIGHTING);
            else
                call_disable(GL_LIGHTING);
        }
        if (!lighting.enabled)
            return;
        if (lighting_params_valid_ && std::memcmp(&last_lighting_, &lighting, sizeof lighting) == 0) {
            cache_.avoided += 8;
            return;
        }
        last_lighting_ = lighting;
        lighting_params_valid_ = true;
        call_light_modelfv(GL_LIGHT_MODEL_AMBIENT, lighting.ambient);
        const uint32_t count = std::min<uint32_t>(lighting.light_count, 8u);
        for (uint32_t i = 0; i < 8; ++i) {
            const GLenum light = static_cast<GLenum>(GL_LIGHT0 + i);
            if (i < count && lighting.lights[i].enabled) {
                call_enable(light);
                call_lightfv(light, GL_POSITION, lighting.lights[i].position);
                call_lightfv(light, GL_DIFFUSE, lighting.lights[i].diffuse);
                call_lightfv(light, GL_AMBIENT, lighting.lights[i].ambient);
                if (lighting.lights[i].positional) {
                    call_lightf(light, GL_CONSTANT_ATTENUATION, lighting.lights[i].constant_att);
                    call_lightf(light, GL_LINEAR_ATTENUATION, lighting.lights[i].linear_att);
                    call_lightf(light, GL_QUADRATIC_ATTENUATION, lighting.lights[i].quad_att);
                }
            } else {
                call_disable(light);
            }
        }
    }

    bool supports_constant_color() const override { return true; }

    void set_constant_color(bool enabled, uint32_t rgba8) override {
        use_const_color_ = enabled;
        const_color_ = rgba8;
    }

    uint32_t create_texture(uint32_t width, uint32_t height, FixedTexFormat format, uint32_t mip_count,
                            const void* data, size_t data_bytes, const FixedSamplerState& sampler) override {
        if (!width || !height)
            return 0;
        GLuint id = 0;
        call_gen_textures(1, &id);
        if (!id)
            return 0;
        select_tex_unit(0);
        if (cache_.should_bind_texture(0, GL_TEXTURE_2D, id))
            call_bind_texture(GL_TEXTURE_2D, id);
        call_pixel_storei(GL_UNPACK_ALIGNMENT, 1);
        if (id < 1024u)
            tex_sampler_bits_[id] = 0;
        apply_sampler_params(id, sampler);

        if (format == FixedTexFormat::pvr_rgb565_vq || format == FixedTexFormat::pvr_argb4444_vq ||
            format == FixedTexFormat::pvr_argb1555_vq) {
#if defined(SL_PLATFORM_DREAMCAST)
            const GLenum internal = format == FixedTexFormat::pvr_rgb565_vq     ? GL_COMPRESSED_RGB_565_VQ_TWID_KOS
                                    : format == FixedTexFormat::pvr_argb4444_vq ? GL_COMPRESSED_ARGB_4444_VQ_TWID_KOS
                                                                                : GL_COMPRESSED_ARGB_1555_VQ_TWID_KOS;
            glCompressedTexImage2D(GL_TEXTURE_2D, 0, internal, static_cast<GLsizei>(width),
                                   static_cast<GLsizei>(height), 0, static_cast<GLsizei>(data_bytes), data);
#else
            (void)data_bytes;
            call_delete_textures(1, &id);
            cache_.forget_texture(id);
            return 0;
#endif
        } else {
            GLint internal = GL_RGBA;
            GLenum fmt = GL_RGBA;
            GLenum type = GL_UNSIGNED_BYTE;
            uint32_t bpp = 4;
            switch (format) {
            case FixedTexFormat::rgba8:
                internal = GL_RGBA;
                fmt = GL_RGBA;
                type = GL_UNSIGNED_BYTE;
                bpp = 4;
                break;
            case FixedTexFormat::rgb565:
                internal = GL_RGB;
                fmt = GL_RGB;
                type = GL_UNSIGNED_SHORT_5_6_5;
                bpp = 2;
                break;
            case FixedTexFormat::rgba4444:
                internal = GL_RGBA;
                fmt = GL_RGBA;
                type = GL_UNSIGNED_SHORT_4_4_4_4;
                bpp = 2;
                break;
            case FixedTexFormat::rgb5a1:
                internal = GL_RGBA;
                fmt = GL_RGBA;
                type = GL_UNSIGNED_SHORT_5_5_5_1;
                bpp = 2;
                break;
            case FixedTexFormat::r8:
                internal = GL_LUMINANCE;
                fmt = GL_LUMINANCE;
                type = GL_UNSIGNED_BYTE;
                bpp = 1;
                break;
            case FixedTexFormat::rg8:
                internal = GL_LUMINANCE_ALPHA;
                fmt = GL_LUMINANCE_ALPHA;
                type = GL_UNSIGNED_BYTE;
                bpp = 2;
                break;
            default: break;
            }
            const auto* src = static_cast<const uint8_t*>(data);
            const uint32_t levels = std::max<uint32_t>(mip_count, 1u);
            size_t offset = 0;
#if defined(SL_PLATFORM_DREAMCAST)
            // GLdc does not implement a converter for GL_UNSIGNED_SHORT_5_5_5_1 (RGBA5551).
            // Convert RGBA5551 -> PowerVR2 native ARGB1555 (GL_BGRA + GL_UNSIGNED_SHORT_1_5_5_5_REV ->
            // GL_ARGB1555_TWID_KOS) and expand R8/RG8 to RGBA8 so every FixedTexFormat uploads cleanly without
            // GL_INVALID_VALUE. Also resample non-power-of-two or <8 textures to valid PowerVR2 dimensions (8..512 POT)
            // so UV [0..1] mapping remains intact without GLdc rejection, and adapt the texel cap to live PowerVR2 VRAM
            // so GLdc never hits its fatal defragmenter assert (GL/texture.c:114).
            GLint free_total_vram = -1;
            GLint free_contig_vram = -1;
            glGetIntegerv(GL_FREE_TEXTURE_MEMORY_KOS, &free_total_vram);
            glGetIntegerv(GL_FREE_CONTIGUOUS_TEXTURE_MEMORY_KOS, &free_contig_vram);
            const bool is_font_or_dynamic = (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8 || !data);
            // With full PowerVR2 VRAM dedicated to textures (~5 MiB), keep fonts/dynamic pages at full 256x256
            // (65536 texels) in linear GL_ARGB4444_KOS (in-place glTexSubImage2D, zero VRAM reallocation) and static
            // textures up to 512x256 (131072 texels), stepping down gently under VRAM pressure so GLdc never hits its
            // fatal defragmenter assert (GL/texture.c:114).
            uint32_t max_texels = is_font_or_dynamic ? 65536u : 131072u;
            if (!is_font_or_dynamic && free_total_vram >= 0 && free_total_vram < 2621440)
                max_texels = 65536u; // 128 KiB (256x256) below 2.5 MiB free VRAM
            if (!is_font_or_dynamic && free_total_vram >= 0 && free_total_vram < 1048576)
                max_texels = 16384u; // 32 KiB (128x128) below 1.0 MiB free VRAM
            if (!is_font_or_dynamic && free_total_vram >= 0 && free_total_vram < 393216)
                max_texels = 4096u; // 8 KiB (64x64) below 384 KiB free VRAM

            auto next_pvr_dim = [](uint32_t d) -> uint32_t {
                uint32_t p = 8;
                while (p < d && p < 512)
                    p <<= 1;
                return p > 512 ? 512u : p;
            };
            uint32_t pvr_w = next_pvr_dim(width);
            uint32_t pvr_h = next_pvr_dim(height);
            while (pvr_w * pvr_h > max_texels) {
                if (pvr_w >= pvr_h && pvr_w > 8u)
                    pvr_w >>= 1;
                else if (pvr_h > 8u)
                    pvr_h >>= 1;
                else
                    break;
            }
            // Ensure the texture fits in contiguous VRAM with margin before calling glTexImage2D so GLdc never
            // triggers its fatal defragmenter assert (GL/texture.c:114). Note: free_contig_vram == 0 means full!
            while (free_contig_vram >= 0 &&
                   (size_t{pvr_w} * pvr_h * 2u + 131072u) > static_cast<size_t>(free_contig_vram) &&
                   (pvr_w > 8u || pvr_h > 8u)) {
                if (pvr_w >= pvr_h && pvr_w > 8u)
                    pvr_w >>= 1;
                else if (pvr_h > 8u)
                    pvr_h >>= 1;
            }
            if ((free_contig_vram >= 0 &&
                 (size_t{pvr_w} * pvr_h * 2u + 65536u) > static_cast<size_t>(free_contig_vram)) ||
                (free_total_vram >= 0 &&
                 (size_t{pvr_w} * pvr_h * 2u + 98304u) > static_cast<size_t>(free_total_vram))) {
                call_delete_textures(1, &id);
                cache_.forget_texture(id);
                return 0;
            }
            const bool need_resize = (pvr_w != width || pvr_h != height);
            bool use_linear_4444 = false;

            if (format == FixedTexFormat::rgb565) {
                internal = GL_RGB565_TWID_KOS;
            } else if (format == FixedTexFormat::rgba4444) {
                internal = is_font_or_dynamic ? GL_ARGB4444_KOS : GL_ARGB4444_TWID_KOS;
                use_linear_4444 = is_font_or_dynamic;
            } else if (format == FixedTexFormat::rgb5a1) {
                internal = GL_ARGB1555_TWID_KOS;
                fmt = GL_BGRA;
                type = GL_UNSIGNED_SHORT_1_5_5_5_REV;
            } else if (format == FixedTexFormat::rgba8 || format == FixedTexFormat::r8 ||
                       format == FixedTexFormat::rg8) {
                internal = is_font_or_dynamic ? GL_ARGB4444_KOS : GL_ARGB4444_TWID_KOS;
                use_linear_4444 = is_font_or_dynamic;
                fmt = GL_RGBA;
                type = GL_UNSIGNED_SHORT_4_4_4_4;
            }
            if (id < 1024u) {
                dc_tex_linear_[id] = use_linear_4444 ? 1u : 0u;
                dc_tex_w_[id] = static_cast<uint16_t>(pvr_w);
                dc_tex_h_[id] = static_cast<uint16_t>(pvr_h);
            }
            const size_t level_bytes = size_t{width} * height * bpp;
            const void* level_ptr = src && level_bytes <= data_bytes ? src : nullptr;
            if (!level_ptr && use_linear_4444) {
                const size_t dst_count = size_t{pvr_w} * pvr_h;
                if (dc_tex16_scratch_.resize(dst_count)) {
                    std::memset(dc_tex16_scratch_.data(), 0, dst_count * sizeof(uint16_t));
                    level_ptr = dc_tex16_scratch_.data();
                }
            }
            const uint32_t step_x = need_resize ? ((width << 16) / pvr_w) : (1u << 16);
            const uint32_t step_y = need_resize ? ((height << 16) / pvr_h) : (1u << 16);
            if (level_ptr && (format == FixedTexFormat::rgb5a1 || format == FixedTexFormat::rgb565 ||
                              format == FixedTexFormat::rgba4444)) {
                const auto* s16 = static_cast<const uint16_t*>(level_ptr);
                if (need_resize || format == FixedTexFormat::rgb5a1) {
                    const size_t dst_count = size_t{pvr_w} * pvr_h;
                    if (dc_tex16_scratch_.resize(dst_count)) {
                        for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                            const uint32_t sy = need_resize ? (sy_fp >> 16) : y;
                            const uint16_t* srow = s16 + size_t{sy} * width;
                            uint16_t* drow = dc_tex16_scratch_.data() + size_t{y} * pvr_w;
                            if (format == FixedTexFormat::rgb5a1) {
                                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                                    const uint16_t px = srow[need_resize ? (sx_fp >> 16) : x];
                                    drow[x] = static_cast<uint16_t>((px >> 1) | ((px & 1u) << 15));
                                }
                            } else {
                                for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x)
                                    drow[x] = srow[sx_fp >> 16];
                            }
                        }
                        level_ptr = dc_tex16_scratch_.data();
                    }
                }
            } else if (level_ptr && (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8)) {
                const size_t dst_count = size_t{pvr_w} * pvr_h;
                if (dc_tex16_scratch_.resize(dst_count)) {
                    const auto* s8 = static_cast<const uint8_t*>(level_ptr);
                    for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                        const uint32_t sy = need_resize ? (sy_fp >> 16) : y;
                        uint16_t* drow = dc_tex16_scratch_.data() + size_t{y} * pvr_w;
                        for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                            const uint32_t sx = need_resize ? (sx_fp >> 16) : x;
                            const size_t si = size_t{sy} * width + sx;
                            const uint8_t l = (format == FixedTexFormat::r8 ? s8[si] : s8[si * 2u]) >> 4;
                            const uint8_t a = (format == FixedTexFormat::r8 ? 255u : s8[si * 2u + 1u]) >> 4;
                            drow[x] = static_cast<uint16_t>((l << 12) | (l << 8) | (l << 4) | a);
                        }
                    }
                    level_ptr = dc_tex16_scratch_.data();
                }
            } else if (level_ptr && format == FixedTexFormat::rgba8) {
                const size_t dst_count = size_t{pvr_w} * pvr_h;
                if (dc_tex16_scratch_.resize(dst_count)) {
                    const auto* s8 = static_cast<const uint8_t*>(level_ptr);
                    bool has_alpha = false;
                    bool has_partial = false;
                    for (uint32_t y = 0, sy_fp = 0; y < pvr_h && !has_partial; ++y, sy_fp += step_y) {
                        const uint8_t* srow = s8 + size_t{need_resize ? (sy_fp >> 16) : y} * width * 4u;
                        for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                            const uint8_t a = srow[size_t{need_resize ? (sx_fp >> 16) : x} * 4u + 3u];
                            if (a < 255u) {
                                has_alpha = true;
                                if (a > 0u) {
                                    has_partial = true;
                                    break;
                                }
                            }
                        }
                    }
                    if (!has_alpha) {
                        internal = GL_RGB565_TWID_KOS;
                        fmt = GL_RGB;
                        type = GL_UNSIGNED_SHORT_5_6_5;
                    } else if (!has_partial) {
                        internal = GL_ARGB1555_TWID_KOS;
                        fmt = GL_BGRA;
                        type = GL_UNSIGNED_SHORT_1_5_5_5_REV;
                    }
                    for (uint32_t y = 0, sy_fp = 0; y < pvr_h; ++y, sy_fp += step_y) {
                        const uint32_t sy = need_resize ? (sy_fp >> 16) : y;
                        const uint8_t* srow = s8 + size_t{sy} * width * 4u;
                        uint16_t* drow = dc_tex16_scratch_.data() + size_t{y} * pvr_w;
                        if (!has_alpha) {
                            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                                const size_t si = size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                                drow[x] = static_cast<uint16_t>(((srow[si] >> 3) << 11) | ((srow[si + 1u] >> 2) << 5) |
                                                                (srow[si + 2u] >> 3));
                            }
                        } else if (!has_partial) {
                            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                                const size_t si = size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                                drow[x] = static_cast<uint16_t>((srow[si + 3u] >= 128u ? 0x8000u : 0u) |
                                                                ((srow[si] >> 3) << 10) | ((srow[si + 1u] >> 3) << 5) |
                                                                (srow[si + 2u] >> 3));
                            }
                        } else {
                            for (uint32_t x = 0, sx_fp = 0; x < pvr_w; ++x, sx_fp += step_x) {
                                const size_t si = size_t{need_resize ? (sx_fp >> 16) : x} * 4u;
                                drow[x] =
                                    static_cast<uint16_t>(((srow[si] & 0xF0u) << 8) | ((srow[si + 1u] & 0xF0u) << 4) |
                                                          (srow[si + 2u] & 0xF0u) | (srow[si + 3u] >> 4));
                            }
                        }
                    }
                    level_ptr = dc_tex16_scratch_.data();
                }
            }
            call_tex_image_2d(GL_TEXTURE_2D, 0, internal, static_cast<GLsizei>(pvr_w), static_cast<GLsizei>(pvr_h), 0,
                              fmt, type, level_ptr);
            if (dc_tex16_scratch_.capacity() > 65536u)
                Vector<uint16_t>{}.swap(dc_tex16_scratch_);
            (void)levels;
            (void)offset;
#else
            for (uint32_t lvl = 0; lvl < levels; ++lvl) {
                const uint32_t lw = std::max<uint32_t>(1u, width >> lvl);
                const uint32_t lh = std::max<uint32_t>(1u, height >> lvl);
                const size_t level_bytes = size_t{lw} * lh * bpp;
                const void* level_ptr = src && offset + level_bytes <= data_bytes ? src + offset : nullptr;
                call_tex_image_2d(GL_TEXTURE_2D, static_cast<GLint>(lvl), internal, static_cast<GLsizei>(lw),
                                  static_cast<GLsizei>(lh), 0, fmt, type, level_ptr);
                offset += level_bytes;
            }
#endif
        }
        return id;
    }

    void update_texture(uint32_t handle, uint32_t x, uint32_t y, uint32_t width, uint32_t height, FixedTexFormat format,
                        const void* data) override {
        if (!handle || !data || !width || !height)
            return;
        select_tex_unit(0);
        if (cache_.should_bind_texture(0, GL_TEXTURE_2D, handle))
            call_bind_texture(GL_TEXTURE_2D, handle);
        call_pixel_storei(GL_UNPACK_ALIGNMENT, 1);
        GLenum fmt = GL_RGBA;
        GLenum type = GL_UNSIGNED_BYTE;
        switch (format) {
        case FixedTexFormat::rgb565:
            fmt = GL_RGB;
            type = GL_UNSIGNED_SHORT_5_6_5;
            break;
        case FixedTexFormat::rgba4444:
            fmt = GL_RGBA;
            type = GL_UNSIGNED_SHORT_4_4_4_4;
            break;
        case FixedTexFormat::rgb5a1:
            fmt = GL_RGBA;
            type = GL_UNSIGNED_SHORT_5_5_5_1;
            break;
        case FixedTexFormat::r8:
            fmt = GL_LUMINANCE;
            type = GL_UNSIGNED_BYTE;
            break;
        case FixedTexFormat::rg8:
            fmt = GL_LUMINANCE_ALPHA;
            type = GL_UNSIGNED_BYTE;
            break;
        default: break;
        }
        const void* upload_data = data;
#if defined(SL_PLATFORM_DREAMCAST)
        // On GLdc, full-texture dynamic updates (e.g. PSO menu font pages) must re-upload via glTexImage2D so the
        // PowerVR2 twiddling and POT dimensions stay exact (glTexSubImage2D on twiddled textures corrupts glyph
        // layout).
        auto next_pvr_dim = [](uint32_t d) -> uint32_t {
            uint32_t p = 8;
            while (p < d && p < 512)
                p <<= 1;
            return p > 512 ? 512u : p;
        };
        uint32_t pvr_w = next_pvr_dim(width);
        uint32_t pvr_h = next_pvr_dim(height);
        // Match create_texture()'s dynamic/font cap (<= 65536 texels = full 256x256) so dynamic font atlases stay
        // crisp.
        while (pvr_w * pvr_h > 65536u) {
            if (pvr_w >= pvr_h && pvr_w > 8u)
                pvr_w >>= 1;
            else if (pvr_h > 8u)
                pvr_h >>= 1;
            else
                break;
        }
        const bool need_resize = (pvr_w != width || pvr_h != height);
        GLint internal = GL_ARGB4444_TWID_KOS;
        if (format == FixedTexFormat::rgb565) {
            internal = GL_RGB565_TWID_KOS;
        } else if (format == FixedTexFormat::rgb5a1) {
            internal = GL_ARGB1555_TWID_KOS;
            fmt = GL_BGRA;
            type = GL_UNSIGNED_SHORT_1_5_5_5_REV;
        } else if (format == FixedTexFormat::rgba8 || format == FixedTexFormat::r8 || format == FixedTexFormat::rg8) {
            internal = GL_ARGB4444_TWID_KOS;
            fmt = GL_RGBA;
            type = GL_UNSIGNED_SHORT_4_4_4_4;
        }
        const uint32_t step_x = need_resize ? ((width << 16) / pvr_w) : (1u << 16);
        const uint32_t step_y = need_resize ? ((height << 16) / pvr_h) : (1u << 16);
        if (format == FixedTexFormat::rgb5a1 ||
            (need_resize && (format == FixedTexFormat::rgb565 || format == FixedTexFormat::rgba4444))) {
            const size_t count = size_t{pvr_w} * pvr_h;
            if (dc_tex16_scratch_.resize(count)) {
                const auto* s16 = static_cast<const uint16_t*>(data);
                for (uint32_t py = 0, sy_fp = 0; py < pvr_h; ++py, sy_fp += step_y) {
                    const uint32_t sy = need_resize ? (sy_fp >> 16) : py;
                    const uint16_t* srow = s16 + size_t{sy} * width;
                    uint16_t* drow = dc_tex16_scratch_.data() + size_t{py} * pvr_w;
                    if (format == FixedTexFormat::rgb5a1) {
                        for (uint32_t px_i = 0, sx_fp = 0; px_i < pvr_w; ++px_i, sx_fp += step_x) {
                            const uint16_t px = srow[need_resize ? (sx_fp >> 16) : px_i];
                            drow[px_i] = static_cast<uint16_t>((px >> 1) | ((px & 1u) << 15));
                        }
                    } else {
                        for (uint32_t px_i = 0, sx_fp = 0; px_i < pvr_w; ++px_i, sx_fp += step_x)
                            drow[px_i] = srow[sx_fp >> 16];
                    }
                }
                upload_data = dc_tex16_scratch_.data();
            }
        } else if (format == FixedTexFormat::r8 || format == FixedTexFormat::rg8) {
            const size_t count = size_t{pvr_w} * pvr_h;
            if (dc_tex16_scratch_.resize(count)) {
                const auto* s8 = static_cast<const uint8_t*>(data);
                for (uint32_t py = 0, sy_fp = 0; py < pvr_h; ++py, sy_fp += step_y) {
                    const uint32_t sy = need_resize ? (sy_fp >> 16) : py;
                    uint16_t* drow = dc_tex16_scratch_.data() + size_t{py} * pvr_w;
                    for (uint32_t px_i = 0, sx_fp = 0; px_i < pvr_w; ++px_i, sx_fp += step_x) {
                        const size_t si = size_t{sy} * width + (need_resize ? (sx_fp >> 16) : px_i);
                        const uint8_t l = (format == FixedTexFormat::r8 ? s8[si] : s8[si * 2u]) >> 4;
                        const uint8_t a = (format == FixedTexFormat::r8 ? 255u : s8[si * 2u + 1u]) >> 4;
                        drow[px_i] = static_cast<uint16_t>((l << 12) | (l << 8) | (l << 4) | a);
                    }
                }
                upload_data = dc_tex16_scratch_.data();
            }
        } else if (format == FixedTexFormat::rgba8) {
            const size_t count = size_t{pvr_w} * pvr_h;
            if (dc_tex16_scratch_.resize(count)) {
                const auto* s8 = static_cast<const uint8_t*>(data);
                for (uint32_t py = 0, sy_fp = 0; py < pvr_h; ++py, sy_fp += step_y) {
                    const uint32_t sy = need_resize ? (sy_fp >> 16) : py;
                    const uint8_t* srow = s8 + size_t{sy} * width * 4u;
                    uint16_t* drow = dc_tex16_scratch_.data() + size_t{py} * pvr_w;
                    for (uint32_t px_i = 0, sx_fp = 0; px_i < pvr_w; ++px_i, sx_fp += step_x) {
                        const size_t si = size_t{need_resize ? (sx_fp >> 16) : px_i} * 4u;
                        drow[px_i] = static_cast<uint16_t>(((srow[si] & 0xF0u) << 8) | ((srow[si + 1u] & 0xF0u) << 4) |
                                                           (srow[si + 2u] & 0xF0u) | (srow[si + 3u] >> 4));
                    }
                }
                upload_data = dc_tex16_scratch_.data();
            }
        }
        const bool is_linear = handle < 1024u && dc_tex_linear_[handle] != 0;
        const bool same_dims = handle < 1024u && dc_tex_w_[handle] == pvr_w && dc_tex_h_[handle] == pvr_h;
        if (is_linear && same_dims && !need_resize && x + width <= pvr_w && y + height <= pvr_h) {
            // Linear GL_ARGB4444_KOS font/dynamic textures update in-place via glTexSubImage2D with zero VRAM
            // reallocation, preventing GLdc fragmentation and GL/texture.c:114 asserts.
            call_tex_sub_image_2d(GL_TEXTURE_2D, 0, static_cast<GLint>(x), static_cast<GLint>(y),
                                  static_cast<GLsizei>(width), static_cast<GLsizei>(height), fmt, type, upload_data);
        } else if (x == 0 && y == 0) {
            if (need_resize && upload_data == data)
                return;
            GLint free_contig_vram = -1;
            GLint free_total_vram = -1;
            glGetIntegerv(GL_FREE_CONTIGUOUS_TEXTURE_MEMORY_KOS, &free_contig_vram);
            glGetIntegerv(GL_FREE_TEXTURE_MEMORY_KOS, &free_total_vram);
            const size_t need_bytes = size_t{pvr_w} * pvr_h * 2u;
            if ((free_contig_vram >= 0 && need_bytes + 65536u > static_cast<size_t>(free_contig_vram)) ||
                (free_total_vram >= 0 && need_bytes + 98304u > static_cast<size_t>(free_total_vram)))
                return;
            if (is_linear)
                internal = GL_ARGB4444_KOS;
            call_tex_image_2d(GL_TEXTURE_2D, 0, internal, static_cast<GLsizei>(pvr_w), static_cast<GLsizei>(pvr_h), 0,
                              fmt, type, upload_data);
            if (handle < 1024u) {
                dc_tex_w_[handle] = static_cast<uint16_t>(pvr_w);
                dc_tex_h_[handle] = static_cast<uint16_t>(pvr_h);
            }
        } else if (same_dims && x + width <= pvr_w && y + height <= pvr_h) {
            call_tex_sub_image_2d(GL_TEXTURE_2D, 0, static_cast<GLint>(x), static_cast<GLint>(y),
                                  static_cast<GLsizei>(width), static_cast<GLsizei>(height), fmt, type, upload_data);
        }
        if (dc_tex16_scratch_.capacity() > 16384u)
            Vector<uint16_t>{}.swap(dc_tex16_scratch_);
#else
        call_tex_sub_image_2d(GL_TEXTURE_2D, 0, static_cast<GLint>(x), static_cast<GLint>(y),
                              static_cast<GLsizei>(width), static_cast<GLsizei>(height), fmt, type, upload_data);
#endif
    }

    void destroy_texture(uint32_t handle) override {
        if (!handle)
            return;
        const GLuint id = handle;
        call_delete_textures(1, &id);
        cache_.forget_texture(handle);
        if (handle < 1024u) {
            tex_sampler_bits_[handle] = 0;
#if defined(SL_PLATFORM_DREAMCAST)
            dc_tex_linear_[handle] = 0;
            dc_tex_w_[handle] = 0;
            dc_tex_h_[handle] = 0;
#endif
        }
    }

    void bind_texture(uint32_t unit, uint32_t handle, const FixedSamplerState* sampler, FixedTexEnv env) override {
        if (unit >= caps_.max_texture_units)
            return;
        select_tex_unit(unit);
        const bool enable = handle != 0;
        if (cache_.should_set_tex2d(unit, enable)) {
            if (enable)
                call_enable(GL_TEXTURE_2D);
            else
                call_disable(GL_TEXTURE_2D);
        }
        if (!enable)
            return;
        if (cache_.should_bind_texture(unit, GL_TEXTURE_2D, handle))
            call_bind_texture(GL_TEXTURE_2D, handle);
        if (sampler)
            apply_sampler_params(handle, *sampler);
        const GLenum mode = gl_tex_env(env);
        if (cache_.should_set_tex_env(unit, mode))
            call_tex_envi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, static_cast<GLint>(mode));
    }

    void draw_arrays(Primitive primitive, const FixedVertex* vertices, const float* normals,
                     uint32_t vertex_count) override {
        if (!vertices || !vertex_count)
            return;
        bind_vertex_arrays(vertices, normals);
        call_draw_arrays(gl_primitive(primitive), 0, static_cast<GLsizei>(vertex_count));
    }

    void draw_indexed_u16(Primitive primitive, const FixedVertex* vertices, const float* normals, uint32_t vertex_count,
                          const uint16_t* indices, uint32_t index_count) override {
        (void)vertex_count;
        if (!vertices || !indices || !index_count)
            return;
        bind_vertex_arrays(vertices, normals);
        call_draw_elements(gl_primitive(primitive), static_cast<GLsizei>(index_count), GL_UNSIGNED_SHORT, indices);
    }

    void draw_indexed_u32(Primitive primitive, const FixedVertex* vertices, const float* normals, uint32_t vertex_count,
                          const uint32_t* indices, uint32_t index_count) override {
        (void)vertex_count;
        if (!vertices || !indices || !index_count)
            return;
        bind_vertex_arrays(vertices, normals);
#if defined(SL_PLATFORM_DREAMCAST) || defined(SL_PLATFORM_PSP)
        // PowerVR2 / GLdc prefer 16-bit indices; convert u32 -> u16 when vertex_count fits in uint16_t.
        if (vertex_count <= 65536u && dc_idx16_scratch_.resize(index_count)) {
            for (uint32_t i = 0; i < index_count; ++i)
                dc_idx16_scratch_[i] = static_cast<uint16_t>(indices[i]);
            call_draw_elements(gl_primitive(primitive), static_cast<GLsizei>(index_count), GL_UNSIGNED_SHORT,
                               dc_idx16_scratch_.data());
        } else {
            call_draw_elements(gl_primitive(primitive), static_cast<GLsizei>(index_count), GL_UNSIGNED_INT, indices);
        }
#else
        call_draw_elements(gl_primitive(primitive), static_cast<GLsizei>(index_count), GL_UNSIGNED_INT, indices);
#endif
    }

    uint64_t state_changes_avoided() const override { return cache_.avoided; }
    uint64_t state_changes_issued() const override { return cache_.issued; }

  private:
    void shutdown() {
        if (!initialized_)
            return;
#if defined(SL_GL1_SDL3)
        if (gl_ctx_) {
            SDL_GL_DestroyContext(gl_ctx_);
            gl_ctx_ = nullptr;
        }
        if (dummy_window_) {
            SDL_DestroyWindow(dummy_window_);
            dummy_window_ = nullptr;
        }
        active_window_ = nullptr;
        if (owns_sdl_video_) {
            SDL_QuitSubSystem(SDL_INIT_VIDEO);
            owns_sdl_video_ = false;
        }
#elif defined(SL_PLATFORM_VITA)
        vglEnd();
#endif
        initialized_ = false;
    }

    void select_tex_unit(uint32_t unit) {
        if (!cache_.should_set_active_tex_unit(unit))
            return;
#if defined(SL_GL1_SDL3)
        if (gl_.active_texture)
            gl_.active_texture(static_cast<GLenum>(GL_TEXTURE0 + unit));
#elif defined(SL_GL1_DIRECT) && !defined(SL_PLATFORM_PS2)
        if (unit > 0)
            glActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
        else if (caps_.max_texture_units > 1)
            glActiveTexture(GL_TEXTURE0);
#endif
    }

    static uint8_t pack_sampler_bits(const FixedSamplerState& s) {
        return static_cast<uint8_t>(0x80u | ((static_cast<uint8_t>(s.wrap_u) & 3u) << 5) |
                                    ((static_cast<uint8_t>(s.wrap_v) & 3u) << 3) |
                                    ((s.min_filter == Filter::nearest ? 0u : 1u) << 2) |
                                    ((s.mag_filter == Filter::nearest ? 0u : 1u) << 1) | (s.mipmaps ? 1u : 0u));
    }

    void apply_sampler_params(uint32_t handle, const FixedSamplerState& s) {
        const uint8_t bits = pack_sampler_bits(s);
        if (handle < 1024u && tex_sampler_bits_[handle] == bits) {
            cache_.avoided += 4;
            return;
        }
        if (handle < 1024u)
            tex_sampler_bits_[handle] = bits;
        cache_.issued += 4;
        call_tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, static_cast<GLint>(gl_wrap(s.wrap_u)));
        call_tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, static_cast<GLint>(gl_wrap(s.wrap_v)));
#if defined(SL_PLATFORM_DREAMCAST)
        const GLint min_f = s.min_filter == Filter::nearest ? GL_NEAREST : GL_LINEAR;
#else
        const GLint min_f =
            s.mipmaps ? (s.min_filter == Filter::nearest ? GL_NEAREST_MIPMAP_NEAREST : GL_LINEAR_MIPMAP_LINEAR)
                      : (s.min_filter == Filter::nearest ? GL_NEAREST : GL_LINEAR);
#endif
        const GLint mag_f = s.mag_filter == Filter::nearest ? GL_NEAREST : GL_LINEAR;
        call_tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min_f);
        call_tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag_f);
    }

    void bind_vertex_arrays(const FixedVertex* vertices, const float* normals) {
        if (!client_arrays_valid_) {
            call_enable_client_state(GL_VERTEX_ARRAY);
            client_ca_enabled_ = use_const_color_;            // force initial sync below
            client_ta_enabled_[0] = !cache_.tex2d_enabled[0]; // force initial sync below
            client_ta_enabled_[1] = true;                     // force initial disable unless needed
            client_na_enabled_ = !(normals && cache_.lighting_enabled);
            client_tex_unit_ = UINT32_MAX;
            client_arrays_valid_ = true;
        }
        call_vertex_pointer(3, GL_FLOAT, sizeof(FixedVertex), &vertices[0].x);
        const bool want_ca = !use_const_color_;
        if (want_ca != client_ca_enabled_) {
            if (want_ca)
                call_enable_client_state(GL_COLOR_ARRAY);
            else
                call_disable_client_state(GL_COLOR_ARRAY);
            client_ca_enabled_ = want_ca;
        }
        if (want_ca) {
            call_color_pointer(4, GL_UNSIGNED_BYTE, sizeof(FixedVertex), &vertices[0].color);
        } else if (!const_color_applied_ || last_const_color_ != const_color_) {
            call_color4ub(static_cast<GLubyte>(const_color_ & 0xFFu), static_cast<GLubyte>((const_color_ >> 8) & 0xFFu),
                          static_cast<GLubyte>((const_color_ >> 16) & 0xFFu),
                          static_cast<GLubyte>((const_color_ >> 24) & 0xFFu));
            last_const_color_ = const_color_;
            const_color_applied_ = true;
        }
        const bool want_t0 = cache_.tex2d_enabled[0];
        if (want_t0 != client_ta_enabled_[0]) {
            select_client_tex_unit(0);
            if (want_t0)
                call_enable_client_state(GL_TEXTURE_COORD_ARRAY);
            else
                call_disable_client_state(GL_TEXTURE_COORD_ARRAY);
            client_ta_enabled_[0] = want_t0;
        }
        if (want_t0) {
            select_client_tex_unit(0);
            call_tex_coord_pointer(2, GL_FLOAT, sizeof(FixedVertex), &vertices[0].u);
        }
        if (caps_.max_texture_units > 1) {
            const bool want_t1 = cache_.tex2d_enabled[1];
            if (want_t1 != client_ta_enabled_[1]) {
                select_client_tex_unit(1);
                if (want_t1)
                    call_enable_client_state(GL_TEXTURE_COORD_ARRAY);
                else
                    call_disable_client_state(GL_TEXTURE_COORD_ARRAY);
                client_ta_enabled_[1] = want_t1;
            }
            if (want_t1) {
                select_client_tex_unit(1);
                call_tex_coord_pointer(2, GL_FLOAT, sizeof(FixedVertex), &vertices[0].u1);
            }
        }
        const bool want_n = normals != nullptr && cache_.lighting_enabled;
        if (want_n != client_na_enabled_) {
            if (want_n)
                call_enable_client_state(GL_NORMAL_ARRAY);
            else
                call_disable_client_state(GL_NORMAL_ARRAY);
            client_na_enabled_ = want_n;
        }
        if (want_n)
            call_normal_pointer(GL_FLOAT, 12, normals);
    }

    void select_client_tex_unit(uint32_t unit) {
        if (client_tex_unit_ == unit)
            return;
        client_tex_unit_ = unit;
#if defined(SL_GL1_SDL3)
        if (gl_.client_active_texture)
            gl_.client_active_texture(static_cast<GLenum>(GL_TEXTURE0 + unit));
#elif defined(SL_GL1_DIRECT) && !defined(SL_PLATFORM_PS2)
        if (caps_.max_texture_units > 1)
            glClientActiveTexture(static_cast<GLenum>(GL_TEXTURE0 + unit));
#else
        (void)unit;
#endif
    }

    // Thin call forwarders bridging direct console GL 1.x symbols and SDL3 dynamic GL 1.x procs.
#if defined(SL_GL1_SDL3)
    void call_enable(GLenum c) { gl_.enable(c); }
    void call_disable(GLenum c) { gl_.disable(c); }
    void call_viewport(GLint x, GLint y, GLsizei w, GLsizei h) { gl_.viewport(x, y, w, h); }
    void call_scissor(GLint x, GLint y, GLsizei w, GLsizei h) { gl_.scissor(x, y, w, h); }
    void call_clear_color(float r, float g, float b, float a) { gl_.clear_color(r, g, b, a); }
    void call_clear_depth(float d) { gl_.clear_depth(d); }
    void call_clear(GLbitfield m) { gl_.clear(m); }
    void call_cull_face(GLenum m) { gl_.cull_face(m); }
    void call_front_face(GLenum f) { gl_.front_face(f); }
    void call_depth_func(GLenum f) { gl_.depth_func(f); }
    void call_depth_mask(GLboolean m) { gl_.depth_mask(m); }
    void call_blend_func(GLenum sr, GLenum dr, GLenum sa, GLenum da) {
        if (gl_.blend_func_separate && (sr != sa || dr != da))
            gl_.blend_func_separate(sr, dr, sa, da);
        else
            gl_.blend_func(sr, dr);
    }
    void call_blend_equation(GLenum eq) {
        if (gl_.blend_equation)
            gl_.blend_equation(eq);
    }
    void call_alpha_func(GLenum f, float r) { gl_.alpha_func(f, r); }
    void call_color_mask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { gl_.color_mask(r, g, b, a); }
    void call_polygon_offset(float s, float c) { gl_.polygon_offset(s, c); }
    void call_matrix_mode(GLenum m) { gl_.matrix_mode(m); }
    void call_load_matrixf(const float* m) { gl_.load_matrixf(m); }
    void call_fogi(GLenum p, GLint v) { gl_.fogi(p, v); }
    void call_fogf(GLenum p, float v) { gl_.fogf(p, v); }
    void call_fogfv(GLenum p, const float* v) { gl_.fogfv(p, v); }
    void call_light_modelfv(GLenum p, const float* v) { gl_.light_modelfv(p, v); }
    void call_lightfv(GLenum l, GLenum p, const float* v) { gl_.lightfv(l, p, v); }
    void call_lightf(GLenum l, GLenum p, float v) { gl_.lightf(l, p, v); }
    void call_gen_textures(GLsizei n, GLuint* t) { gl_.gen_textures(n, t); }
    void call_delete_textures(GLsizei n, const GLuint* t) { gl_.delete_textures(n, t); }
    void call_bind_texture(GLenum tgt, GLuint t) { gl_.bind_texture(tgt, t); }
    void call_pixel_storei(GLenum p, GLint v) { gl_.pixel_storei(p, v); }
    void call_tex_parameteri(GLenum tgt, GLenum p, GLint v) { gl_.tex_parameteri(tgt, p, v); }
    void call_tex_image_2d(GLenum tgt, GLint lvl, GLint internal, GLsizei w, GLsizei h, GLint b, GLenum fmt,
                           GLenum type, const void* d) {
        gl_.tex_image_2d(tgt, lvl, internal, w, h, b, fmt, type, d);
    }
    void call_tex_sub_image_2d(GLenum tgt, GLint lvl, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type,
                               const void* d) {
        gl_.tex_sub_image_2d(tgt, lvl, x, y, w, h, fmt, type, d);
    }
    void call_tex_envi(GLenum tgt, GLenum p, GLint v) { gl_.tex_envi(tgt, p, v); }
    void call_enable_client_state(GLenum a) { gl_.enable_client_state(a); }
    void call_disable_client_state(GLenum a) { gl_.disable_client_state(a); }
    void call_vertex_pointer(GLint sz, GLenum t, GLsizei s, const void* p) { gl_.vertex_pointer(sz, t, s, p); }
    void call_normal_pointer(GLenum t, GLsizei s, const void* p) { gl_.normal_pointer(t, s, p); }
    void call_tex_coord_pointer(GLint sz, GLenum t, GLsizei s, const void* p) { gl_.tex_coord_pointer(sz, t, s, p); }
    void call_color_pointer(GLint sz, GLenum t, GLsizei s, const void* p) { gl_.color_pointer(sz, t, s, p); }
    void call_color4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { gl_.color4ub(r, g, b, a); }
    void call_draw_arrays(GLenum m, GLint f, GLsizei c) { gl_.draw_arrays(m, f, c); }
    void call_draw_elements(GLenum m, GLsizei c, GLenum t, const void* i) { gl_.draw_elements(m, c, t, i); }
#else
    void call_enable(GLenum c) { glEnable(c); }
    void call_disable(GLenum c) { glDisable(c); }
    void call_viewport(GLint x, GLint y, GLsizei w, GLsizei h) { glViewport(x, y, w, h); }
    void call_scissor(GLint x, GLint y, GLsizei w, GLsizei h) { glScissor(x, y, w, h); }
    void call_clear_color(float r, float g, float b, float a) { glClearColor(r, g, b, a); }
    void call_clear_depth(float d) { glClearDepth(d); }
    void call_clear(GLbitfield m) { glClear(m); }
    void call_cull_face(GLenum m) { glCullFace(m); }
    void call_front_face(GLenum f) { glFrontFace(f); }
    void call_depth_func(GLenum f) { glDepthFunc(f); }
    void call_depth_mask(GLboolean m) { glDepthMask(m); }
    void call_blend_func(GLenum sr, GLenum dr, GLenum sa, GLenum da) {
        (void)sa;
        (void)da;
        glBlendFunc(sr, dr);
    }
    void call_blend_equation(GLenum eq) { (void)eq; }
    void call_alpha_func(GLenum f, float r) { glAlphaFunc(f, r); }
    void call_color_mask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { glColorMask(r, g, b, a); }
    void call_polygon_offset(float s, float c) { glPolygonOffset(s, c); }
    void call_matrix_mode(GLenum m) { glMatrixMode(m); }
    void call_load_matrixf(const float* m) { glLoadMatrixf(m); }
    void call_fogi(GLenum p, GLint v) { glFogi(p, v); }
    void call_fogf(GLenum p, float v) { glFogf(p, v); }
    void call_fogfv(GLenum p, const float* v) { glFogfv(p, v); }
    void call_light_modelfv(GLenum p, const float* v) { glLightModelfv(p, v); }
    void call_lightfv(GLenum l, GLenum p, const float* v) { glLightfv(l, p, v); }
    void call_lightf(GLenum l, GLenum p, float v) { glLightf(l, p, v); }
    void call_gen_textures(GLsizei n, GLuint* t) { glGenTextures(n, t); }
    void call_delete_textures(GLsizei n, const GLuint* t) { glDeleteTextures(n, const_cast<GLuint*>(t)); }
    void call_bind_texture(GLenum tgt, GLuint t) { glBindTexture(tgt, t); }
    void call_pixel_storei(GLenum p, GLint v) { glPixelStorei(p, v); }
    void call_tex_parameteri(GLenum tgt, GLenum p, GLint v) { glTexParameteri(tgt, p, v); }
    void call_tex_image_2d(GLenum tgt, GLint lvl, GLint internal, GLsizei w, GLsizei h, GLint b, GLenum fmt,
                           GLenum type, const void* d) {
        glTexImage2D(tgt, lvl, internal, w, h, b, fmt, type, d);
    }
    void call_tex_sub_image_2d(GLenum tgt, GLint lvl, GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type,
                               const void* d) {
        glTexSubImage2D(tgt, lvl, x, y, w, h, fmt, type, d);
    }
    void call_tex_envi(GLenum tgt, GLenum p, GLint v) { glTexEnvi(tgt, p, v); }
    void call_enable_client_state(GLenum a) { glEnableClientState(a); }
    void call_disable_client_state(GLenum a) { glDisableClientState(a); }
    void call_vertex_pointer(GLint sz, GLenum t, GLsizei s, const void* p) { glVertexPointer(sz, t, s, p); }
    void call_normal_pointer(GLenum t, GLsizei s, const void* p) { glNormalPointer(t, s, p); }
    void call_tex_coord_pointer(GLint sz, GLenum t, GLsizei s, const void* p) { glTexCoordPointer(sz, t, s, p); }
    void call_color_pointer(GLint sz, GLenum t, GLsizei s, const void* p) { glColorPointer(sz, t, s, p); }
    void call_color4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { glColor4ub(r, g, b, a); }
    void call_draw_arrays(GLenum m, GLint f, GLsizei c) { glDrawArrays(m, f, c); }
    void call_draw_elements(GLenum m, GLsizei c, GLenum t, const void* i) { glDrawElements(m, c, t, i); }
#endif

    FixedCaps caps_{};
    GlStateCache cache_{};
    uint32_t samples_ = 1;
    bool initialized_ = false;
    bool client_arrays_valid_ = false;
    bool client_ca_enabled_ = false;
    bool use_const_color_ = false;
    bool const_color_applied_ = false;
    uint32_t const_color_ = 0xFFFFFFFFu;
    uint32_t last_const_color_ = 0xFFFFFFFFu;
    bool fog_params_valid_ = false;
    FixedFogState last_fog_{};
    bool lighting_params_valid_ = false;
    FixedLightingState last_lighting_{};
    bool client_ta_enabled_[2] = {false, false};
    bool client_na_enabled_ = false;
    uint32_t client_tex_unit_ = UINT32_MAX;
    uint8_t tex_sampler_bits_[1024] = {};
#if defined(SL_PLATFORM_DREAMCAST)
    uint8_t dc_tex_linear_[1024] = {};
    uint16_t dc_tex_w_[1024] = {};
    uint16_t dc_tex_h_[1024] = {};
#endif
#if defined(SL_PLATFORM_DREAMCAST) || defined(SL_PLATFORM_PSP)
    Vector<uint16_t> dc_tex16_scratch_;
    Vector<uint16_t> dc_idx16_scratch_;
#endif
#if defined(SL_GL1_SDL3)
    Gl1Procs gl_{};
    SDL_Window* dummy_window_ = nullptr;
    SDL_Window* active_window_ = nullptr;
    SDL_GLContext gl_ctx_ = nullptr;
    bool owns_sdl_video_ = false;
#endif
};

#endif // SL_GL1_DIRECT || SL_GL1_SDL3

} // namespace

bool has_gl1_driver() {
#if defined(SL_GL1_DIRECT) || defined(SL_GL1_SDL3)
    return true;
#else
    return false;
#endif
}

sl_result create_gl1_driver(const FixedDriverDesc& desc, FixedDriver** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
#if defined(SL_GL1_DIRECT) || defined(SL_GL1_SDL3)
    Gl1Driver* driver = mem_new<Gl1Driver>();
    if (!driver)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result res = driver->init(desc);
    if (res != SL_OK) {
        mem_delete(driver);
        return res;
    }
    *out = driver;
    return SL_OK;
#else
    (void)desc;
    SL_ERROR(log_module, "no OpenGL 1.2 fixed-function driver is built into this configuration");
    return SL_ERROR_UNSUPPORTED;
#endif
}

} // namespace sonar::gpu
