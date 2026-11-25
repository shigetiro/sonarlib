// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's line graph, the element <sl-graph>: its points as a line in its `color` over a faint fill, from 0 at
// its bottom to a top the page gives, in RmlUi's geometry.
#pragma once

#include <cstdint>

namespace Rml {
class Element;
}

namespace sonar::ui {

// Registers <sl-graph> with RmlUi, once after Rml::Initialise.
void register_graph();

// The graph's points, left to right, and the value at its top. The element is redrawn only when they change.
void graph_set_points(Rml::Element* graph, const float* points, uint32_t count, float top);

} // namespace sonar::ui
