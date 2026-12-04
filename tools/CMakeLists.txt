# SPDX-License-Identifier: GPL-3.0-or-later
# Host tools: command lines over library code, built for the machine running the build. They may use base and core's
# internals. sl-schema, sl-seam-audit, sl-disc, sl-card, sl-package and sonar::import install with the package as
# its Tools component (cmake/SonarInstall.cmake); sl-symbols, sl-dump-compare, sl-replay, sl-capture and
# gpu_timestamps are development tools, which do not install, like the headers in sonar/dev/.
add_executable(sl-symbols symbols/main.cpp)
add_executable(sl-dump-compare dump_compare/main.cpp)
foreach(tool sl-symbols sl-dump-compare)
    target_include_directories(${tool} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common")
    target_link_libraries(${tool} PRIVATE sonar_core_internal)
    sl_target_defaults(${tool})
endforeach()
add_executable(sl-disc disc/main.cpp)
target_link_libraries(sl-disc PRIVATE sonar::fmt_disc)
sl_target_defaults(sl-disc)
# sl-schema: a schema into C converters (cmake/SonarTools.cmake, sonar_add_schema).
add_executable(sl-schema schema/main.cpp schema/schema.cpp)
sl_target_defaults(sl-schema)
# sl-seam-audit: a port's translation units against its policy of seam files.
add_executable(sl-seam-audit seam-audit/main.cpp seam-audit/audit.cpp)
target_link_libraries(sl-seam-audit PRIVATE sonar_core_internal)
sl_target_defaults(sl-seam-audit)
# sl-replay: an input recording built from a script of a controller's connections, presses and moves.
add_executable(sl-replay replay/main.cpp replay/script.cpp)
target_link_libraries(sl-replay PRIVATE sonar_core_internal)
sl_target_defaults(sl-replay)
# sl-capture: a game's frames from Dolphin, picked by the game's own variables, and a port's frames compared with
# them. Its dolphin and trace commands run on POSIX hosts only, for MemoryWatcher's Unix socket; SDL3 reads and writes
# the PNGs.
if(SONAR_WITH_SDL3)
    add_executable(sl-capture capture/main.cpp capture/capture.cpp)
    target_link_libraries(sl-capture PRIVATE sonar::base ${SONAR_SDL3_TARGET})
    sl_target_defaults(sl-capture)
endif()
# sl-package: lists, verifies and extracts the packages sonar::import writes.
add_executable(sl-package package/main.cpp)
target_link_libraries(sl-package PRIVATE sonar_core_internal)
sl_target_defaults(sl-package)
# sl-card: the memory cards in a port's save store, moved to and from Dolphin's (sonar/kit/card/store.h).
add_executable(sl-card card/main.cpp)
target_link_libraries(sl-card PRIVATE sonar_core_internal sonar::kit_card)
sl_target_defaults(sl-card)
# The installed tools, named sonar::<tool> here as in the package, so cmake/SonarTools.cmake's functions run them
# the same way in both. Each answers --help and --version given alone (common/tool_options.hpp).
foreach(tool sl-schema sl-seam-audit sl-disc sl-card sl-package)
    add_executable(sonar::${tool} ALIAS ${tool})
    target_include_directories(${tool} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/common" "${SONAR_GENERATED_INCLUDE_DIR}")
endforeach()
# sonar::import: the generic half of a port's importer, a host program of the port's (sonar/import.h). It uses
# core's internal file and package code, linked through sonar::core so the installed library can name it.
add_library(sonar_import STATIC import/import.cpp import/walk.cpp)
add_library(sonar::import ALIAS sonar_import)
target_include_directories(sonar_import PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/import/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>" PRIVATE "${PROJECT_SOURCE_DIR}/src/core")
target_link_libraries(sonar_import PUBLIC sonar::base PRIVATE sonar::fmt_disc sonar::core)
sl_target_defaults(sonar_import)
# gpu_timestamps: a program's GPU time by the GPU's own clock, a Vulkan layer and its analysis. Linux only.
add_subdirectory(gpu_timestamps)
# sl-shader-cross (shader_cross/) is not built here. cmake/SonarShaders.cmake builds it as a separate project, so it
# gets the pinned SPIRV-Cross and none of this build's flags.
