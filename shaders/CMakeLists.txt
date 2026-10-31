# sonarlib's own shaders, written once in HLSL (rendering.md, Shaders), as the library sonar::builtin_shaders in
# <sonar/shaders/builtin_shaders.hpp>.
add_library(sonar_shaders STATIC)
add_library(sonar::shaders ALIAS sonar_shaders)
sonar_add_shaders(sonar_shaders LIBRARY builtin_shaders SOURCES
    fullscreen.vert.hlsl
    solid_color.frag.hlsl
    textured.frag.hlsl
    transform.vert.hlsl
    vertex_color.frag.hlsl
)
sl_target_defaults(sonar_shaders)
