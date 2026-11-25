// SPDX-License-Identifier: GPL-3.0-or-later
// The player's per-app directories (fs.h, User directories). Computing them creates nothing.
#pragma once

#include "fs/path.hpp"

namespace sonar::fs {

struct UserDirs {
    PathBuf data;
    PathBuf saves;
    PathBuf config;
    PathBuf cache;

    const PathBuf* get(sl_user_dir_kind which) const;
};

// org may be null (no org directory); app may not. With `root`, every directory lives under it: data is the root,
// saves, config and cache its subdirectories "saves", "config" and "cache". Any thread; reads the environment.
sl_result compute_user_dirs(const char* org, const char* app, const char* root, UserDirs& out);

// A name usable as one directory component on every host.
bool valid_dir_name(const char* name);

} // namespace sonar::fs
