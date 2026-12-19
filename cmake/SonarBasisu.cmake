# SPDX-License-Identifier: GPL-3.0-or-later
# basis_universal's transcoder (third_party/basisu) as the static library sonar_basisu, for the BC7 levels of a texture
# pack's replacements: its BC7 decoder and its encoder, bc7f. Built without sonarlib's warning set, as RmlUi is, its
# headers system headers to sonarlib. Every transcoder format sonarlib does not use is left out; XUASTC, which holds
# bc7f, and the ASTC and UASTC code it needs stay in. Sections apart, so a link that collects garbage keeps only what is
# called.

add_library(sonar_basisu STATIC "${PROJECT_SOURCE_DIR}/third_party/basisu/transcoder/basisu_transcoder.cpp")
target_include_directories(sonar_basisu SYSTEM PUBLIC
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/third_party/basisu/transcoder>")
target_compile_definitions(sonar_basisu PUBLIC
    BASISD_SUPPORT_KTX2=0 BASISD_SUPPORT_KTX2_ZSTD=0 BASISD_SUPPORT_DXT1=0 BASISD_SUPPORT_DXT5A=0
    BASISD_SUPPORT_PVRTC1=0 BASISD_SUPPORT_PVRTC2=0 BASISD_SUPPORT_ETC2_EAC_A8=0 BASISD_SUPPORT_ETC2_EAC_RG11=0
    BASISD_SUPPORT_ATC=0 BASISD_SUPPORT_FXT1=0 BASISD_SUPPORT_BC7_MODE5=0)
set_target_properties(sonar_basisu PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(sonar_basisu PRIVATE /W0 /utf-8 /fp:precise /Gy)
else()
    target_compile_options(sonar_basisu PRIVATE -w -ffp-contract=off -ffunction-sections -fdata-sections)
endif()
