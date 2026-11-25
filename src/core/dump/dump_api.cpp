// SPDX-License-Identifier: GPL-3.0-or-later
// The C API of dump.h, and the queue of requests the tick boundary writes.
#include "dump/dump.hpp"
#include "dump/format.hpp"

#include <sonar/log.h>
#include <sonar/dev/dump.h>
#include <sonar/fs.h>
#include <sonar/runtime.h>

#include <atomic>
#include <cstring>
#include <mutex>

namespace sonar {
namespace {

struct Request {
    uint64_t tick;
    char path[SL_FS_PATH_SIZE];
};

// The boundary writes with the lock held, so a request made meanwhile waits and then sees its tick begun.
struct Requests {
    std::mutex lock;
    std::atomic<uint32_t> pending{0};
    uint32_t count = 0;
    Request items[SL_DUMP_MAX_REQUESTS] = {};
};

Requests requests;

bool valid_path(const sl_dump_desc* desc) {
    return desc && desc->path && desc->path[0] && std::strlen(desc->path) < SL_FS_PATH_SIZE;
}

} // namespace

void dump_tick_boundary(uint64_t tick) {
    if (requests.pending.load(std::memory_order_acquire) == 0)
        return;
    std::lock_guard<std::mutex> lock(requests.lock);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < requests.count; ++i) {
        const Request& request = requests.items[i];
        if (request.tick > tick) {
            if (kept != i)
                requests.items[kept] = request;
            ++kept;
            continue;
        }
        if (request.tick < tick) {
            // The runtime restarted, so its ticks counted from 0 again.
            SL_WARN("dump", "dropped the dump of tick %llu to %s: the tick passed",
                    static_cast<unsigned long long>(request.tick), request.path);
            continue;
        }
        const sl_result result = dump::write_dump(request.path, tick, dump::dump_flag_boundary);
        if (result != SL_OK)
            SL_ERROR("dump", "the dump of tick %llu to %s failed: %s", static_cast<unsigned long long>(tick),
                     request.path, sl_result_string(result));
        else
            SL_INFO("dump", "wrote the dump of tick %llu to %s", static_cast<unsigned long long>(tick), request.path);
    }
    requests.count = kept;
    requests.pending.store(kept, std::memory_order_release);
}

void dump_shutdown() {
    std::lock_guard<std::mutex> lock(requests.lock);
    requests.count = 0;
    requests.pending.store(0, std::memory_order_release);
}

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_dump_write(const sl_dump_desc* desc) {
    if (!valid_path(desc))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint64_t begun = sl_tick_count();
    return dump::write_dump(desc->path, begun ? begun - 1 : UINT64_MAX, 0);
}

sl_result sl_dump_request(const sl_dump_desc* desc) {
    if (!valid_path(desc))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(requests.lock);
    if (sl_runtime_is_running() && desc->tick < sl_tick_count())
        return SL_ERROR_INVALID_ARGUMENT;
    if (requests.count == SL_DUMP_MAX_REQUESTS)
        return SL_ERROR_BUSY;
    Request& request = requests.items[requests.count++];
    request.tick = desc->tick;
    std::memcpy(request.path, desc->path, std::strlen(desc->path) + 1);
    requests.pending.store(requests.count, std::memory_order_release);
    return SL_OK;
}

uint32_t sl_dump_get_pending(void) { return requests.pending.load(std::memory_order_acquire); }

} // extern "C"
