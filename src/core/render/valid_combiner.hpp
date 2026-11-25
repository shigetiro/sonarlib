// SPDX-License-Identifier: GPL-3.0-or-later
// The check sl_material_create makes of a combiner (render.h, sl_combiner_desc), which the GPU sink makes too of a
// specialization its pipeline list names.
#pragma once

#include <sonar/render.h>

namespace sonar::render {

// The stages up to the count, the indirect lookups and generators up to theirs and the swap tables, each in the
// ranges render.h gives; a konst selection may be one of the values that read 0.
bool valid_combiner(const sl_combiner_desc& c);

} // namespace sonar::render
