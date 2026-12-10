// SPDX-License-Identifier: GPL-3.0-or-later
// Internal mod manager helpers for TexturePacks and sl_shutdown.
#pragma once

#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>

namespace sonar {

struct ModTextureSource {
    String id;       // "mod:<id>"
    String vfs_root; // mounted VFS root, e.g. "user:mods/hd/textures" or "modtex0:"
};

// Appends texture roots of enabled mods (in priority order, 0 = highest) into `out`. Any thread.
void mods_texture_sources(Vector<ModTextureSource>& out);
// Tears down mod mounts and state (called during sl_shutdown before sl_fs_shutdown).
void mods_shutdown();

} // namespace sonar
