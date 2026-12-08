# SPDX-License-Identifier: GPL-3.0-or-later
# The shader build: HLSL to SPIR-V with glslang, SPIR-V to MSL, GLSL and ESSL with sl-shader-cross (SPIRV-Cross), and
# HLSL to DXIL with an installed DXC. The tools are built for the host as separate projects at build time, so sonarlib's
# warning and sanitizer flags never reach them.
#
# glslang: an installed glslang 14 or later, else the pinned release built from source with the SPIRV-Tools and
# SPIRV-Headers releases it names (SONAR_FETCH_SHADER_TOOLS). Building them needs Python 3.
# SPIRV-Headers: always the pinned release, fetched at configure and used as headers only, by the material IR's
# SPIR-V writer (src/material_ir) and by the SPIRV-Tools built here. FETCHCONTENT_SOURCE_DIR_SPIRV_HEADERS may name
# a copy of the same release for builds without network access.
# spirv-val, when the tests build: an installed one, else built from the pinned SPIRV-Tools, in the same build as
# glslang's when both are built. The tests run it; the library links no part of SPIRV-Tools.
# SPIRV-Cross: always the pinned release, built into sl-shader-cross, so the generated sources are the same on
# every host. DXC: only an installed one; the build never downloads it.

set(SONAR_GLSLANG_VERSION 16.6.0)
set(SONAR_GLSLANG_SHA256 9c09b901149c729df745057dafa815278aaa101b84d2b6e14f16a42de52f97f2)
set(SONAR_SPIRV_TOOLS_VERSION vulkan-sdk-1.4.363.0)
set(SONAR_SPIRV_TOOLS_SHA256 e6c83a215538fbfd265ccf398d3877985055df1273dbed73912bd05307664688)
set(SONAR_SPIRV_HEADERS_SHA256 5b3a0d099f5c7649e29c0938476c462e71d66ad89a0bde42fa1ba3eb476956c9)
set(SONAR_SPIRV_CROSS_VERSION vulkan-sdk-1.4.363.0)
set(SONAR_SPIRV_CROSS_SHA256 f708982e88b763ef5b0394ed468fc2c3628f68cdab89f2e7a946cd628c04e721)
set(SONAR_GLSLANG_MIN_VERSION 14.0.0)

include(ExternalProject)
include(FetchContent)

set(_sl_khronos "https://github.com/KhronosGroup")

set(_sl_tools_dir "${CMAKE_BINARY_DIR}/_shader_tools")
if(DEFINED CMAKE_HOST_EXECUTABLE_SUFFIX)
    set(_sl_exe "${CMAKE_HOST_EXECUTABLE_SUFFIX}")
elseif(CMAKE_HOST_WIN32)
    set(_sl_exe ".exe")
else()
    set(_sl_exe "")
endif()

# Host tools use the build's compilers unless this is a cross build, and never its flags.
set(_sl_host_args -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=${_sl_tools_dir}")
if(NOT CMAKE_CROSSCOMPILING)
    list(APPEND _sl_host_args "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}" "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
endif()
set(_sl_host_steps
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release
    INSTALL_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release --target install)

# SPIRV-Headers: populated only. Its own CMake build is never added, so it installs nothing; SOURCE_SUBDIR names a
# directory the release does not have.
if(NOT SONAR_FETCH_SHADER_TOOLS AND NOT FETCHCONTENT_SOURCE_DIR_SPIRV_HEADERS)
    message(FATAL_ERROR "sonarlib: the shader build needs SPIRV-Headers ${SONAR_SPIRV_TOOLS_VERSION}. Set "
                        "SONAR_FETCH_SHADER_TOOLS=ON to download it, set FETCHCONTENT_SOURCE_DIR_SPIRV_HEADERS to a "
                        "copy of that release, or set SONAR_BUILD_SHADERS=OFF.")
endif()
FetchContent_Declare(spirv_headers
    URL "${_sl_khronos}/SPIRV-Headers/archive/refs/tags/${SONAR_SPIRV_TOOLS_VERSION}.tar.gz"
    URL_HASH SHA256=${SONAR_SPIRV_HEADERS_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    SOURCE_SUBDIR _sonar_headers_only)
FetchContent_MakeAvailable(spirv_headers)
if(EXISTS "${spirv_headers_SOURCE_DIR}/_sonar_headers_only"
   OR NOT EXISTS "${spirv_headers_SOURCE_DIR}/include/spirv/unified1/spirv.hpp11")
    message(FATAL_ERROR "sonarlib: ${spirv_headers_SOURCE_DIR} is not SPIRV-Headers ${SONAR_SPIRV_TOOLS_VERSION}")
endif()
set(SONAR_SPIRV_HEADERS_INCLUDE_DIR "${spirv_headers_SOURCE_DIR}/include")

# glslang
set(SONAR_GLSLANG_EXECUTABLE "" CACHE FILEPATH "glslang, the HLSL to SPIR-V compiler (empty: search, then fetch)")
set(_sl_glslang "${SONAR_GLSLANG_EXECUTABLE}")
if(NOT _sl_glslang)
    find_program(_sl_glslang_found NAMES glslang glslangValidator)
    mark_as_advanced(_sl_glslang_found)
    if(_sl_glslang_found)
        execute_process(COMMAND "${_sl_glslang_found}" --version OUTPUT_VARIABLE _sl_out ERROR_QUIET)
        string(REGEX MATCH "Glslang Version: [0-9]+:([0-9]+\\.[0-9]+\\.[0-9]+)" _sl_match "${_sl_out}")
        if(CMAKE_MATCH_1 AND CMAKE_MATCH_1 VERSION_GREATER_EQUAL SONAR_GLSLANG_MIN_VERSION)
            set(_sl_glslang "${_sl_glslang_found}")
            message(STATUS "sonarlib: glslang ${CMAKE_MATCH_1} found")
        else()
            message(STATUS "sonarlib: ${_sl_glslang_found} is not glslang ${SONAR_GLSLANG_MIN_VERSION} or later")
        endif()
    endif()
endif()
set(_sl_build_glslang OFF)
if(NOT _sl_glslang)
    if(NOT SONAR_FETCH_SHADER_TOOLS)
        message(FATAL_ERROR "sonarlib: glslang ${SONAR_GLSLANG_MIN_VERSION} or later not found. Install it, set "
                            "SONAR_GLSLANG_EXECUTABLE, set SONAR_FETCH_SHADER_TOOLS=ON to build glslang "
                            "${SONAR_GLSLANG_VERSION} from source, or set SONAR_BUILD_SHADERS=OFF.")
    endif()
    message(STATUS "sonarlib: building glslang ${SONAR_GLSLANG_VERSION} from source")
    set(_sl_glslang "${_sl_tools_dir}/bin/glslang${_sl_exe}")
    set(_sl_build_glslang ON)
endif()

# spirv-val, for the tests only: SONAR_SPIRV_VAL is the result, empty when the tests do not build. No version is
# checked, since the material IR's writer targets SPIR-V 1.0, which every spirv-val takes.
unset(SONAR_SPIRV_VAL CACHE)
set(SONAR_SPIRV_VAL "")
set(SONAR_SPIRV_VAL_DEPENDS "")
set(_sl_build_spirv_val OFF)
if(SONAR_BUILD_TESTS)
    set(SONAR_SPIRV_VAL_EXECUTABLE "" CACHE FILEPATH
        "spirv-val, the SPIR-V validator the tests run (empty: search, then fetch)")
    set(SONAR_SPIRV_VAL "${SONAR_SPIRV_VAL_EXECUTABLE}")
    if(NOT SONAR_SPIRV_VAL)
        find_program(_sl_spirv_val_found NAMES spirv-val)
        mark_as_advanced(_sl_spirv_val_found)
        if(_sl_spirv_val_found)
            set(SONAR_SPIRV_VAL "${_sl_spirv_val_found}")
            message(STATUS "sonarlib: spirv-val found: ${SONAR_SPIRV_VAL}")
        endif()
    endif()
    if(NOT SONAR_SPIRV_VAL)
        if(NOT SONAR_FETCH_SHADER_TOOLS)
            message(FATAL_ERROR "sonarlib: the tests need spirv-val. Install it (SPIRV-Tools), set "
                                "SONAR_SPIRV_VAL_EXECUTABLE, set SONAR_FETCH_SHADER_TOOLS=ON to build it from "
                                "SPIRV-Tools ${SONAR_SPIRV_TOOLS_VERSION}, or set SONAR_BUILD_TESTS=OFF.")
        endif()
        message(STATUS "sonarlib: building spirv-val from SPIRV-Tools ${SONAR_SPIRV_TOOLS_VERSION}")
        set(SONAR_SPIRV_VAL "${_sl_tools_dir}/bin/spirv-val${_sl_exe}")
        set(SONAR_SPIRV_VAL_DEPENDS sonar_spirv_tools)
        set(_sl_build_spirv_val ON)
    endif()
endif()

# SPIRV-Tools: one build for both. glslang needs its optimizer to legalize SPIR-V compiled from HLSL; spirv-val is
# one of its executables. It is in `all` when it builds spirv-val, since shaders_validate runs spirv-val as a
# command, with no target to depend on. It and SPIRV-Headers are the releases glslang's known_good.json names.
if(_sl_build_glslang OR _sl_build_spirv_val)
    if(_sl_build_spirv_val)
        set(_sl_spirv_tools_mode -DSPIRV_SKIP_EXECUTABLES=OFF)
        set(_sl_spirv_tools_tail BUILD_BYPRODUCTS "${SONAR_SPIRV_VAL}")
    else()
        set(_sl_spirv_tools_mode -DSPIRV_SKIP_EXECUTABLES=ON)
        set(_sl_spirv_tools_tail EXCLUDE_FROM_ALL TRUE)
    endif()
    ExternalProject_Add(sonar_spirv_tools
        URL "${_sl_khronos}/SPIRV-Tools/archive/refs/tags/${SONAR_SPIRV_TOOLS_VERSION}.tar.gz"
        URL_HASH SHA256=${SONAR_SPIRV_TOOLS_SHA256}
        DOWNLOAD_EXTRACT_TIMESTAMP ON
        PREFIX "${CMAKE_BINARY_DIR}/_deps/spirv_tools"
        CMAKE_ARGS ${_sl_host_args} "-DSPIRV-Headers_SOURCE_DIR=${spirv_headers_SOURCE_DIR}" ${_sl_spirv_tools_mode}
                   -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF -DBUILD_SHARED_LIBS=OFF
        ${_sl_host_steps}
        ${_sl_spirv_tools_tail})
endif()
set(_sl_glslang_depends "")
if(_sl_build_glslang)
    # The command-line compiler with its HLSL front end, linked against the SPIRV-Tools above.
    ExternalProject_Add(sonar_glslang
        URL "${_sl_khronos}/glslang/archive/refs/tags/${SONAR_GLSLANG_VERSION}.tar.gz"
        URL_HASH SHA256=${SONAR_GLSLANG_SHA256}
        DOWNLOAD_EXTRACT_TIMESTAMP ON
        PREFIX "${CMAKE_BINARY_DIR}/_deps/glslang"
        DEPENDS sonar_spirv_tools
        CMAKE_ARGS ${_sl_host_args} "-DCMAKE_PREFIX_PATH=${_sl_tools_dir}" -DENABLE_OPT=ON
                   -DALLOW_EXTERNAL_SPIRV_TOOLS=ON -DBUILD_EXTERNAL=OFF -DENABLE_HLSL=ON
                   -DENABLE_GLSLANG_BINARIES=ON -DGLSLANG_TESTS=OFF -DGLSLANG_ENABLE_INSTALL=ON
                   -DBUILD_SHARED_LIBS=OFF -DENABLE_PCH=OFF
        ${_sl_host_steps}
        BUILD_BYPRODUCTS "${_sl_glslang}"
        EXCLUDE_FROM_ALL TRUE)
    set(_sl_glslang_depends sonar_glslang "${_sl_glslang}")
endif()
set(SONAR_GLSLANG "${_sl_glslang}")
set(SONAR_GLSLANG_DEPENDS ${_sl_glslang_depends})

# SPIRV-Cross: the pinned release, or a source tree of it for offline builds.
set(SONAR_SPIRV_CROSS_SOURCE_DIR "" CACHE PATH "A SPIRV-Cross source tree to build instead of the pinned release")
set(_sl_spirv_cross_url
    "https://github.com/KhronosGroup/SPIRV-Cross/archive/refs/tags/${SONAR_SPIRV_CROSS_VERSION}.tar.gz")
set(_sl_spirv_cross_args "-DSONAR_SPIRV_CROSS_URL=${_sl_spirv_cross_url}"
                         -DSONAR_SPIRV_CROSS_SHA256=${SONAR_SPIRV_CROSS_SHA256})
if(SONAR_SPIRV_CROSS_SOURCE_DIR)
    list(APPEND _sl_spirv_cross_args "-DFETCHCONTENT_SOURCE_DIR_SPIRV_CROSS=${SONAR_SPIRV_CROSS_SOURCE_DIR}")
elseif(NOT SONAR_FETCH_SHADER_TOOLS)
    message(FATAL_ERROR "sonarlib: the shader build needs SPIRV-Cross. Set SONAR_FETCH_SHADER_TOOLS=ON to download "
                        "${SONAR_SPIRV_CROSS_VERSION}, set SONAR_SPIRV_CROSS_SOURCE_DIR to its source, or set "
                        "SONAR_BUILD_SHADERS=OFF.")
endif()

# sl-shader-cross, with the pinned SPIRV-Cross. BUILD_ALWAYS so edits to its source rebuild it; the shaders
# rebuild only when its executable changes. The build step installs it too, so that the step that declares the
# executable is the one that writes it, and the shaders rebuild in the same build as the tool.
# Its tree is named by sonarlib's source, so a build that takes sonarlib from another checkout configures a tree of
# its own instead of finding one that CMake refuses for another source.
set(SONAR_SHADER_CROSS "${_sl_tools_dir}/bin/sl-shader-cross${_sl_exe}")
string(SHA1 _sl_shader_cross_key "${PROJECT_SOURCE_DIR}")
string(SUBSTRING "${_sl_shader_cross_key}" 0 10 _sl_shader_cross_key)
ExternalProject_Add(sonar_shader_cross
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/tools/shader_cross"
    PREFIX "${CMAKE_BINARY_DIR}/_deps/shader_cross-${_sl_shader_cross_key}"
    CMAKE_ARGS ${_sl_host_args} -DSONAR_WARNINGS_AS_ERRORS=${SONAR_WARNINGS_AS_ERRORS} ${_sl_spirv_cross_args}
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release
          COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release --target install
    INSTALL_COMMAND ""
    BUILD_ALWAYS TRUE
    BUILD_BYPRODUCTS "${SONAR_SHADER_CROSS}"
    EXCLUDE_FROM_ALL TRUE)

# DXC or SDL_shadercross CLI, for DXIL. AUTO builds DXIL when an installed DXC or shadercross CLI is found.
set(SONAR_DXC_EXECUTABLE "" CACHE FILEPATH "DXC, the HLSL to DXIL compiler (empty: search)")
set(SONAR_DXC "${SONAR_DXC_EXECUTABLE}")
set(SONAR_SHADERCROSS_CLI "" CACHE FILEPATH "SDL_shadercross CLI, SPIR-V to DXIL fallback when DXC is absent (empty: search)")
set(_sl_shadercross_cli "${SONAR_SHADERCROSS_CLI}")
if(NOT SONAR_SHADERS_DXIL STREQUAL "OFF" AND NOT SONAR_DXC AND NOT _sl_shadercross_cli)
    find_program(_sl_dxc_found NAMES dxc)
    mark_as_advanced(_sl_dxc_found)
    set(SONAR_DXC "${_sl_dxc_found}")
    if(NOT SONAR_DXC)
        find_program(_sl_shadercross_found NAMES shadercross)
        mark_as_advanced(_sl_shadercross_found)
        set(_sl_shadercross_cli "${_sl_shadercross_found}")
    endif()
endif()
if(SONAR_SHADERS_DXIL STREQUAL "OFF" OR (SONAR_SHADERS_DXIL STREQUAL "AUTO" AND NOT SONAR_DXC AND NOT _sl_shadercross_cli))
    set(SONAR_SHADERS_BUILD_DXIL OFF)
elseif(NOT SONAR_DXC AND NOT _sl_shadercross_cli)
    message(FATAL_ERROR "sonarlib: SONAR_SHADERS_DXIL is ON but neither DXC nor shadercross was found. Install DXC "
                        "(the Windows SDK and Vulkan SDK include it) or SDL_shadercross, or set SONAR_DXC_EXECUTABLE.")
else()
    set(SONAR_SHADERS_BUILD_DXIL ON)
endif()

set(_sl_formats SPIR-V)
if(SONAR_SHADERS_BUILD_DXIL)
    if(SONAR_DXC)
        list(APPEND _sl_formats "DXIL (${SONAR_DXC})")
    else()
        list(APPEND _sl_formats "DXIL (${_sl_shadercross_cli})")
    endif()
endif()
foreach(format MSL GLSL ESSL)
    if(SONAR_SHADERS_${format})
        list(APPEND _sl_formats ${format})
    endif()
endforeach()
list(JOIN _sl_formats ", " _sl_formats)
message(STATUS "sonarlib: shader formats: ${_sl_formats}")

# sonar_add_shaders(<target> SOURCES <name>.<vert|frag|comp>.hlsl... [STORAGE_SOURCES <name>.<vert|frag>.hlsl...]
#                   [RAY_SOURCES <name>.<frag|comp>.glsl...]
#                   [LIBRARY <identifier>] [INCLUDE_DIRS <dirs...>] [DEFINES <NAME[=VALUE]>...])
#
# Compiles each HLSL shader to every enabled format at build time and links the results into <target> as the
# sl_shader_blob_library sonar::<identifier> (sonar/base/shader_blob.h), declared in the generated header
# <sonar/shaders/<identifier>.hpp>. The file name gives the stage (.vert, .frag or .comp) and the shader's name (the
# file name without .hlsl); the entry point is main. STORAGE_SOURCES are shaders that read storage buffers, which GLSL
# 330 and ESSL 300 do not have: they are built without GLSL and ESSL, as compute shaders always are. RAY_SOURCES are
# GLSL shaders that read acceleration structures by ray queries (GL_EXT_ray_query, SDL_gpu_rays.h): they are built to
# SPIR-V for Vulkan 1.2 only, since only the Vulkan backend has rays, and a device without rays is never given them.
# LIBRARY defaults to <target>_shaders. A change to a shader or to any file it includes rebuilds it.
function(sonar_add_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "LIBRARY" "SOURCES;STORAGE_SOURCES;RAY_SOURCES;INCLUDE_DIRS;DEFINES")
    if(NOT arg_SOURCES AND NOT arg_RAY_SOURCES)
        message(FATAL_ERROR "sonar_add_shaders(${target}): give SOURCES or RAY_SOURCES")
    endif()
    set(library "${arg_LIBRARY}")
    if(NOT library)
        string(MAKE_C_IDENTIFIER "${target}_shaders" library)
    endif()
    string(MAKE_C_IDENTIFIER "${library}" checked)
    if(NOT checked STREQUAL library)
        message(FATAL_ERROR "sonar_add_shaders(${target}): LIBRARY '${library}' is not a C identifier")
    endif()

    set(out_dir "${CMAKE_CURRENT_BINARY_DIR}/sonar_shaders/${library}")
    file(MAKE_DIRECTORY "${out_dir}")
    set(include_args "")
    foreach(dir IN LISTS arg_INCLUDE_DIRS)
        cmake_path(ABSOLUTE_PATH dir BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        list(APPEND include_args "-I${dir}")
    endforeach()
    set(define_args "")
    foreach(define IN LISTS arg_DEFINES)
        list(APPEND define_args "-D${define}")
    endforeach()

    set(names "")
    set(symbols "")
    set(sources "")
    set(manifest "")
    foreach(source IN LISTS arg_SOURCES arg_STORAGE_SOURCES)
        set(storage FALSE)
        if(source IN_LIST arg_STORAGE_SOURCES)
            set(storage TRUE)
        endif()
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        get_filename_component(file_name "${source}" NAME)
        if(NOT file_name MATCHES "^(.+)\\.(vert|frag|comp)\\.hlsl$")
            message(FATAL_ERROR "sonar_add_shaders(${target}): ${file_name} is not named <name>.vert.hlsl, "
                                "<name>.frag.hlsl or <name>.comp.hlsl")
        endif()
        set(name "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
        if(CMAKE_MATCH_2 STREQUAL "vert")
            set(stage vertex)
            set(dxc_profile vs_6_0)
        elseif(CMAKE_MATCH_2 STREQUAL "frag")
            set(stage fragment)
            set(dxc_profile ps_6_0)
        else()
            set(stage compute)
            set(dxc_profile cs_6_0)
            set(storage TRUE)
        endif()
        if(name IN_LIST names)
            message(FATAL_ERROR "sonar_add_shaders(${target}): two shaders are named ${name}")
        endif()
        string(MAKE_C_IDENTIFIER "${library}_${name}" symbol)
        list(APPEND names "${name}")
        list(APPEND symbols "${symbol}")

        set(base "${out_dir}/${name}")
        # HLSL to SPIR-V. Textures sampled with a sampler become combined image samplers, the descriptor
        # SDL_GPU's Vulkan backend binds.
        add_custom_command(OUTPUT "${base}.spv"
            COMMAND "${SONAR_GLSLANG}" --quiet -D -V --target-env vulkan1.0 -S ${CMAKE_MATCH_2} -e main
                    --auto-sampled-textures ${include_args} ${define_args} --depfile "${base}.spv.d"
                    -o "${base}.spv" "${source}"
            DEPENDS "${source}" ${SONAR_GLSLANG_DEPENDS}
            DEPFILE "${base}.spv.d"
            COMMENT "Compiling shader ${name} to SPIR-V"
            VERBATIM)
        list(APPEND manifest "spirv|${stage}|${base}.spv")

        set(cross_args --stage ${stage} --name "${name}" --symbol ${symbol} --spirv "${base}.spv")
        set(cross_depends "${base}.spv")
        set(cross_outputs "${base}.cpp")
        if(SONAR_SHADERS_BUILD_DXIL)
            if(SONAR_DXC)
                # DXC reads the HLSL directly. It depends on the SPIR-V too, which glslang rebuilds whenever an
                # included file changes.
                add_custom_command(OUTPUT "${base}.dxil"
                    COMMAND "${SONAR_DXC}" -T ${dxc_profile} -E main ${include_args} ${define_args}
                            -Fo "${base}.dxil" "${source}"
                    DEPENDS "${source}" "${base}.spv"
                    COMMENT "Compiling shader ${name} to DXIL"
                    VERBATIM)
            else()
                # SDL_shadercross CLI converts SPIR-V to DXIL when DXC is absent.
                add_custom_command(OUTPUT "${base}.dxil"
                    COMMAND "${_sl_shadercross_cli}" "${base}.spv" -s SPIRV -d DXIL -t ${stage} -e main
                            -o "${base}.dxil"
                    DEPENDS "${base}.spv"
                    COMMENT "Converting shader ${name} to DXIL via shadercross"
                    VERBATIM)
            endif()
            list(APPEND cross_args --dxil "${base}.dxil")
            list(APPEND cross_depends "${base}.dxil")
            list(APPEND manifest "dxil|${stage}|${base}.dxil")
        endif()
        foreach(format msl glsl essl)
            string(TOUPPER ${format} upper)
            if(SONAR_SHADERS_${upper} AND NOT (stage STREQUAL "compute" AND NOT format STREQUAL "msl"))
                list(APPEND cross_args --${format} "${base}.${format}")
                list(APPEND cross_outputs "${base}.${format}")
                list(APPEND manifest "${format}|${stage}|${base}.${format}")
            endif()
        endforeach()
        add_custom_command(OUTPUT ${cross_outputs}
            COMMAND "${SONAR_SHADER_CROSS}" ${cross_args} --cpp "${base}.cpp"
            DEPENDS ${cross_depends} "${SONAR_SHADER_CROSS}" sonar_shader_cross
            COMMENT "Converting shader ${name}"
            VERBATIM)
        list(APPEND sources "${base}.cpp")
    endforeach()

    foreach(source IN LISTS arg_RAY_SOURCES)
        cmake_path(ABSOLUTE_PATH source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        get_filename_component(file_name "${source}" NAME)
        if(NOT file_name MATCHES "^(.+)\\.(frag|comp)\\.glsl$")
            message(FATAL_ERROR "sonar_add_shaders(${target}): ${file_name} is not named <name>.frag.glsl or "
                                "<name>.comp.glsl")
        endif()
        set(name "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
        if(CMAKE_MATCH_2 STREQUAL "frag")
            set(stage fragment)
        else()
            set(stage compute)
        endif()
        if(name IN_LIST names)
            message(FATAL_ERROR "sonar_add_shaders(${target}): two shaders are named ${name}")
        endif()
        string(MAKE_C_IDENTIFIER "${library}_${name}" symbol)
        list(APPEND names "${name}")
        list(APPEND symbols "${symbol}")

        set(base "${out_dir}/${name}")
        add_custom_command(OUTPUT "${base}.spv"
            COMMAND "${SONAR_GLSLANG}" --quiet -V --target-env vulkan1.2 -S ${CMAKE_MATCH_2} ${include_args}
                    ${define_args} --depfile "${base}.spv.d" -o "${base}.spv" "${source}"
            DEPENDS "${source}" ${SONAR_GLSLANG_DEPENDS}
            DEPFILE "${base}.spv.d"
            COMMENT "Compiling ray query shader ${name} to SPIR-V"
            VERBATIM)
        list(APPEND manifest "spirv-vulkan1.2|${stage}|${base}.spv")
        add_custom_command(OUTPUT "${base}.cpp"
            COMMAND "${SONAR_SHADER_CROSS}" --stage ${stage} --name "${name}" --symbol ${symbol} --spirv "${base}.spv"
                    --rays --cpp "${base}.cpp"
            DEPENDS "${base}.spv" "${SONAR_SHADER_CROSS}" sonar_shader_cross
            COMMENT "Converting ray query shader ${name}"
            VERBATIM)
        list(APPEND sources "${base}.cpp")
    endforeach()

    # The library: the sets in strcmp order of name, which sl_shader_blob_library_find searches.
    set(pairs "")
    foreach(name symbol IN ZIP_LISTS names symbols)
        list(APPEND pairs "${name}|${symbol}")
    endforeach()
    list(SORT pairs COMPARE STRING CASE SENSITIVE)
    set(declarations "")
    set(entries "")
    foreach(pair IN LISTS pairs)
        string(REGEX REPLACE "^.*\\|" "" symbol "${pair}")
        string(APPEND declarations "extern const sl_shader_blob_set ${symbol};\n")
        string(APPEND entries "    &shader_data::${symbol},\n")
    endforeach()
    list(LENGTH pairs count)
    set(header "${out_dir}/include/sonar/shaders/${library}.hpp")
    file(CONFIGURE OUTPUT "${header}" CONTENT
"// Generated by sonar_add_shaders. Do not edit.
#pragma once

#include <sonar/base/shader_blob.h>

namespace sonar {
extern const sl_shader_blob_library ${library};
} // namespace sonar
" @ONLY)
    file(CONFIGURE OUTPUT "${out_dir}/${library}.cpp" CONTENT
"// Generated by sonar_add_shaders. Do not edit.
#include <sonar/shaders/${library}.hpp>

namespace sonar {
namespace shader_data {
${declarations}} // namespace shader_data

namespace {
const sl_shader_blob_set* const sets[] = {
${entries}};
} // namespace

const sl_shader_blob_library ${library} = {sets, ${count}u};
} // namespace sonar
" @ONLY)
    list(JOIN manifest "\n" manifest_text)
    file(CONFIGURE OUTPUT "${out_dir}/manifest.txt" CONTENT "${manifest_text}\n" @ONLY)

    target_sources(${target} PRIVATE ${sources} "${out_dir}/${library}.cpp")
    target_include_directories(${target} PUBLIC "$<BUILD_INTERFACE:${out_dir}/include>")
    target_link_libraries(${target} PUBLIC sonar::base)
    set_property(TARGET ${target} APPEND PROPERTY SONAR_SHADER_MANIFESTS "${out_dir}/manifest.txt")
endfunction()
