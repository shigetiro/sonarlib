// SPDX-License-Identifier: GPL-3.0-or-later
// The console's size of the next allocation from a game's pool (mem.h, sl_mem_console_size_next), which the port's
// layout pass says before each allocation of a record the host sizes otherwise and the pool's allocator reads, and the
// check that the host's record fits the slot the pool holds for that many of the console's bytes.
#include <sonar/log.h>
#include <sonar/mem.h>

#include <atomic>
#include <cinttypes>

namespace {

struct ConsoleSize {
    size_t host = 0;    // the size the allocation asks for
    size_t console = 0; // the console's size of it
    bool said = false;
};

thread_local ConsoleSize next_size;

std::atomic<uint64_t> overruns{0};

// The first few and then each power of two: a record that overruns is logged, and one allocated every frame does not
// flood the log.
bool worth_logging(uint64_t count) { return count <= 8 || (count & (count - 1)) == 0; }

} // namespace

extern "C" {

void sl_mem_console_size_next(size_t host_size, size_t console_size) {
    next_size = ConsoleSize{host_size, console_size, true};
}

size_t sl_mem_console_size(size_t host_size, uint32_t scale) {
    if (!next_size.said)
        return host_size;
    if (next_size.host != host_size) {
        next_size.said = false;
        return host_size;
    }
    size_t console = next_size.console;
    size_t per = scale ? scale : 1;
    size_t fewest = host_size / per + (host_size % per != 0); // the fewest console bytes whose slot holds the host's
    if (console >= fewest)
        return console;
    // The host's record does not fit the slot of the console's size: the pool counts the fewest bytes whose slot
    // holds it, so it neither writes past the slot nor refuses the record, and fills sooner than the console's.
    uint64_t count = overruns.fetch_add(1, std::memory_order_relaxed) + 1;
    if (worth_logging(count))
        SL_ERROR("os",
                 "a pool's record of %zu bytes on the console and %zu on the host overruns its slot of %zu host bytes "
                 "for each console byte; counted as %zu (%" PRIu64 " so far)",
                 console, host_size, per, fewest, count);
    return fewest;
}

void sl_mem_console_size_done(void) { next_size.said = false; }

uint64_t sl_mem_console_size_overruns(void) { return overruns.load(std::memory_order_relaxed); }

} // extern "C"
