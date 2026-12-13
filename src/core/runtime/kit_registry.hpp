// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SONAR_CORE_RUNTIME_KIT_REGISTRY_HPP
#define SONAR_CORE_RUNTIME_KIT_REGISTRY_HPP

#include <cstdint>

namespace sonar {

bool version_compatible(uint32_t header, uint32_t library);
void kit_registry_shutdown();

} // namespace sonar

#endif
