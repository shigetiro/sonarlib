# The shader build (rendering.md, Shaders): HLSL to SPIR-V with glslang, SPIR-V to MSL, GLSL and ESSL with
# sl-shader-cross (SPIRV-Cross), and HLSL to DXIL with an installed DXC. The tools are built for the host as
# separate projects at build time, so sonarlib's warning and sanitizer flags never reach them.
#
# glslang: an installed glslang 14 or later, else the pinned release built from source with the SPIRV-Tools and
# SPIRV-Headers releases it names (SONAR_FETCH_SHADER_TOOLS). Building them needs Python 3.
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
set(_sl_glslang_depends "")
if(NOT _sl_glslang)
    if(NOT SONAR_FETCH_SHADER_TOOLS)
        message(FATAL_ERROR "sonarlib: glslang ${SONAR_GLSLANG_MIN_VERSION} or later not found. Install it, set "
                            "SONAR_GLSLANG_EXECUTABLE, set SONAR_FETCH_SHADER_TOOLS=ON to build glslang "
                            "${SONAR_GLSLANG_VERSION} from source, or set SONAR_BUILD_SHADERS=OFF.")
    endif()
    message(STATUS "sonarlib: building glslang ${SONAR_GLSLANG_VERSION} from source")
    set(_sl_glslang "${_sl_tools_dir}/bin/glslang${_sl_exe}")
    set(_sl_khronos "https://github.com/KhronosGroup")
    # glslang needs SPIRV-Tools' optimizer to legalize SPIR-V compiled from HLSL, which SPIRV-Tools builds against
    # SPIRV-Headers. These are the releases glslang's known_good.json names.
    ExternalProject_Add(sonar_spirv_headers
        URL "${_sl_khronos}/SPIRV-Headers/archive/refs/tags/${SONAR_SPIRV_TOOLS_VERSION}.tar.gz"
        URL_HASH SHA256=${SONAR_SPIRV_HEADERS_SHA256}
        DOWNLOAD_EXTRACT_TIMESTAMP ON
        PREFIX "${CMAKE_BINARY_DIR}/_deps/spirv_headers"
        CONFIGURE_COMMAND ""
        BUILD_COMMAND ""
        INSTALL_COMMAND ""
        EXCLUDE_FROM_ALL TRUE)
    ExternalProject_Get_Property(sonar_spirv_headers SOURCE_DIR)
    ExternalProject_Add(sonar_spirv_tools
        URL "${_sl_khronos}/SPIRV-Tools/archive/refs/tags/${SONAR_SPIRV_TOOLS_VERSION}.tar.gz"
        URL_HASH SHA256=${SONAR_SPIRV_TOOLS_SHA256}
        DOWNLOAD_EXTRACT_TIMESTAMP ON
        PREFIX "${CMAKE_BINARY_DIR}/_deps/spirv_tools"
        DEPENDS sonar_spirv_headers
        CMAKE_ARGS ${_sl_host_args} "-DSPIRV-Headers_SOURCE_DIR=${SOURCE_DIR}" -DSPIRV_SKIP_EXECUTABLES=ON
                   -DSPIRV_SKIP_TESTS=ON -DSPIRV_WERROR=OFF -DBUILD_SHARED_LIBS=OFF
        ${_sl_host_steps}
        EXCLUDE_FROM_ALL TRUE)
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
set(SONAR_SHADER_CROSS "${_sl_tools_dir}/bin/sl-shader-cross${_sl_exe}")
ExternalProject_Add(sonar_shader_cross
    SOURCE_DIR "${PROJECT_SOURCE_DIR}/tools/shader_cross"
    PREFIX "${CMAKE_BINARY_DIR}/_deps/shader_cross"
    CMAKE_ARGS ${_sl_host_args} -DSONAR_WARNINGS_AS_ERRORS=${SONAR_WARNINGS_AS_ERRORS} ${_sl_spirv_cross_args}
    BUILD_COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release
          COMMAND "${CMAKE_COMMAND}" --build <BINARY_DIR> --config Release --target install
    INSTALL_COMMAND ""
    BUILD_ALWAYS TRUE
    BUILD_BYPRODUCTS "${SONAR_SHADER_CROSS}"
    EXCLUDE_FROM_ALL TRUE)

# DXC, for DXIL. AUTO builds DXIL when an installed DXC is found.
set(SONAR_DXC_EXECUTABLE "" CACHE FILEPATH "DXC, the HLSL to DXIL compiler (empty: search)")
set(SONAR_DXC "${SONAR_DXC_EXECUTABLE}")
if(NOT SONAR_SHADERS_DXIL STREQUAL "OFF" AND NOT SONAR_DXC)
    find_program(_sl_dxc_found NAMES dxc)
    mark_as_advanced(_sl_dxc_found)
    set(SONAR_DXC "${_sl_dxc_found}")
endif()
if(SONAR_SHADERS_DXIL STREQUAL "OFF" OR (SONAR_SHADERS_DXIL STREQUAL "AUTO" AND NOT SONAR_DXC))
    set(SONAR_SHADERS_BUILD_DXIL OFF)
elseif(NOT SONAR_DXC)
    message(FATAL_ERROR "sonarlib: SONAR_SHADERS_DXIL is ON but DXC was not found. Install it (the Windows SDK and "
                        "the Vulkan SDK include it) or set SONAR_DXC_EXECUTABLE.")
else()
    set(SONAR_SHADERS_BUILD_DXIL ON)
endif()

# spirv-val, for the validation test only. Only an installed one: the fetched SPIRV-Tools builds its libraries,
# not its executables.
find_program(SONAR_SPIRV_VAL NAMES spirv-val)

set(_sl_formats SPIR-V)
if(SONAR_SHADERS_BUILD_DXIL)
    list(APPEND _sl_formats "DXIL (${SONAR_DXC})")
endif()
foreach(format MSL GLSL ESSL)
    if(SONAR_SHADERS_${format})
        list(APPEND _sl_formats ${format})
    endif()
endforeach()
list(JOIN _sl_formats ", " _sl_formats)
message(STATUS "sonarlib: shader formats: ${_sl_formats}")

# sonar_add_shaders(<target> SOURCES <name>.<vert|frag>.hlsl... [STORAGE_SOURCES <name>.<vert|frag>.hlsl...]
#                   [LIBRARY <identifier>] [INCLUDE_DIRS <dirs...>] [DEFINES <NAME[=VALUE]>...])
#
# Compiles each HLSL shader to every enabled format at build time and links the results into <target> as the
# sl_shader_blob_library sonar::<identifier> (sonar/base/shader_blob.h), declared in the generated header
# <sonar/shaders/<identifier>.hpp>. The file name gives the stage (.vert or .frag) and the shader's name (the file
# name without .hlsl); the entry point is main. STORAGE_SOURCES are shaders that read storage buffers, which GLSL
# 330 and ESSL 300 do not have: they are built without GLSL and ESSL. LIBRARY defaults to <target>_shaders. A
# change to a shader or to any file it includes rebuilds it.
function(sonar_add_shaders target)
    cmake_parse_arguments(PARSE_ARGV 1 arg "" "LIBRARY" "SOURCES;STORAGE_SOURCES;INCLUDE_DIRS;DEFINES")
    if(NOT arg_SOURCES)
        message(FATAL_ERROR "sonar_add_shaders(${target}): give SOURCES")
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
        if(NOT file_name MATCHES "^(.+)\\.(vert|frag)\\.hlsl$")
            message(FATAL_ERROR "sonar_add_shaders(${target}): ${file_name} is not named <name>.vert.hlsl or "
                                "<name>.frag.hlsl")
        endif()
        set(name "${CMAKE_MATCH_1}.${CMAKE_MATCH_2}")
        if(CMAKE_MATCH_2 STREQUAL "vert")
            set(stage vertex)
            set(dxc_profile vs_6_0)
        else()
            set(stage fragment)
            set(dxc_profile ps_6_0)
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
            # DXC reads the HLSL directly. It depends on the SPIR-V too, which glslang rebuilds whenever an
            # included file changes.
            add_custom_command(OUTPUT "${base}.dxil"
                COMMAND "${SONAR_DXC}" -T ${dxc_profile} -E main ${include_args} ${define_args}
                        -Fo "${base}.dxil" "${source}"
                DEPENDS "${source}" "${base}.spv"
                COMMENT "Compiling shader ${name} to DXIL"
                VERBATIM)
            list(APPEND cross_args --dxil "${base}.dxil")
            list(APPEND cross_depends "${base}.dxil")
            list(APPEND manifest "dxil|${stage}|${base}.dxil")
        endif()
        foreach(format msl glsl essl)
            string(TOUPPER ${format} upper)
            if(SONAR_SHADERS_${upper} AND NOT (storage AND NOT format STREQUAL "msl"))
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
