// SPDX-License-Identifier: GPL-3.0-or-later
// sl-capture: a game's frames from Dolphin, each picked by the game's own variables, which
// Dolphin's MemoryWatcher reads, and a port's frames compared with them. A scenes file names the frames on both
// sides. dolphin and trace run on POSIX hosts only, as MemoryWatcher sends to a Unix datagram socket; PNG through
// SDL3.
#pragma once

#include <string>

namespace sonar::capture {

// Runs sl-capture with its command line after the program name:
//     dolphin --dolphin <exe> --boot <file> --scenes <file> (--out <dir> | --cache <dir>) --frame <location>
//             --lag <n> --watch <name>=<location>[-<location>]... [--set <System.Section.Key>=<value>...]
//             [--game-ini <id> <Section.Key>=<value>...] [--check-counter <name>] [--timeout <s>]
//     compare --reference <dir> --port <dir> --scenes <file> [--threshold <n>] [--share <fraction>]
//             [--added <columns>]
// What it reports goes to out, failures and usage to err. Returns the exit status: 0 when the frames are captured
// or every scene passes, 1 when the capture or a scene fails, 2 on wrong arguments or an input it cannot read or
// parse.
int run(int argc, const char* const* argv, std::string& out, std::string& err);

} // namespace sonar::capture
