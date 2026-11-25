// SPDX-License-Identifier: GPL-3.0-or-later
// sl-seam-audit: a port's translation units against its policy of seam files (audit.hpp).
#include "audit.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    std::string out, err;
    const int status = sonar::seam_audit::run(argc > 0 ? argc - 1 : 0, argc > 0 ? argv + 1 : argv, out, err);
    std::fputs(out.c_str(), stdout);
    std::fputs(err.c_str(), stderr);
    return status;
}
