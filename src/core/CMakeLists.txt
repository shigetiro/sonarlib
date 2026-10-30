# core: the native API games and kits call (architecture.md). Never includes formats/ or kits/.
add_library(sonar_core STATIC
    runtime/init.cpp
)
add_library(sonar::core ALIAS sonar_core)
target_include_directories(sonar_core PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(sonar_core PUBLIC sonar::base)
sl_target_defaults(sonar_core)
