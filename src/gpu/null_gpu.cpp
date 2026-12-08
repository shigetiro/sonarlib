// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU backend of a build without SDL3 (SONAR_WITH_SDL3=OFF): no device can be created.
#include "backend.hpp"

namespace sonar::gpu {

sl_result create_sdlgpu_device(const DeviceDesc&, Device** out) {
    *out = nullptr;
    return SL_ERROR_UNSUPPORTED;
}

sl_result create_gl_device(const DeviceDesc&, Device** out) {
    *out = nullptr;
    return SL_ERROR_UNSUPPORTED;
}

} // namespace sonar::gpu
