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
target_link_libraries(sonar_base PUBLIC Threads::Threads)
sl_target_defaults(sonar_base)
