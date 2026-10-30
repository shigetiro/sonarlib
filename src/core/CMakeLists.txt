# core: the native API games and kits call (architecture.md). Never includes formats/ or kits/.
# Public headers live in include/sonar/; each module's internal headers live beside its sources in
# src/core/<module>/ and are included as "<module>/<name>.hpp".
add_library(sonar_core STATIC
    os/retrace_clock.cpp
    runtime/init.cpp
    runtime/settings.cpp
    runtime/settings_api.cpp
    runtime/tick_clock.cpp
    runtime/toml.cpp
)
add_library(sonar::core ALIAS sonar_core)
target_include_directories(sonar_core
    PUBLIC "${PROJECT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(sonar_core PUBLIC sonar::base)
sl_target_defaults(sonar_core)

# For unit tests of core internals only; ports link sonar::core.
add_library(sonar_core_internal INTERFACE)
target_include_directories(sonar_core_internal INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(sonar_core_internal INTERFACE sonar_core)
