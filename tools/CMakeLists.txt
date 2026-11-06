# Host tools (architecture.md, Layers): command lines over library code, built for the machine running the build.
# They may use base and core's internals.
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
# sl-seam-audit: a port's translation units against its policy of seam files (porting-model.md, Seam audit).
add_executable(sl-seam-audit seam-audit/main.cpp seam-audit/audit.cpp)
target_link_libraries(sl-seam-audit PRIVATE sonar_core_internal)
sl_target_defaults(sl-seam-audit)
# sl-package: lists, verifies and extracts the packages sonar::import writes.
add_executable(sl-package package/main.cpp)
target_link_libraries(sl-package PRIVATE sonar_core_internal)
sl_target_defaults(sl-package)
# sonar::import: the generic half of a port's importer, a host program of the port's (sonar/import.h). Not installed.
add_library(sonar_import STATIC import/import.cpp)
add_library(sonar::import ALIAS sonar_import)
target_include_directories(sonar_import PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/import/include")
target_link_libraries(sonar_import PUBLIC sonar::base PRIVATE sonar::fmt_disc sonar_core_internal)
sl_target_defaults(sonar_import)
# sl-shader-cross (shader_cross/) is not built here. cmake/SonarShaders.cmake builds it as a separate project, so it
# gets the pinned SPIRV-Cross and none of this build's flags.
