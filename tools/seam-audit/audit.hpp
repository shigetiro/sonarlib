// sl-seam-audit, first form (porting-model.md, Seam audit; roadmap.md, M6 step 6h): which of a port's translation
// units use a platform category such as GX, against the port's policy of seam files. Scans each unit's own text,
// with comments and literals blanked and nothing preprocessed, for the category's names and includes, and each
// source a unit includes by a quoted #include (a file that is not a header) as a file of its own.
#pragma once

#include <string>

namespace sonar::seam_audit {

// Runs the audit with its command line after the program name:
//     --policy <seam-policy.toml> --commands <compile_commands.json> --root <dir>
// The report goes to out, errors and usage to err. Returns the exit status: 0 when nothing is unlisted, called or
// stale, 1 otherwise, 2 on wrong arguments or an input that cannot be read or parsed.
int run(int argc, const char* const* argv, std::string& out, std::string& err);

} // namespace sonar::seam_audit
