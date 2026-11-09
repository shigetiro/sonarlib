// sl-replay (platform.md, Replay scripts; roadmap.md, M6 step 9f1): an input recording built from a script, a text
// file of a controller's connections, presses and moves, each at a retrace. The recording is SLIR version 1
// (src/core/input/replay.hpp), written by the input module's own RecordWriter, with each event placed where live
// input places an event at that retrace's deadline.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sonar::replay_script {

struct Recording {
    std::vector<uint8_t> bytes;
    uint64_t ticks = 0;
    uint64_t retraces = 0;
    uint64_t events = 0; // the events written: those that changed something
};

// Where a script was refused: its line, from 1, and why.
struct Refusal {
    uint32_t line = 0;
    std::string reason;
};

// Builds the recording of a script's text. False when the script is refused, with the refusal; out is then
// unspecified.
bool build(const std::string& script, Recording& out, Refusal& refusal);

// Runs the tool with its command line after the program name:
//     build <script> <recording>
// Reports go to out, refusals, failures and usage to err. Returns the exit status: 0 when the recording is
// written, 1 when the script is refused or a file cannot be read or written (no recording is then left), 2 on
// wrong arguments.
int run(int argc, const char* const* argv, std::string& out, std::string& err);

} // namespace sonar::replay_script
