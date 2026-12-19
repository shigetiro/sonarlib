# SPDX-License-Identifier: GPL-3.0-or-later
# base: allocators, containers, hashing, math, endian, logging, jobs, embedded shader blobs. Depends on the C and C++
# standard libraries and the OS's threads, time and intrinsics, which its headers do not expose; xxHash is vendored and
# private.
add_library(sonar_base STATIC
    adpcm.cpp
    alloc.cpp
    hash.cpp
    jobs.cpp
    legacy_fp.cpp
    log.cpp
    math.cpp
    rate.cpp
    sha1.cpp
    shader_blob.cpp
    sized.cpp
    time.cpp
)
add_library(sonar::base ALIAS sonar_base)
target_include_directories(sonar_base
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>" "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE "${PROJECT_SOURCE_DIR}/third_party/xxhash")
target_link_libraries(sonar_base PUBLIC Threads::Threads "$<BUILD_INTERFACE:sonar_profile>")
# A profile-generating build wraps the quick exits, so a run that ends by one writes its counts (SonarProfile.cmake).
if(SONAR_PROFILE STREQUAL "GENERATE" AND NOT APPLE)
    target_sources(sonar_base PRIVATE profile_exit.c)
endif()
# Its installed archives count too, so whatever links them takes the compiler's counting runtime.
if(SONAR_PROFILE STREQUAL "GENERATE")
    target_link_options(sonar_base INTERFACE "$<INSTALL_INTERFACE:-fprofile-generate>")
endif()
sl_target_defaults(sonar_base)

# legacy: what a port's game units compile with: CodeWarrior's extensions and intrinsics from sonar/legacy/compiler.h,
# the console's math library's names from sonar/legacy/libm.h and its C library's where it differs from the host's from
# sonar/legacy/libc.h, included before each C and C++ source, and the exact-sim flags. GCC and Clang only; on MSVC it is empty.
# sl_legacy_usage gives a target these as its usage requirements; a shared build gives them to its own sonar::legacy
# too (cmake/SonarLibrary.cmake).
function(sl_legacy_usage target)
    target_compile_features(${target} INTERFACE c_std_11 cxx_std_20)
    if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(${target} INTERFACE
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include sonar/legacy/compiler.h>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include sonar/legacy/libm.h>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include sonar/legacy/libc.h>"
            # -fno-strict-overflow is -fwrapv and -fwrapv-pointer: signed sums and pointers wrap, as the console's did.
            # A header before a block, reached as &p[-sizeof(header)], adds the index as a 64-bit unsigned offset, which
            # Clang otherwise marks as not wrapping (Clang 23 does). A Clang older than -fwrapv-pointer takes it as
            # -fwrapv alone.
            "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-strict-overflow;-fno-strict-aliasing;-fno-delete-null-pointer-checks>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>"
            "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror=int-to-pointer-cast;-Werror=return-type>"
            "$<$<COMPILE_LANGUAGE:C>:-Werror=pointer-to-int-cast>"
            "$<$<COMPILE_LANGUAGE:CXX>:-Wno-narrowing>"
            # CodeWarrior tests what a class's operator new returns and runs no constructor on null, which a game's
            # pools return when full; GCC and Clang assume an operator new not declared noexcept never returns null.
            "$<$<COMPILE_LANGUAGE:CXX>:-fcheck-new>"
            "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU>>:-fno-devirtualize-speculatively>"
            # A union whose members are named like the types they hold, as the decompilation writes the SDK's
            # PPCWGPipe (u8 u8; f32 f32;), is ill-formed with no diagnostic required. CodeWarrior and Clang take it;
            # GCC rejects it, and since GCC 13 this flag turns that off.
            "$<$<COMPILE_LANG_AND_ID:CXX,GNU>:-Wno-changes-meaning>")
    endif()
endfunction()
# legacy's runtime: CodeWarrior's runtime helpers, by their own names with C linkage (sonar/legacy/runtime.h), and
# MSL's string copies that sonar/legacy/libc.h names. They are the compiler's runtime and the console's C library, not
# sonarlib's API, so a shared build keeps them in this static library too.
add_library(sonar_legacy_runtime STATIC legacy_runtime.cpp legacy_libc.cpp)
target_include_directories(sonar_legacy_runtime
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>" "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
sl_target_defaults(sonar_legacy_runtime)

add_library(sonar_legacy INTERFACE)
add_library(sonar::legacy ALIAS sonar_legacy)
target_link_libraries(sonar_legacy INTERFACE sonar::base sonar_legacy_runtime)
sl_legacy_usage(sonar_legacy)
