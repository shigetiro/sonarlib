// SPDX-License-Identifier: GPL-3.0-or-later
// sl-replay: an input recording built from a script, or shown as text (script.hpp).
#include "script.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    std::string out, err;
    const int status = sonar::replay_script::run(argc > 0 ? argc - 1 : 0, argc > 0 ? argv + 1 : argv, out, err);
    std::fputs(out.c_str(), stdout);
    std::fputs(err.c_str(), stderr);
    return status;
}
