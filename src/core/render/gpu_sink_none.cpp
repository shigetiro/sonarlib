// The GPU sink in a build without shaders (SONAR_BUILD_SHADERS=OFF): it cannot draw, so it cannot start.
#include "render/gpu_sink.hpp"

#include <sonar/base/log.h>

namespace sonar::render {

sl_result create_gpu_sink(const sl_render_desc&, uint32_t, uint32_t, uint32_t, bool, RenderSink**) {
    SL_ERROR("render", "this build has no GPU sink: it was configured with SONAR_BUILD_SHADERS=OFF");
    return SL_ERROR_UNSUPPORTED;
}

void set_native_hook(const NativeHook*) {}

} // namespace sonar::render
