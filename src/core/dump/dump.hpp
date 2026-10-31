// State dumps (dump.h): the writer, and the runtime's hooks into the request queue.
#pragma once

#include <sonar/sonar.h>

#include <cstdint>

namespace sonar {

// Writes the requests for this tick, at the start of its boundary; drops and logs requests for ticks already
// passed. The tick thread.
void dump_tick_boundary(uint64_t tick);
// Forgets every request. sl_shutdown.
void dump_shutdown();

namespace dump {

// Writes a dump of the image and the arenas to a virtual path. `tick` is the latest tick begun, UINT64_MAX for
// none; `flags` are dump_flag_*. Any thread; the game's state should be quiet.
sl_result write_dump(const char* path, uint64_t tick, uint32_t flags);

} // namespace dump
} // namespace sonar
