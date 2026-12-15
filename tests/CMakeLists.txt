# SPDX-License-Identifier: GPL-3.0-or-later
add_library(sonar_test_harness STATIC harness/main.cpp)
target_include_directories(sonar_test_harness PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/harness")
sl_target_defaults(sonar_test_harness)

sl_add_test(base_adpcm TIER unit SOURCES unit/base/adpcm_test.cpp LIBRARIES sonar::base)
sl_add_test(base_alloc TIER unit SOURCES unit/base/alloc_test.cpp LIBRARIES sonar::base)
sl_add_test(base_alloc_new TIER unit SOURCES unit/base/alloc_new_test.cpp LIBRARIES sonar::base)
sl_add_test(base_log TIER unit SOURCES unit/base/log_test.cpp LIBRARIES sonar::base)
sl_add_test(base_endian TIER unit SOURCES unit/base/endian_test.cpp LIBRARIES sonar::base)
sl_add_test(base_math TIER unit SOURCES unit/base/math_test.cpp LIBRARIES sonar::base)
sl_add_test(base_rate TIER unit SOURCES unit/base/rate_test.cpp unit/base/c_headers.c LIBRARIES sonar::base)
if(TARGET base_rate)
    # The rate test also checks base's portable 128-bit path (src/base/uint128.hpp), which this host may not use.
    target_include_directories(base_rate PRIVATE "${PROJECT_SOURCE_DIR}/src/base")
endif()
sl_add_test(base_hash TIER unit SOURCES unit/base/hash_test.cpp unit/base/hash_c.c LIBRARIES sonar::base)
sl_add_test(base_sha1 TIER unit SOURCES unit/base/sha1_test.cpp unit/base/sha1_c.c LIBRARIES sonar::base)
sl_add_test(base_legacy_types TIER unit SOURCES unit/base/legacy_types_test.cpp unit/base/legacy_types_c.c
            LIBRARIES sonar::base)
sl_add_test(base_legacy_fp TIER unit SOURCES unit/base/legacy_fp_test.cpp unit/base/legacy_fp_c.c LIBRARIES sonar::base)
# sonar::legacy forces sonar/legacy/compiler.h, sonar/legacy/libm.h and sonar/legacy/libc.h into these sources, as into
# a port's game units.
# GCC and Clang only.
if(NOT MSVC)
    sl_add_test(base_legacy_compiler TIER unit SOURCES unit/base/legacy_compiler_test.cpp unit/base/legacy_compiler_c.c
                unit/base/legacy_fortify_c.c LIBRARIES sonar::legacy)
    # Built as some toolchains build by default, so the test sees compiler.h take _FORTIFY_SOURCE down to 1.
    set_source_files_properties(unit/base/legacy_fortify_c.c PROPERTIES COMPILE_OPTIONS
                                "-O2;-U_FORTIFY_SOURCE;-D_FORTIFY_SOURCE=3")
    # And sonar/legacy/libm.h: two of its sources stand in for a port's MSL, its math library units.
    sl_add_test(base_legacy_libm TIER unit SOURCES unit/base/legacy_libm_test.cpp unit/base/legacy_libm_c.c
                unit/base/legacy_libm_msl_a.c unit/base/legacy_libm_msl_b.c LIBRARIES sonar::legacy)
    set_source_files_properties(unit/base/legacy_libm_msl_a.c unit/base/legacy_libm_msl_b.c
                                PROPERTIES COMPILE_DEFINITIONS SONAR_LEGACY_LIBM_UNIT)
    # And sonar/legacy/libc.h: legacy_libc_msl.c stands in for a port's MSL rand.c.
    sl_add_test(base_legacy_libc TIER unit SOURCES unit/base/legacy_libc_test.cpp unit/base/legacy_libc_c.c
                unit/base/legacy_libc_msl.c LIBRARIES sonar::legacy)
    # And CodeWarrior's runtime helpers, which sonar::legacy links.
    sl_add_test(base_legacy_runtime TIER unit SOURCES unit/base/legacy_runtime_test.cpp unit/base/legacy_runtime_c.c
                LIBRARIES sonar::legacy)
endif()
sl_add_test(base_containers TIER unit SOURCES unit/base/containers_test.cpp unit/base/string_test.cpp LIBRARIES sonar::base)
sl_add_test(base_arena TIER unit SOURCES unit/base/arena_test.cpp LIBRARIES sonar::base)
sl_add_test(base_jobs TIER unit SOURCES unit/base/jobs_test.cpp LIBRARIES sonar::base)
sl_add_test(base_time TIER unit SOURCES unit/base/time_test.cpp LIBRARIES sonar::base)
sl_add_test(base_sized TIER unit SOURCES unit/base/sized_test.cpp LIBRARIES sonar::base)
if(SONAR_PROFILE STREQUAL "GENERATE" AND NOT APPLE)
    # A profile-generating build's run that ends by a quick exit writes its counts.
    add_executable(base_profile_exit_probe unit/base/profile_exit_probe.c)
    sl_target_defaults(base_profile_exit_probe)
    target_link_libraries(base_profile_exit_probe PRIVATE sonar::base)
    sl_add_test(base_profile_exit TIER unit COMMAND "${CMAKE_COMMAND}" "-DPROBE=$<TARGET_FILE:base_profile_exit_probe>"
        "-DDIR=${SONAR_PROFILE_DIR}" "-DCOMPILER=${CMAKE_C_COMPILER_ID}"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/unit/base/profile_exit_check.cmake")
endif()
sl_add_test(core_init TIER unit SOURCES unit/core/init_test.cpp unit/core/c_headers.c LIBRARIES sonar_core_internal)
sl_add_test(core_kit_registry TIER unit SOURCES unit/core/kit_registry_test.cpp LIBRARIES sonar::core)
sl_add_test(core_time_source TIER unit SOURCES unit/core/time_source_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_tick_clock TIER unit SOURCES unit/core/tick_clock_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_retrace_clock TIER unit SOURCES unit/core/retrace_clock_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_toml TIER unit SOURCES unit/core/toml_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_settings TIER unit SOURCES unit/core/settings_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_fs TIER unit SOURCES unit/core/fs_test.cpp unit/core/fs_c.c LIBRARIES sonar_core_internal)
sl_add_test(core_save TIER unit SOURCES unit/core/save_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_log TIER unit SOURCES unit/core/log_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_pipeline_list TIER unit SOURCES unit/core/pipeline_list_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_pipeline_cache TIER unit SOURCES unit/core/pipeline_cache_test.cpp
            LIBRARIES sonar_core_internal sonar_gpu)
sl_add_test(core_buffer_ranges TIER unit SOURCES unit/core/buffer_ranges_test.cpp LIBRARIES sonar_core_internal)
# The file system, save, settings, log, pipeline list and pipeline cache tests write only below the build directory.
foreach(test core_fs core_save core_settings core_log core_pipeline_list core_pipeline_cache)
    if(TARGET ${test})
        target_compile_definitions(${test} PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/${test}")
    endif()
endforeach()

# sonarlib's host tools (tools/): sl-schema's converters, sonar::import, and packages mounted and checked by sl-package.
# Each writes only below the build directory.
# Each installed tool answers --version with its name and the version, and --help with its usage.
foreach(tool sl-schema sl-seam-audit sl-disc sl-card sl-package)
    if(TARGET ${tool})
        string(REPLACE "-" "_" name "${tool}")
        sl_add_test(tools_${name}_version TIER unit COMMAND $<TARGET_FILE:${tool}> --version)
        sl_add_test(tools_${name}_help TIER unit COMMAND $<TARGET_FILE:${tool}> --help)
        set_tests_properties(tools_${name}_version PROPERTIES PASS_REGULAR_EXPRESSION "^${tool} ${PROJECT_VERSION}\n$")
        set_tests_properties(tools_${name}_help PROPERTIES PASS_REGULAR_EXPRESSION "^usage: ${tool} ")
    endif()
endforeach()
if(TARGET sl-schema)
    # schema_walk.schema's pointers name their targets, so its header includes sonar::import's sonar/import_walk.h.
    sl_add_test(tools_schema TIER unit SOURCES unit/tools/schema_test.cpp unit/tools/schema_c.c
                unit/tools/schema_walk_test.cpp unit/tools/schema_walk_c.c
                "${PROJECT_SOURCE_DIR}/tools/schema/schema.cpp")
    if(TARGET tools_schema)
        sonar_add_schema(tools_schema unit/tools/schema_test.schema PREFIX test INCLUDES schema_test.h)
        sonar_add_schema(tools_schema unit/tools/schema_walk.schema PREFIX walk INCLUDES schema_walk.h)
        target_include_directories(tools_schema PRIVATE "${PROJECT_SOURCE_DIR}/tools/schema" unit/tools unit/core)
        target_link_libraries(tools_schema PRIVATE sonar::base sonar::import)
        target_compile_definitions(tools_schema PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_schema"
            SL_TEST_SCHEMA_TOOL="$<TARGET_FILE:sl-schema>"
            SL_TEST_SCHEMA_FILE="${CMAKE_CURRENT_SOURCE_DIR}/unit/tools/schema_test.schema"
            SL_TEST_TESTS_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        # The same converters and visitors as C++, in an object library nothing links: built with the tests, never
        # run.
        add_library(tools_schema_cxx OBJECT unit/tools/schema_cxx.cpp unit/tools/schema_walk_cxx.cpp)
        target_include_directories(tools_schema_cxx PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/tools_schema_schema" unit/tools)
        target_link_libraries(tools_schema_cxx PRIVATE sonar::base sonar::import)
        sl_target_defaults(tools_schema_cxx)
        add_dependencies(tools_schema_cxx tools_schema)
    endif()
    # The converters compiled as C++ (LANGUAGE CXX), into a class's nested structure.
    sl_add_test(tools_schema_nested TIER unit SOURCES unit/tools/schema_nested_test.cpp)
    if(TARGET tools_schema_nested)
        sonar_add_schema(tools_schema_nested unit/tools/schema_nested.schema PREFIX nested LANGUAGE CXX
                         INCLUDES schema_nested.hpp)
        target_include_directories(tools_schema_nested PRIVATE unit/tools)
        target_link_libraries(tools_schema_nested PRIVATE sonar::base)
    endif()
    # The coverage check (sonar_add_schema_check's), run on this test's own DWARF: schema_check.schema's converters
    # are built into it with -g, so its structures are there. Added only where gdb runs Python.
    _sonar_find_gdb_python(gdb missing)
    if(MSVC)
        message(STATUS "tools_schema_check: no test, since MSVC writes no DWARF")
    elseif(missing)
        message(STATUS "tools_schema_check: no test, since ${missing} is not found")
    else()
        sl_add_test(tools_schema_check TIER unit SOURCES unit/tools/schema_check_test.cpp)
    endif()
    if(TARGET tools_schema_check)
        sonar_add_schema(tools_schema_check unit/tools/schema_check.schema PREFIX check INCLUDES schema_check.h)
        target_include_directories(tools_schema_check PRIVATE unit/tools unit/core)
        target_link_libraries(tools_schema_check PRIVATE sonar::base)
        target_compile_options(tools_schema_check PRIVATE -g)
        target_compile_definitions(tools_schema_check PRIVATE
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_schema_check" SL_TEST_GDB="${gdb}"
            SL_TEST_DWARF_CHECK="${PROJECT_SOURCE_DIR}/tools/schema/dwarf_check.py"
            SL_TEST_SCHEMA_TOOL="$<TARGET_FILE:sl-schema>" SL_TEST_SELF="$<TARGET_FILE:tools_schema_check>"
            SL_TEST_SCHEMA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/unit/tools")
    endif()
endif()
# sl-card's commands, refusals and usage errors, on cards made through sonar/kit/card/store.h below the build directory.
if(TARGET sl-card)
    sl_add_test(tools_card TIER unit SOURCES unit/tools/card_test.cpp LIBRARIES sonar::kit_card)
    if(TARGET tools_card)
        target_include_directories(tools_card PRIVATE unit/core)
        target_compile_definitions(tools_card PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_card"
            SL_TEST_CARD_TOOL="$<TARGET_FILE:sl-card>")
        add_dependencies(tools_card sl-card)
    endif()
    # The dolphin tier: sl-card's cards and files against Dolphin's own card code (dolphin/CMakeLists.txt).
    add_subdirectory(dolphin)
endif()
# sl-seam-audit's scan, policy and report, on files written below the build directory.
if(TARGET sl-seam-audit)
    sl_add_test(tools_seam_audit TIER unit SOURCES unit/tools/seam_audit_test.cpp
                "${PROJECT_SOURCE_DIR}/tools/seam-audit/audit.cpp" LIBRARIES sonar_core_internal)
    if(TARGET tools_seam_audit)
        target_include_directories(tools_seam_audit PRIVATE "${PROJECT_SOURCE_DIR}/tools/seam-audit" unit/core)
        target_compile_definitions(tools_seam_audit PRIVATE
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_seam_audit")
    endif()
endif()
# sl-replay's scripts, their recordings and refusals, and the binary, on files written below the build directory.
if(TARGET sl-replay)
    sl_add_test(tools_replay TIER unit SOURCES unit/tools/replay_test.cpp "${PROJECT_SOURCE_DIR}/tools/replay/script.cpp"
                LIBRARIES sonar_core_internal)
    if(TARGET tools_replay)
        target_include_directories(tools_replay PRIVATE "${PROJECT_SOURCE_DIR}/tools/replay" unit/core)
        target_compile_definitions(tools_replay PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_replay"
            SL_TEST_REPLAY_TOOL="$<TARGET_FILE:sl-replay>")
        add_dependencies(tools_replay sl-replay)
    endif()
endif()
# sl-capture's scenes, its run of a stand-in Dolphin that sends scripted MemoryWatcher fields and dumps and reads
# the pad pipe, its cache, its traces and its comparisons, on files written below the build directory. The stand-in is
# a POSIX program, as Dolphin's MemoryWatcher is.
if(TARGET sl-capture AND UNIX)
    sl_add_test(tools_capture TIER unit SOURCES unit/tools/capture_test.cpp
                "${PROJECT_SOURCE_DIR}/tools/capture/capture.cpp" LIBRARIES sonar::base ${SONAR_SDL3_TARGET})
    if(TARGET tools_capture)
        add_executable(tools_capture_standin unit/tools/capture_standin.cpp)
        sl_target_defaults(tools_capture_standin)
        target_include_directories(tools_capture PRIVATE "${PROJECT_SOURCE_DIR}/tools/capture" unit/core)
        target_compile_definitions(tools_capture PRIVATE
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_capture"
            SL_TEST_STANDIN="$<TARGET_FILE:tools_capture_standin>")
        add_dependencies(tools_capture tools_capture_standin)
    endif()
endif()
if(TARGET sonar_import)
    sl_add_test(tools_import TIER unit SOURCES unit/tools/import_test.cpp unit/tools/import_c.c
                LIBRARIES sonar::import sonar_core_internal)
    sl_add_test(core_fs_package TIER unit SOURCES unit/core/fs_package_test.cpp
                LIBRARIES sonar::import sonar_core_internal)
    foreach(test tools_import core_fs_package)
        if(TARGET ${test})
            target_include_directories(${test} PRIVATE "${PROJECT_SOURCE_DIR}/formats/gc/disc/tests" unit/core)
            target_compile_definitions(${test} PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/${test}")
        endif()
    endforeach()
    if(TARGET core_fs_package)
        target_compile_definitions(core_fs_package PRIVATE SL_TEST_PACKAGE_TOOL="$<TARGET_FILE:sl-package>")
        add_dependencies(core_fs_package sl-package)
    endif()
endif()
# The timestamp tool's analysis (tools/gpu_timestamps/gpu_timestamps.py), on the fixed rows in data/gpu_timestamps/.
if(TARGET sl_gpu_timestamps)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(NOT Python3_Interpreter_FOUND)
        message(STATUS "gpu_timestamps_analyze: no test, since Python 3 is not found")
    else()
        sl_add_test(gpu_timestamps_analyze TIER unit SOURCES unit/tools/gpu_timestamps_test.cpp)
    endif()
    if(TARGET gpu_timestamps_analyze)
        target_include_directories(gpu_timestamps_analyze PRIVATE unit/core)
        target_compile_definitions(gpu_timestamps_analyze PRIVATE
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/gpu_timestamps_analyze"
            SL_TEST_PYTHON="${Python3_EXECUTABLE}"
            SL_TEST_GPU_TIMESTAMPS="${PROJECT_SOURCE_DIR}/tools/gpu_timestamps/gpu_timestamps.py"
            SL_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data/gpu_timestamps")
    endif()
endif()
sl_add_test(core_input_profile TIER unit SOURCES unit/core/input_profile_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_input TIER unit SOURCES unit/core/input_test.cpp unit/core/input_c.c LIBRARIES sonar_core_internal)
if(TARGET core_input)
    target_compile_definitions(core_input PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/core_input")
endif()
sl_add_test(core_record TIER unit SOURCES unit/core/record_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_audio TIER unit SOURCES unit/core/audio_test.cpp unit/core/audio_c.c LIBRARIES sonar_core_internal)
sl_add_test(core_net TIER unit SOURCES unit/core/net_test.cpp unit/core/net_c.c LIBRARIES sonar_core_internal)
sl_add_test(core_audio_os TIER unit SOURCES unit/core/audio_os_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_render TIER unit SOURCES unit/core/render_test.cpp unit/core/render_c.c unit/core/texture_pack_test.cpp
            unit/core/classes_test.cpp unit/core/normals_test.cpp unit/core/shadows_test.cpp
            unit/core/caster_cull_test.cpp unit/core/reflections_test.cpp unit/core/ray_scene_test.cpp
            unit/core/hit_records_test.cpp unit/core/ray_cutouts_test.cpp unit/core/texture_effect_test.cpp
            LIBRARIES sonar_core_internal)
# The texture pack cases make user directories below the build directory; PNG files are read only through SDL3.
if(TARGET core_render)
    target_compile_definitions(core_render PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/core_render"
                                                   SONAR_TEST_PNG=$<BOOL:${SONAR_WITH_SDL3}>
                                                   SONAR_TEST_BASISU=$<BOOL:${SONAR_WITH_BASISU}>)
endif()
sl_add_test(core_render_capture TIER unit SOURCES unit/core/render_capture_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_material_cache TIER unit SOURCES unit/core/material_cache_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_view_ids TIER unit SOURCES unit/core/view_ids_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_panel_layout TIER unit SOURCES unit/core/panel_layout_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_os_thread TIER unit SOURCES unit/core/os_thread_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_os_queue TIER unit SOURCES unit/core/os_queue_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_os_alarm TIER unit SOURCES unit/core/os_alarm_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_os_time TIER unit SOURCES unit/core/os_time_test.cpp unit/core/os_c.c LIBRARIES sonar_core_internal)
# A reset's settings file is written only below the build directory.
if(TARGET core_os_time)
    target_compile_definitions(core_os_time PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/core_os_time")
endif()
sl_add_test(core_runtime TIER unit SOURCES unit/core/runtime_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_runtime_os TIER unit SOURCES unit/core/runtime_os_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_runtime_loop TIER unit SOURCES unit/core/runtime_loop_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_mem_arena TIER unit SOURCES unit/core/mem_arena_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_mem_image TIER unit SOURCES unit/core/mem_image_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_pacer TIER unit SOURCES unit/core/pacer_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_dynamic_resolution TIER unit SOURCES unit/core/dynamic_resolution_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_letterbox TIER unit SOURCES unit/core/letterbox_test.cpp LIBRARIES sonar_core_internal)
sl_add_test(core_fixed_sink TIER unit SOURCES unit/core/fixed_sink_test.cpp
            LIBRARIES sonar_core_internal sonar_gpu $<$<BOOL:${SONAR_WITH_UI}>:sonar_rmlui>)
if(SONAR_WITH_UI)
    sl_add_test(core_ui TIER unit SOURCES unit/core/ui_test.cpp unit/core/ui_c.c
                LIBRARIES sonar_core_internal sonar_rmlui)
    if(TARGET core_ui)
        target_compile_definitions(core_ui PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/core_ui"
                                                   SONAR_TEST_SDL3=$<BOOL:${SONAR_WITH_SDL3}>
                                                   SONAR_TEST_COMPACT_FONTS=$<BOOL:${SONAR_UI_COMPACT_FONTS}>)
    endif()
endif()
if(SONAR_WITH_SDL3)
    # SDL's dummy video driver and a virtual gamepad: no display server or pads needed. Real pads are hidden from
    # the test, and pads send events without window focus. Core's internals let a fake route stand in for the
    # overlay (runtime/window.hpp), and the platform layer changes a window's mode behind the window system's back.
    sl_add_test(core_window TIER unit SOURCES unit/core/window_test.cpp
                LIBRARIES sonar_core_internal sonar_platform ${SONAR_SDL3_TARGET})
    if(TEST core_window)
        set_tests_properties(core_window PROPERTIES ENVIRONMENT
            "SDL_VIDEO_DRIVER=dummy;SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=1;SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT=0x1234/0x5678;TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tsan.supp;LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp")
    endif()
    # SDL's dummy audio driver: it takes audio in real time and plays nothing, so no sound card or server is needed.
    # It links the platform layer too, to read the device's gain back (platform::audio_gain).
    sl_add_test(core_audio_device TIER unit SOURCES unit/core/audio_device_test.cpp
                LIBRARIES sonar::core sonar_platform)
    if(TEST core_audio_device)
        set_tests_properties(core_audio_device PROPERTIES ENVIRONMENT
            "SDL_AUDIO_DRIVER=dummy;TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tsan.supp;LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp")
    endif()
endif()
sl_add_test(gpu_formats TIER unit SOURCES unit/gpu/gpu_test.cpp LIBRARIES sonar_gpu)
# The gpu tier needs a GPU, and the present test a video driver that can present with it.
# Neither skips: on a host without them they fail, which is why the tier is not in the default list.
if(SONAR_WITH_SDL3)
    sl_add_test(gpu_device TIER gpu SOURCES gpu/device_test.cpp LIBRARIES sonar_gpu sonar::shaders)
    if(SONAR_WITH_GL)
        sl_add_test(gpu_gl TIER gpu SOURCES gpu/gl_device_test.cpp LIBRARIES sonar_gpu sonar::shaders)
    endif()
    # Its case for SDL's defragmentation runs only on an SDL that carries sonarlib's fixes, and its pipeline cache case
    # checks the cache there and its absence elsewhere (cmake/SonarSdl3.cmake).
    if(TARGET gpu_device)
        target_compile_definitions(gpu_device PRIVATE SONAR_TEST_SDL3_FIXES=$<BOOL:${SONAR_SDL3_FIXES}>
                                                      SONAR_TEST_PIPELINE_CACHE=$<BOOL:${SONAR_SDL3_PIPELINE_CACHE}>)
    endif()
    # Ray queries (D51): structures traced by a compute and a fragment shader, hit by hit against a CPU tracer; in a
    # build without SONAR_SDL3_RAYS, that no device has them. On Linux it runs again on lavapipe, which must be the
    # device it gets.
    if(SONAR_BUILD_SHADERS)
        sl_add_test(gpu_rays TIER gpu SOURCES gpu/rays_test.cpp LIBRARIES sonar_gpu sonar::shaders)
        if(TARGET gpu_rays)
            sonar_add_shaders(gpu_rays LIBRARY rays_test_shaders INCLUDE_DIRS gpu/rays
                              RAY_SOURCES gpu/rays/trace.comp.glsl gpu/rays/trace.frag.glsl gpu/rays/warp.comp.glsl)
            target_compile_definitions(gpu_rays PRIVATE SONAR_TEST_RAYS=$<BOOL:${SONAR_SDL3_RAYS}>)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                sl_add_test(gpu_rays_lavapipe TIER gpu COMMAND $<TARGET_FILE:gpu_rays>)
            endif()
        endif()
        # The GPU sink's ray structures (SL_RENDER_RAY_SCENE), traced through sl_render_trace_rays.
        sl_add_test(gpu_ray_scene TIER gpu SOURCES gpu/ray_scene_test.cpp LIBRARIES sonar::core)
        if(TARGET gpu_ray_scene)
            target_compile_definitions(gpu_ray_scene PRIVATE SONAR_TEST_RAYS=$<BOOL:${SONAR_SDL3_RAYS}>)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                sl_add_test(gpu_ray_scene_lavapipe TIER gpu COMMAND $<TARGET_FILE:gpu_ray_scene>)
            endif()
        endif()
    endif()
    # The material IR's programs drawn on the device: SPIR-V only, so not on Apple's platforms. On Linux
    # it runs again on lavapipe, and fails there when the device it gets is not llvmpipe.
    if(TARGET sonar_material_ir AND NOT APPLE)
        sl_add_test(gpu_material_ir TIER gpu SOURCES gpu/material_ir_test.cpp unit/material_ir/programs.cpp
                    LIBRARIES sonar_gpu sonar_material_ir)
        if(TARGET gpu_material_ir)
            target_include_directories(gpu_material_ir PRIVATE unit/material_ir)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            sl_add_test(gpu_material_ir_lavapipe TIER gpu COMMAND $<TARGET_FILE:gpu_material_ir>)
        endif()
        # Each classic material's native shaders against the general shader, a feature at a time, on Linux again on
        # lavapipe as gpu_material_ir is.
        if(SONAR_BUILD_SHADERS)
            sl_add_test(gpu_material_lowering TIER gpu SOURCES gpu/material_lowering_test.cpp
                        LIBRARIES sonar_core_internal sonar_gpu sonar_material_ir)
            if(TARGET gpu_material_lowering)
                target_compile_definitions(gpu_material_lowering PRIVATE SONAR_TEST_RAYS=$<BOOL:${SONAR_SDL3_RAYS}>)
            endif()
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                sl_add_test(gpu_material_lowering_lavapipe TIER gpu COMMAND $<TARGET_FILE:gpu_material_lowering>)
            endif()
        endif()
    endif()
    sl_add_test(gpu_present TIER gpu SOURCES gpu/present_test.cpp
                LIBRARIES sonar_core_internal sonar_gpu ${SONAR_SDL3_TARGET})
    sl_add_test(gpu_render TIER gpu SOURCES gpu/render_test.cpp LIBRARIES sonar::core)
    # The blend between ticks on the GPU against the CPU's, byte for byte, through the sink's test hook. On Linux
    # again with lavapipe as the only driver, so a second compiler's code gives the same bytes.
    if(SONAR_BUILD_SHADERS)
        sl_add_test(gpu_blend TIER gpu SOURCES gpu/blend_test.cpp LIBRARIES sonar_core_internal)
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
            sl_add_test(gpu_blend_lavapipe TIER gpu COMMAND $<TARGET_FILE:gpu_blend>)
        endif()
    endif()
    sl_add_test(gpu_gx_textures TIER gpu SOURCES gpu/gx_texture_test.cpp LIBRARIES sonar::fmt_gx sonar::kit_emu64)
    # Its texture pack case writes a pack in a user directory below the build directory, with the core tests' files;
    # its emu64 case reaches the kit's own texture.h.
    if(TARGET gpu_gx_textures)
        target_include_directories(gpu_gx_textures PRIVATE unit/core "${PROJECT_SOURCE_DIR}/kits/gc/emu64/src")
        target_compile_definitions(gpu_gx_textures PRIVATE
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/gpu_gx_textures")
    endif()
    # JUTResFont's glyphs through the jsys kit, against values worked by hand at RGBA8 and RGBA6.
    sl_add_test(gpu_jsys_text TIER gpu SOURCES gpu/jsys_text_test.cpp LIBRARIES sonar::kit_jsys)
    if(TARGET gpu_render)
        target_compile_definitions(gpu_render PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/gpu_render")
    endif()
    # Port goldens (goldens.h): captures served on the main thread for a game thread's frames, with nothing opened on
    # the desktop: a run's display is a virtual window.
    sl_add_test(gpu_goldens TIER gpu SOURCES gpu/goldens_test.cpp LIBRARIES sonar::core)
    if(TARGET gpu_goldens)
        target_compile_definitions(gpu_goldens PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/gpu_goldens")
    endif()
    # Measured runs (measure.h): each frame of a game thread presented once, or at a display's times in its tick, and
    # timed on the main thread, no window.
    sl_add_test(gpu_measure TIER gpu SOURCES gpu/measure_test.cpp LIBRARIES sonar::core)
    # Synthetic scenes against their goldens. SONAR_SCENES_UPDATE=1 rewrites them.
    # The GX scenes come through the front end, which sonarlib's tests may link.
    sl_add_test(gpu_scenes TIER gpu SOURCES scenes/scene.cpp scenes/image.cpp scenes/basic_scenes.cpp
                scenes/gx_scenes.cpp scenes/texture_scenes.cpp scenes/combiner_scenes.cpp scenes/copy_scenes.cpp
                scenes/blend_scenes.cpp scenes/picture_scenes.cpp scenes/effect_scenes.cpp scenes/shadow_scenes.cpp
                LIBRARIES sonar_core_internal $<TARGET_NAME_IF_EXISTS:sonar_material_ir>
                sonar::gx_frontend ${SONAR_SDL3_TARGET})
    if(TARGET gpu_scenes)
        # With the shaders built, the scenes are drawn natively, compared with the general shader and bisected
        # through the sink's test hook (render/gpu_sink.hpp).
        target_compile_definitions(gpu_scenes PRIVATE
            SONAR_SCENES_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/scenes/goldens"
            SONAR_SCENES_OUT_DIR="${CMAKE_CURRENT_BINARY_DIR}/scenes"
            SONAR_SCENES_NATIVE=$<AND:$<BOOL:${SONAR_BUILD_SHADERS}>,$<TARGET_EXISTS:sonar_material_ir>>)
    endif()
    # The FIFO-log oracle: a corpus of FIFO logs, which SONAR_CORPUS_DIR names when it runs, against Dolphin's
    # software renderer. It renders on the GPU sink as the scenes do.
    sl_add_test(oracle TIER corpus SOURCES oracle/oracle_test.cpp scenes/image.cpp
                LIBRARIES sonar::core sonar::gx_frontend ${SONAR_SDL3_TARGET})
    if(TARGET oracle)
        target_include_directories(oracle PRIVATE scenes)
        target_compile_definitions(oracle PRIVATE SONAR_ORACLE_OUT_DIR="${CMAKE_CURRENT_BINARY_DIR}/oracle-frames")
    endif()
    # The render budgets on the GPU sink, headless (synthetic/render_budget_test.cpp).
    sl_add_test(gpu_render_budget TIER gpu SOURCES synthetic/render_budget_test.cpp LIBRARIES sonar::core)
    if(TARGET gpu_render_budget)
        target_compile_definitions(gpu_render_budget PRIVATE SL_TEST_SINK=SL_RENDER_SINK_GPU
                                   SL_TEST_ENFORCE_BUDGETS=$<BOOL:${SONAR_PERF_BUDGETS}>)
    endif()
    # Virtual windows presenting the GPU sink's frames: no platform window opens. The sink's test hook switches a
    # present's passes (render/gpu_sink.hpp).
    sl_add_test(gpu_window TIER gpu SOURCES gpu/window_test.cpp LIBRARIES sonar_core_internal)
    if(TARGET gpu_window)
        target_compile_definitions(gpu_window PRIVATE
            SONAR_TEST_UI=$<AND:$<BOOL:${SONAR_WITH_UI}>,$<BOOL:${SONAR_BUILD_SHADERS}>>
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/gpu_window")
        if(SONAR_WITH_UI AND SONAR_BUILD_SHADERS)
            target_link_libraries(gpu_window PRIVATE sonar_rmlui) # the overlay's hooks (ui/ui.hpp)
        endif()
    endif()
    # The examples that draw (examples/), each running 60 ticks, a second, in a virtual window: no platform window
    # opens. Each exits 1 when no frame reached its window or the renderer refused a call.
    foreach(example IN ITEMS first game_thread)
        if(TARGET sonar_example_${example})
            sl_add_test(example_${example} TIER gpu COMMAND $<TARGET_FILE:sonar_example_${example}> 60)
        endif()
    endforeach()
    # The overlay's renderer, drawing into an offscreen target as it draws over a swapchain image.
    if(SONAR_WITH_UI AND SONAR_BUILD_SHADERS)
        sl_add_test(gpu_ui TIER gpu SOURCES gpu/ui_renderer_test.cpp LIBRARIES sonar_core_internal sonar_gpu)
    endif()
    # The Vulkan loader keeps its drivers loaded until exit: a driver unloaded at shutdown takes with it the references
    # to what it still holds, which LeakSanitizer then reports as leaks without names (lavapipe's, for one).
    foreach(test example_first example_game_thread gpu_blend gpu_blend_lavapipe gpu_device gpu_gl gpu_goldens gpu_gx_textures
             gpu_jsys_text gpu_material_ir gpu_material_ir_lavapipe gpu_material_lowering gpu_material_lowering_lavapipe
             gpu_measure gpu_present gpu_ray_scene gpu_ray_scene_lavapipe gpu_rays gpu_rays_lavapipe gpu_render
             gpu_render_budget gpu_scenes gpu_ui gpu_window oracle)
        if(TEST ${test})
            set_tests_properties(${test} PROPERTIES RUN_SERIAL ON ENVIRONMENT
                "TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tsan.supp;LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp;VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1")
        endif()
    endforeach()
    # The timestamp tool's layer under a real device: the test runs with it as an instance layer, writing its rows
    # below the build directory, and runs a child that ends with _Exit under it too.
    if(TARGET sl_gpu_timestamps)
        sl_add_test(gpu_timestamps_layer TIER gpu SOURCES gpu/gpu_timestamps_test.cpp LIBRARIES sonar_gpu)
    endif()
    if(TARGET gpu_timestamps_layer)
        add_executable(gpu_timestamps_exit gpu/gpu_timestamps_exit.cpp)
        sl_target_defaults(gpu_timestamps_exit)
        target_link_libraries(gpu_timestamps_exit PRIVATE sonar_gpu)
        target_compile_definitions(gpu_timestamps_layer PRIVATE
            SL_TEST_TIMESTAMPS_EXIT="$<TARGET_FILE:gpu_timestamps_exit>")
        add_dependencies(gpu_timestamps_layer sl_gpu_timestamps gpu_timestamps_exit)
        set_tests_properties(gpu_timestamps_layer PROPERTIES RUN_SERIAL ON ENVIRONMENT
            "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp;VK_LOADER_DISABLE_DYNAMIC_LIBRARY_UNLOADING=1;TSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/tsan.supp")
        set_property(TEST gpu_timestamps_layer APPEND PROPERTY ENVIRONMENT
            "VK_ADD_LAYER_PATH=$<TARGET_FILE_DIR:sl_gpu_timestamps>"
            "VK_INSTANCE_LAYERS=VK_LAYER_SONAR_gpu_timestamps"
            "GPU_TIMESTAMPS_OUT=${CMAKE_CURRENT_BINARY_DIR}/tmp/gpu_timestamps_layer/rows")
    endif()
    # The present test's offscreen windows need headless surfaces: on Linux, lavapipe's, where it is installed.
    # Elsewhere it fails unless SONAR_GPU_TEST_VIDEO_DRIVER names a display's driver.
    if((TEST gpu_present OR TEST gpu_material_ir_lavapipe OR TEST gpu_material_lowering_lavapipe
        OR TEST gpu_rays_lavapipe OR TEST gpu_ray_scene_lavapipe)
       AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_file(SONAR_LAVAPIPE_ICD NAMES lvp_icd.x86_64.json lvp_icd.json PATHS /usr/share/vulkan/icd.d NO_DEFAULT_PATH)
        foreach(test gpu_material_ir_lavapipe gpu_material_lowering_lavapipe gpu_rays_lavapipe gpu_ray_scene_lavapipe)
            if(TEST ${test})
                set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "SONAR_GPU_TEST_DEVICE=llvmpipe")
                if(SONAR_LAVAPIPE_ICD)
                    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD}")
                endif()
            endif()
        endforeach()
        # The blend's variant names lavapipe's ICD as the only one even where it is missing: no driver loads, and it
        # fails instead of running on another device.
        if(TEST gpu_blend_lavapipe)
            set_property(TEST gpu_blend_lavapipe APPEND PROPERTY ENVIRONMENT
                "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD};SONAR_GPU_TEST_VIDEO_DRIVER=offscreen")
        endif()
        if(SONAR_LAVAPIPE_ICD AND TEST gpu_present)
            set_property(TEST gpu_present APPEND PROPERTY ENVIRONMENT "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD}")
            # The goldens render there too, a display of theirs being a virtual window.
            if(TEST gpu_goldens)
                set_property(TEST gpu_goldens APPEND PROPERTY ENVIRONMENT
                    "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD};SDL_VIDEO_DRIVER=offscreen")
            endif()
            if(TEST gpu_measure)
                set_property(TEST gpu_measure APPEND PROPERTY ENVIRONMENT
                    "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD};SDL_VIDEO_DRIVER=offscreen")
            endif()
            # The virtual window test needs no display server there either.
            if(TEST gpu_window)
                set_property(TEST gpu_window APPEND PROPERTY ENVIRONMENT
                    "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD};SONAR_GPU_TEST_VIDEO_DRIVER=offscreen")
            endif()
            # Nor do the examples' virtual windows, which take SDL's video driver as a program does.
            foreach(test example_first example_game_thread)
                if(TEST ${test})
                    set_property(TEST ${test} APPEND PROPERTY ENVIRONMENT
                        "VK_DRIVER_FILES=${SONAR_LAVAPIPE_ICD};SDL_VIDEO_DRIVER=offscreen")
                endif()
            endforeach()
        endif()
    endif()
endif()
# State dumps read the test's own executable, so they run where dumps are written: ELF hosts.
if(CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
    sl_add_test(core_dump TIER unit SOURCES unit/core/dump_test.cpp LIBRARIES sonar_core_internal)
    if(TARGET core_dump)
        target_include_directories(core_dump PRIVATE "${PROJECT_SOURCE_DIR}/tools/common")
        target_compile_definitions(core_dump PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/core_dump")
    endif()
endif()
# State hashes run on every host; their case with a dump, on ELF hosts only.
sl_add_test(core_state TIER unit SOURCES unit/core/state_test.cpp LIBRARIES sonar_core_internal)
if(TARGET core_state)
    target_compile_definitions(core_state PRIVATE SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/core_state")
endif()

# The built-in shaders (cmake/SonarShaders.cmake): the embedded library, then every output file through its
# format's validator where the host has one.
if(TARGET sonar_shaders)
    sl_add_test(shaders_library TIER unit SOURCES unit/shaders/library_test.cpp LIBRARIES sonar::shaders)
    # The exact float paths of the mesh, particle and combiner shaders.
    sl_add_test(shaders_precise TIER unit SOURCES unit/shaders/precise_test.cpp LIBRARIES sonar::shaders)
    if(TARGET shaders_library)
        set(_sl_test_dxil 0)
        if(SONAR_SHADERS_BUILD_DXIL)
            set(_sl_test_dxil 1)
        endif()
        target_compile_definitions(shaders_library PRIVATE SONAR_TEST_SHADERS_DXIL=${_sl_test_dxil}
            SONAR_TEST_SHADERS_MSL=$<BOOL:${SONAR_SHADERS_MSL}> SONAR_TEST_SHADERS_GLSL=$<BOOL:${SONAR_SHADERS_GLSL}>
            SONAR_TEST_SHADERS_ESSL=$<BOOL:${SONAR_SHADERS_ESSL}>)
    endif()
    sl_add_test(shaders_validate TIER unit COMMAND "${CMAKE_COMMAND}"
                "-DMANIFESTS=$<TARGET_PROPERTY:sonar_shaders,SONAR_SHADER_MANIFESTS>" -DGLSLANG=${SONAR_GLSLANG}
                -DSPIRV_VAL=${SONAR_SPIRV_VAL} -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_shaders.cmake")
endif()

# The material IR: its validation, and its SPIR-V writer's modules through spirv-val.
if(TARGET sonar_material_ir)
    sl_add_test(material_ir_validate TIER unit SOURCES unit/material_ir/validate_test.cpp unit/material_ir/programs.cpp
                LIBRARIES sonar_material_ir)
    sl_add_test(material_ir_glsl TIER unit SOURCES unit/material_ir/glsl_test.cpp unit/material_ir/programs.cpp
                LIBRARIES sonar_material_ir)
    sl_add_test(material_ir_msl TIER unit SOURCES unit/material_ir/msl_test.cpp unit/material_ir/programs.cpp
                LIBRARIES sonar_material_ir)
    sl_add_test(material_ir_spirv TIER unit SOURCES unit/material_ir/spirv_test.cpp unit/material_ir/programs.cpp
                LIBRARIES sonar_material_ir)
    if(TARGET material_ir_spirv)
        target_include_directories(material_ir_spirv PRIVATE unit/core)
        target_compile_definitions(material_ir_spirv PRIVATE SL_TEST_SPIRV_VAL="${SONAR_SPIRV_VAL}"
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/material_ir_spirv")
        if(SONAR_SPIRV_VAL_DEPENDS)
            add_dependencies(material_ir_spirv ${SONAR_SPIRV_VAL_DEPENDS})
        endif()
    endif()
endif()

# The lowering of classic materials: its programs and modules from a corpus of records, and its cost.
if(TARGET sonar_material_ir)
    sl_add_test(material_lowering TIER unit SOURCES unit/core/material_lowering_test.cpp
                LIBRARIES sonar_core_internal sonar_material_ir)
    if(TARGET material_lowering)
        target_include_directories(material_lowering PRIVATE unit/core unit/material_ir)
        target_compile_definitions(material_lowering PRIVATE SL_TEST_SPIRV_VAL="${SONAR_SPIRV_VAL}"
            SONAR_TEST_TMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/tmp/material_lowering"
            SONAR_TEST_SCENE_RECORDS="${CMAKE_CURRENT_SOURCE_DIR}/data/material_lowering/scenes.txt")
        if(SONAR_SPIRV_VAL_DEPENDS)
            add_dependencies(material_lowering ${SONAR_SPIRV_VAL_DEPENDS})
        endif()
    endif()
    sl_add_test(material_lowering_budget TIER synthetic SOURCES synthetic/material_lowering_budget_test.cpp
                LIBRARIES sonar_core_internal sonar_material_ir)
    if(TARGET material_lowering_budget)
        target_include_directories(material_lowering_budget PRIVATE unit/core)
        target_compile_definitions(material_lowering_budget PRIVATE
            SL_TEST_ENFORCE_BUDGETS=$<BOOL:${SONAR_PERF_BUDGETS}>)
    endif()
endif()

if(SONAR_INSTALL)
    # The installed package, found by a port's build (tests/package, cmake/SonarInstall.cmake). A shared build's has
    # libsonar, and its pkg-config file builds a program too when pkg-config is found.
    if(SONAR_BUILD_SHARED)
        find_program(SONAR_PKG_CONFIG NAMES pkgconf pkg-config DOC "pkg-config, for the package test")
    endif()
    sl_add_test(package TIER unit COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${CMAKE_BINARY_DIR} -DCONFIG=$<CONFIG>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/package "-DGENERATOR=${CMAKE_GENERATOR}"
                -DC_COMPILER=${CMAKE_C_COMPILER} -DCXX_COMPILER=${CMAKE_CXX_COMPILER} "-DC_FLAGS=${CMAKE_C_FLAGS}"
                "-DCXX_FLAGS=${CMAKE_CXX_FLAGS}" "-DLINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}"
                -DVERSION=${PROJECT_VERSION} -DBINDIR=${CMAKE_INSTALL_BINDIR} -DLIBDIR=${CMAKE_INSTALL_LIBDIR}
                -DSHARED=${SONAR_BUILD_SHARED} -DSOVERSION=${SONAR_SOVERSION} "-DPKG_CONFIG=${SONAR_PKG_CONFIG}"
                -DBUILD_TOOLS=${SONAR_BUILD_TOOLS}
                -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_package.cmake")
endif()
# libsonar's exports against its headers and abi/libsonar.exports (cmake/scripts/check_exports.cmake). ELF hosts.
if(TARGET sonar_shared AND UNIX AND NOT APPLE AND CMAKE_NM)
    list(JOIN SONAR_PUBLIC_HEADER_DIRS "|" header_dirs)
    sl_add_test(abi_exports TIER unit COMMAND "${CMAKE_COMMAND}" -DNM=${CMAKE_NM} -DLIBRARY=$<TARGET_FILE:sonar_shared>
                -DLIST=${PROJECT_SOURCE_DIR}/abi/libsonar.exports -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
                "-DHEADER_DIRS=${header_dirs}" -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_exports.cmake")
endif()
# libsonar's interface against its baseline in abi/ (cmake/scripts/check_abi.py). It reads the types from the debug
# information, so a build without -g has no test.
if(TARGET sonar_shared)
    get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" build_type)
    if(NOT SONAR_ABI_CHECK_COMMAND OR NOT SONAR_ABIDIFF)
        message(STATUS "abi_check: no test, since libabigail's abidw and abidiff, Python 3 or an ELF host are missing")
    elseif(NOT EXISTS "${SONAR_ABI_BASELINE}")
        message(STATUS "abi_check: no test, since abi/ has no baseline for this platform: ${SONAR_ABI_BASELINE}")
    elseif(NOT multi_config AND NOT " ${CMAKE_CXX_FLAGS} ${CMAKE_CXX_FLAGS_${build_type}} " MATCHES " -g")
        message(STATUS "abi_check: no test, since this build has no debug information")
    else()
        sl_add_test(abi_check TIER unit COMMAND ${SONAR_ABI_CHECK_COMMAND} --abidiff "${SONAR_ABIDIFF}"
                    --work-dir "${CMAKE_CURRENT_BINARY_DIR}/abi_check")
        if(TEST abi_check)
            set_tests_properties(abi_check PROPERTIES SKIP_RETURN_CODE 77)
        endif()
    endif()
endif()

# The documentation, as the docs target writes it (cmake/SonarDocs.cmake): any warning Doxygen gives fails it, such as
# a public name without its comment or a broken link in a guide.
if(SONAR_DOXYFILE)
    sl_add_test(api_docs TIER unit COMMAND Doxygen::doxygen "${SONAR_DOXYFILE}")
    if(TEST api_docs)
        set_tests_properties(api_docs PROPERTIES WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
    endif()
else()
    message(STATUS "api_docs: no test, since Doxygen 1.10 or newer is missing")
endif()

# The saves example (examples/saves), with its user directories in the build tree, never the player's.
if(TARGET sonar_example_saves)
    sl_add_test(example_saves TIER unit COMMAND $<TARGET_FILE:sonar_example_saves>
                "${CMAKE_CURRENT_BINARY_DIR}/tmp/example_saves")
endif()
# Each code block a guide marks as an example's is that example's code (cmake/scripts/check_guide_examples.cmake).
sl_add_test(guide_examples TIER unit COMMAND "${CMAKE_COMMAND}" -DSOURCE_DIR=${PROJECT_SOURCE_DIR}
            -P "${PROJECT_SOURCE_DIR}/cmake/scripts/check_guide_examples.cmake")

find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
    sl_add_test(repo_hygiene TIER unit COMMAND "${CMAKE_COMMAND}" -DGIT=${GIT_EXECUTABLE}
                -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -P "${PROJECT_SOURCE_DIR}/cmake/scripts/hygiene.cmake")
endif()
# Every C and C++ file is as clang-format writes it (cmake/SonarDevTools.cmake).
sonar_format_test_command(format_command)
if(format_command)
    sl_add_test(repo_format TIER unit COMMAND ${format_command})
endif()

# A port's build from a decompilation's units (cmake/SonarDecomp.cmake), on a fixture objdiff.json. Reading one needs
# Python 3, as the decompilations' own builds do.
find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(fixture "${CMAKE_CURRENT_SOURCE_DIR}/unit/decomp/fixture")
    sonar_decomp_read_units(PREFIX SL_FIXTURE OBJDIFF "${fixture}/objdiff.json")
    sl_add_test(decomp_units TIER unit SOURCES unit/decomp/decomp_test.cpp)
    if(TARGET decomp_units)
        sonar_decomp_add_units(decomp_units PREFIX SL_FIXTURE ROOT "${fixture}"
                               UNITS main/signed_char main/unsigned_char module/unit DROP_DEFINES MUST_MATCH)
        set(read "")
        foreach(pair "UNITS=UNITS" "STUB_LANGUAGE=UNIT_main/stub_LANGUAGE"
                "MISSING_SOURCE=UNIT_main/not_decompiled_SOURCE" "UNIT_FP_CONTRACT=UNIT_module/unit_FP_CONTRACT"
                "SIGNED_FP_CONTRACT=UNIT_main/signed_char_FP_CONTRACT" "SIGNED_COMPLETE=UNIT_main/signed_char_COMPLETE"
                "UNSIGNED_COMPLETE=UNIT_main/unsigned_char_COMPLETE"
                "UNSIGNED_DEFINES=UNIT_main/unsigned_char_DEFINES")
            string(REPLACE "=" ";" pair "${pair}")
            list(GET pair 0 macro)
            list(GET pair 1 variable)
            string(APPEND read "#define SL_TEST_${macro} \"${SL_FIXTURE_${variable}}\"\n")
        endforeach()
        file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/decomp_read/decomp_read.h" "${read}")
        target_include_directories(decomp_units PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/decomp_read")
    endif()

    # A port in a repository of its own on a decompilation it never edits (tools/port/sl_port.py,
    # cmake/SonarPort.cmake), on a fixture decompilation and port. Needs Python 3.11 for tomllib,
    # git, and clang's Python bindings with their library.
    if(Python3_VERSION VERSION_LESS 3.11)
        message(STATUS "tools_port: no test, since Python ${Python3_VERSION} is older than 3.11")
    elseif(NOT GIT_FOUND)
        message(STATUS "tools_port: no test, since git is not found")
    else()
        execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import tomllib, clang.cindex; clang.cindex.Index.create()"
                        RESULT_VARIABLE result OUTPUT_QUIET ERROR_QUIET)
        if(NOT result EQUAL 0)
            message(STATUS "tools_port: no test, since clang's Python bindings (clang.cindex) or libclang do not load")
        else()
            sl_add_test(tools_port TIER unit COMMAND "${Python3_EXECUTABLE}"
                        "${CMAKE_CURRENT_SOURCE_DIR}/unit/port/test_sl_port.py")
            if(TEST tools_port)
                set_tests_properties(tools_port PROPERTIES ENVIRONMENT
                    "SL_TEST_CMAKE=${CMAKE_COMMAND};SL_TEST_GENERATOR=${CMAKE_GENERATOR};SL_TEST_C_COMPILER=${CMAKE_C_COMPILER};SL_TEST_CXX_COMPILER=${CMAKE_CXX_COMPILER};SL_TEST_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM};SL_TEST_NM=${CMAKE_NM};SL_TEST_TMP_DIR=${CMAKE_CURRENT_BINARY_DIR}/tmp/tools_port")
            endif()
        endif()
    endif()
endif()

sl_add_test(render_budget TIER synthetic SOURCES synthetic/render_budget_test.cpp LIBRARIES sonar_core_internal)
if(TARGET render_budget AND SONAR_PERF_BUDGETS)
    target_compile_definitions(render_budget PRIVATE SL_TEST_ENFORCE_BUDGETS=1)
endif()
sl_add_test(audio_budget TIER synthetic SOURCES synthetic/audio_budget_test.cpp LIBRARIES sonar::core)
if(TARGET audio_budget AND SONAR_PERF_BUDGETS)
    target_compile_definitions(audio_budget PRIVATE SL_TEST_ENFORCE_BUDGETS=1)
endif()
sl_add_test(time_budget TIER synthetic SOURCES synthetic/time_budget_test.cpp LIBRARIES sonar::base)
if(TARGET time_budget AND SONAR_PERF_BUDGETS)
    target_compile_definitions(time_budget PRIVATE SL_TEST_ENFORCE_BUDGETS=1)
endif()
# tick30, the frame-rate sweep's and the state dumps' test program: a 30 Hz game in callback mode on the null sink.
# Its game code is a library, so the sweep runs it in-process; the dumps run the program.
if("synthetic" IN_LIST SONAR_TEST_TIERS)
    add_library(sonar_test_tick30 STATIC synthetic/tick30/scene.c)
    target_include_directories(sonar_test_tick30 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/synthetic/tick30")
    target_link_libraries(sonar_test_tick30 PUBLIC sonar::core)
    sl_target_defaults(sonar_test_tick30)
    add_executable(tick30 synthetic/tick30/main.c)
    target_link_libraries(tick30 PRIVATE sonar_test_tick30)
    sl_target_defaults(tick30)
    # The game's state is its tick30_* globals; the rest is the loop's bookkeeping, which points into main's stack.
    if(TARGET sl-symbols)
        sonar_add_symbol_manifest(tick30 INCLUDE "tick30_*")
    endif()
endif()
sl_add_test(sweep_tick30 TIER synthetic SOURCES synthetic/sweep_tick30_test.cpp LIBRARIES sonar_test_tick30)
sl_add_test(sweep_scene TIER synthetic SOURCES synthetic/sweep_scene_test.cpp LIBRARIES sonar::core)
if(TARGET sl-dump-compare AND CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
    sl_add_test(dump_tick30 TIER synthetic COMMAND "${CMAKE_COMMAND}" -DTICK30=$<TARGET_FILE:tick30>
                -DCOMPARE=$<TARGET_FILE:sl-dump-compare> -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/dump_tick30
                -P "${CMAKE_CURRENT_SOURCE_DIR}/synthetic/dump_tick30.cmake")
endif()

# A profile-guided build's training: the budget runs, the library's own loads of a game's frames and
# mix, train a SONAR_PROFILE=GENERATE build by ctest -L profile_training, beside any a port adds.
foreach(test IN ITEMS render_budget gpu_render_budget audio_budget)
    if(TEST ${test})
        sonar_profile_train_with(${test})
    endif()
endforeach()
