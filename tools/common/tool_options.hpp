// SPDX-License-Identifier: GPL-3.0-or-later
// The options each installed tool answers when given alone: --help and --version.
#pragma once

#include <sonar/version.h>

#include <cstdio>
#include <cstring>
#include <string_view>

namespace sonar::tools {

// Answers a command line of --help alone, with the tool's usage on the standard output, or of --version alone, with
// the tool's name and sonarlib's version: returns 0, or 1 when the output cannot be written. Returns -1 for any other
// command line, which the tool reads itself.
inline int answer_standard_options(int argc, char** argv, const char* name, std::string_view usage) {
    if (argc != 2 || !argv[1])
        return -1;
    if (std::strcmp(argv[1], "--help") == 0)
        std::fwrite(usage.data(), 1, usage.size(), stdout);
    else if (std::strcmp(argv[1], "--version") == 0)
        std::printf("%s %s\n", name, SL_VERSION_STRING);
    else
        return -1;
    return std::fflush(stdout) == 0 && !std::ferror(stdout) ? 0 : 1;
}

} // namespace sonar::tools
