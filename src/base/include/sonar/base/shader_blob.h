// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled shaders embedded in a program. sonar_add_shaders (cmake/SonarShaders.cmake) compiles each HLSL shader
   to every enabled format at build time and generates a library of these sets, which the RHI creates GPU shaders
   from. Plain data: every pointer refers to static storage and nothing is freed. */
#ifndef SONAR_BASE_SHADER_BLOB_H
#define SONAR_BASE_SHADER_BLOB_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

typedef enum sl_shader_blob_stage {
    SL_SHADER_BLOB_VERTEX = 0,
    SL_SHADER_BLOB_FRAGMENT = 1,
    SL_SHADER_BLOB_COMPUTE = 2 /* SPIR-V, DXIL and MSL only: GLSL 330 and ESSL 300 have no compute */
} sl_shader_blob_stage;

typedef enum sl_shader_blob_format {
    SL_SHADER_BLOB_SPIRV = 0, /* SPIR-V 1.0 for Vulkan 1.0; little-endian 32-bit words, 4-byte aligned */
    SL_SHADER_BLOB_DXIL = 1,  /* DXIL, shader model 6.0, for D3D12 */
    SL_SHADER_BLOB_MSL = 2,   /* Metal Shading Language 2.1 source */
    SL_SHADER_BLOB_GLSL = 3,  /* GLSL 330 source, for GL 3.3 core; a gather needs GL_ARB_texture_gather */
    SL_SHADER_BLOB_ESSL = 4,  /* GLSL ES 300 source, for GLES 3.0; 310 for early fragment tests, a sample mask or a
                                 gather */
    SL_SHADER_BLOB_FORMAT_COUNT = 5
} sl_shader_blob_format;

/* What one shader stage binds, counted the way SDL_GPUShaderCreateInfo and SDL_GPUComputePipelineCreateInfo count
   it. Slots are numbered from 0 in each kind. The HLSL declares them in SDL_GPU's registers: vertex shaders use
   t[n] and s[n] in space0 and b[n] in space1; fragment shaders use space2 and space3; compute shaders use t[n] and
   s[n] in space0, u[n] in space1 and b[n] in space2. In t, sampled textures come first, then storage textures, then
   storage buffers; in u, storage textures come first, then storage buffers. Ray query shaders' acceleration
   structures follow the storage buffers in t: in space0 in compute, in space2 in a fragment shader. */
typedef struct sl_shader_blob_resources {
    uint32_t samplers;               /* texture and sampler pairs: t[n] with s[n] */
    uint32_t storage_textures;       /* read-only storage textures */
    uint32_t storage_buffers;        /* read-only storage buffers */
    uint32_t uniform_buffers;        /* cbuffers: b[n] */
    uint32_t write_storage_textures; /* compute only: read-write storage textures, u[n] */
    uint32_t write_storage_buffers;  /* compute only: read-write storage buffers, u[n] after the textures */
    uint32_t threads[3];             /* compute only: a group's threads in x, y and z, as numthreads declares */
    uint32_t
        acceleration_structures; /* compute and fragment, SPIR-V for Vulkan 1.2 only: top levels ray queries read */
} sl_shader_blob_resources;

/* One compiled form of a shader. data is never NULL. Source formats (MSL, GLSL, ESSL) are text with a NUL after
   the last byte, which size does not count. */
typedef struct sl_shader_blob {
    sl_shader_blob_format format;
    const char* entry_point; /* "main", or "main0" in MSL */
    const uint8_t* data;
    size_t size;
} sl_shader_blob;

/* Every compiled form of one shader. blobs holds one entry per format built, in format order. */
typedef struct sl_shader_blob_set {
    const char* name; /* the source file's name without ".hlsl": "fullscreen.vert" */
    sl_shader_blob_stage stage;
    sl_shader_blob_resources resources;
    const sl_shader_blob* blobs;
    uint32_t blob_count;
} sl_shader_blob_set;

/* The shaders one sonar_add_shaders call built, sorted by name. */
typedef struct sl_shader_blob_library {
    const sl_shader_blob_set* const* sets;
    uint32_t count;
} sl_shader_blob_library;

/* The set named name, or NULL. Any thread. */
const sl_shader_blob_set* sl_shader_blob_library_find(const sl_shader_blob_library* library, const char* name);

/* The set's blob in format, or NULL when the build did not produce that format. Any thread. */
const sl_shader_blob* sl_shader_blob_set_find(const sl_shader_blob_set* set, sl_shader_blob_format format);

SL_EXTERN_C_END

#endif
