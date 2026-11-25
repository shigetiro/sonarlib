// SPDX-License-Identifier: GPL-3.0-or-later
// The backends' entry points, for create_device.
#pragma once

#include "gpu/device.hpp"

namespace sonar::gpu {

// The SDL_GPU backend (sdlgpu/sdlgpu_device.cpp); SL_ERROR_UNSUPPORTED in a build without SDL3 (null_gpu.cpp).
sl_result create_sdlgpu_device(const DeviceDesc& desc, Device** out);

} // namespace sonar::gpu
