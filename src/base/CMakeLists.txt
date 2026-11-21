# base: allocators, containers, hashing, math, endian, logging, jobs, embedded shader blobs. Depends on the C and
# C++ standard libraries and the OS's threads, time and intrinsics, which its headers do not expose (architecture.md
# rule 1); xxHash is vendored and private.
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

# legacy: what a port's game units compile with (porting-model.md, Types and compiler rules): CodeWarrior's
# extensions and intrinsics from sonar/legacy_compiler.h and the console's math library's names from
# sonar/legacy_libm.h, included before each C and C++ source, and the exact-sim flags. GCC and Clang only; on MSVC it
# is empty until MSVC is supported.
add_library(sonar_legacy INTERFACE)
add_library(sonar::legacy ALIAS sonar_legacy)
target_link_libraries(sonar_legacy INTERFACE sonar::base)
target_compile_features(sonar_legacy INTERFACE c_std_11 cxx_std_20)
if(NOT MSVC)
    target_compile_options(sonar_legacy INTERFACE
        "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include sonar/legacy_compiler.h>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:SHELL:-include sonar/legacy_libm.h>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-fwrapv;-fno-strict-aliasing;-fno-delete-null-pointer-checks;-ffp-contract=off>"
        "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror=int-to-pointer-cast;-Werror=return-type>"
        "$<$<COMPILE_LANGUAGE:C>:-Werror=pointer-to-int-cast>"
        "$<$<COMPILE_LANGUAGE:CXX>:-Wno-narrowing>"
        "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU>>:-fno-devirtualize-speculatively>"
        # A union whose members are named like the types they hold, as the decompilation writes the SDK's PPCWGPipe
        # (u8 u8; f32 f32;), is ill-formed with no diagnostic required. CodeWarrior and Clang take it; GCC rejects
        # it, and since GCC 13 this flag turns that off.
        "$<$<COMPILE_LANG_AND_ID:CXX,GNU>:-Wno-changes-meaning>")
endif()
