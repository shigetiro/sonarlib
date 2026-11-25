// SPDX-License-Identifier: GPL-3.0-or-later
// sl-capture: drives Dolphin to dump a game's frames, and compares a port's frames with them (capture.hpp).
#include "capture.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    std::string out, err;
    const int status = sonar::capture::run(argc > 0 ? argc - 1 : 0, argc > 0 ? argv + 1 : argv, out, err);
    std::fputs(out.c_str(), stdout);
    std::fputs(err.c_str(), stderr);
    return status;
}
