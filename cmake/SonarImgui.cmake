# Dear ImGui for the overlay (the ui module): a pinned release built from source as the static library
# sonar_imgui, with sonarlib's configuration (src/imgui/sonar_imconfig.h). Installed ImGui packages are not used,
# since the configuration changes ImGui's types and names; FETCHCONTENT_SOURCE_DIR_IMGUI may name a local copy of
# the same release for builds without network access.

set(SONAR_IMGUI_VERSION 1.93.0)
set(SONAR_IMGUI_SHA256 f7bf6bc76e5d79d40d751096663e6c5d18daf08129dd52e7f7b09e4251c8eeee)

if(NOT SONAR_FETCH_IMGUI AND NOT FETCHCONTENT_SOURCE_DIR_IMGUI)
    message(FATAL_ERROR "sonarlib: the overlay needs Dear ImGui ${SONAR_IMGUI_VERSION}. Set SONAR_FETCH_IMGUI=ON "
                        "to download it, FETCHCONTENT_SOURCE_DIR_IMGUI to a copy of it, or SONAR_WITH_UI=OFF to "
                        "build without the overlay.")
endif()

message(STATUS "sonarlib: building Dear ImGui ${SONAR_IMGUI_VERSION} from source")
include(FetchContent)
FetchContent_Declare(imgui
    URL "https://github.com/ocornut/imgui/archive/refs/tags/v${SONAR_IMGUI_VERSION}.tar.gz"
    URL_HASH SHA256=${SONAR_IMGUI_SHA256})
# ImGui has no CMake build of its own: populate only, and build the core files below.
FetchContent_MakeAvailable(imgui)

add_library(sonar_imgui STATIC
    "${imgui_SOURCE_DIR}/imgui.cpp"
    "${imgui_SOURCE_DIR}/imgui_draw.cpp"
    "${imgui_SOURCE_DIR}/imgui_tables.cpp"
    "${imgui_SOURCE_DIR}/imgui_widgets.cpp"
    "${PROJECT_SOURCE_DIR}/src/imgui/sonar_imgui.cpp")
add_library(sonar::imgui ALIAS sonar_imgui)
# ImGui's headers are system headers to sonarlib, so its warnings never fail sonarlib's -Werror build; its own
# sources build without sonarlib's warning set. Floating-point contraction stays off, as everywhere else.
target_include_directories(sonar_imgui SYSTEM PUBLIC
    "$<BUILD_INTERFACE:${imgui_SOURCE_DIR}>" "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/src/imgui>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/sonar/imgui>")
target_compile_definitions(sonar_imgui PUBLIC IMGUI_USER_CONFIG="sonar_imconfig.h")
target_link_libraries(sonar_imgui PRIVATE sonar::base)
set_target_properties(sonar_imgui PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
if(MSVC)
    target_compile_options(sonar_imgui PRIVATE /W0 /utf-8 /fp:precise)
else()
    target_compile_options(sonar_imgui PRIVATE -w -ffp-contract=off)
endif()
