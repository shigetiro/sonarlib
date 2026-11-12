# material_ir: the material IR, its validation and its SPIR-V writer (rendering.md, Classic materials' shaders;
# architecture.md rule 8). Links only base; SPIRV-Headers is private to its sources. Only core (from step 16c),
# sonarlib's tests and M10's translator link it, and its headers name no GPU, device, SDL or GX type. No C API and no
# installed headers: its library is installed only because the static core links it.
add_library(sonar_material_ir STATIC ir.cpp spirv.cpp)
target_include_directories(sonar_material_ir PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>")
target_include_directories(sonar_material_ir SYSTEM PRIVATE "${SONAR_SPIRV_HEADERS_INCLUDE_DIR}")
target_link_libraries(sonar_material_ir PUBLIC sonar::base)
sl_target_defaults(sonar_material_ir)
