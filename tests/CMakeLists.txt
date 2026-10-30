add_library(sonar_test_harness STATIC harness/main.cpp)
target_include_directories(sonar_test_harness PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/harness")
sl_target_defaults(sonar_test_harness)

sl_add_test(base_alloc TIER unit SOURCES unit/base/alloc_test.cpp LIBRARIES sonar::base)
sl_add_test(base_log TIER unit SOURCES unit/base/log_test.cpp LIBRARIES sonar::base)
sl_add_test(base_endian TIER unit SOURCES unit/base/endian_test.cpp LIBRARIES sonar::base)
sl_add_test(base_math TIER unit SOURCES unit/base/math_test.cpp LIBRARIES sonar::base)
sl_add_test(base_rate TIER unit SOURCES unit/base/rate_test.cpp unit/base/c_headers.c LIBRARIES sonar::base)
if(TARGET base_rate)
    # The rate test also checks base's portable 128-bit path (src/base/uint128.hpp), which this host may not use.
    target_include_directories(base_rate PRIVATE "${PROJECT_SOURCE_DIR}/src/base")
endif()
sl_add_test(base_hash TIER unit SOURCES unit/base/hash_test.cpp unit/base/hash_c.c LIBRARIES sonar::base)
sl_add_test(base_containers TIER unit SOURCES unit/base/containers_test.cpp LIBRARIES sonar::base)
sl_add_test(base_arena TIER unit SOURCES unit/base/arena_test.cpp LIBRARIES sonar::base)
sl_add_test(base_jobs TIER unit SOURCES unit/base/jobs_test.cpp LIBRARIES sonar::base)
sl_add_test(core_init TIER unit SOURCES unit/core/init_test.cpp unit/core/c_headers.c LIBRARIES sonar::core)

find_package(Git QUIET)
if(GIT_FOUND AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
    sl_add_test(repo_hygiene TIER unit COMMAND "${CMAKE_COMMAND}" -DGIT=${GIT_EXECUTABLE}
                -DSOURCE_DIR=${PROJECT_SOURCE_DIR} -P "${PROJECT_SOURCE_DIR}/cmake/scripts/hygiene.cmake")
endif()
