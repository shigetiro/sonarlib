// emu64's materials (material.h), as the kit's tests read them.
#pragma once

#include <sonar/emu64/material.h>

namespace sonar::emu64 {

// The description of the material the last sl_emu64_material call gave, or would have, its combiner the kit's copy;
// valid until the next call.
const sl_material_desc& last_description(const sl_emu64_materials& materials);

} // namespace sonar::emu64
