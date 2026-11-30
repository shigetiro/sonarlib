// SPDX-License-Identifier: GPL-3.0-or-later
// sl-replay: an input recording built from a
// script, a text file of a controller's connections, presses and moves, each at a retrace, and a recording shown
// as text. The recording is SLIR version 2 with an empty start block (src/core/input/replay.hpp), written by the
// input module's own RecordWriter, with each event placed where live input places an event at that retrace's
// deadline.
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

// A recording's bytes as text, a line each:
//     version <v>, ports <count>, ticks <count> retraces <count> events <count>
//     cut short: the run that wrote it did not end it    (only for a recording without its END, shown to its last
//         whole record)
//     the start block's chunks: program ..., packages <count> then package ... a package, calendar ...,
//         sets <count> then set <key>=<value> a pair, port-data <size> <hex>
//     then, in record order:
//     event <n> tick <t> retrace <r> port <p> <control> down|up    (a button, named by the port's profile)
//     event <n> tick <t> retrace <r> port <p> <axis> <value>
//     event <n> tick <t> retrace <r> port <p> connected <profile>|disconnected
//     settings tick <t> <key>=<value>
// A start block's empty string or bytes show as -. Ticks and retraces count from 0 in the recording's markers. An
// event's are the first that published it; - for none: an event of the lead, already in the retrace states, has no
// retrace, and one after the last marker neither. A SETTINGS record's tick is the last TICK's before it, - for one
// before the first. False, with why, for bytes that are no valid recording.
bool show(const std::vector<uint8_t>& bytes, std::string& out, std::string& reason);

// Runs the tool with its command line after the program name:
//     build <script> <recording>
//     show <recording>
// Reports and shown recordings go to out, refusals, failures and usage to err. Returns the exit status: 0 on
// success, 1 when the script or the recording is refused or a file cannot be read or written (build then leaves
// no recording), 2 on wrong arguments.
int run(int argc, const char* const* argv, std::string& out, std::string& err);

} // namespace sonar::replay_script
