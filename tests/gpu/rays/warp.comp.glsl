// SPDX-License-Identifier: GPL-3.0-or-later
// gpu_rays: moves the grid's positions before a refit, z = scale x y, so the build reads what a compute pass wrote.
#version 460

layout(local_size_x = 32) in;

layout(set = 1, binding = 0, std430) buffer Positions {
    vec4 positions[];
};
layout(set = 2, binding = 0, std140) uniform Params {
    uint count;
    float scale;
    uint unused0;
    uint unused1;
};

void main() {
    const uint i = gl_GlobalInvocationID.x;
    if (i < count)
        positions[i].z = scale * positions[i].x * positions[i].y;
}
