// SPDX-License-Identifier: GPL-3.0-or-later
// The image's read-only and initialized data (mem.h, sl_mem_image_data) and its zero-initialized data
// (sl_mem_image_zero_data), from dump's image search, which reads the loaded image's segments where the host gives a
// way to (only ELF hosts so far).
#include "dump/image.hpp"

#include <sonar/mem.h>

#include <cstdint>

namespace {

// Writes the first max of count link-address ranges to out at run-time addresses, in address order, and returns
// count. A loader keeps loadable segments in address order, but the count is small, so this does not rely on it.
uint32_t run_time_ranges(const sonar::dump::AddressRange* in, uint32_t count, uint64_t load_bias, sl_mem_range* out,
                         uint32_t max) {
    sl_mem_range ranges[sonar::dump::max_writable_ranges];
    for (uint32_t i = 0; i < count; ++i) {
        const uintptr_t begin = static_cast<uintptr_t>(in[i].address + load_bias);
        sl_mem_range r{reinterpret_cast<const void*>(begin),
                       reinterpret_cast<const void*>(begin + static_cast<uintptr_t>(in[i].size))};
        uint32_t j = i;
        for (; j > 0 && reinterpret_cast<uintptr_t>(ranges[j - 1].begin) > begin; --j)
            ranges[j] = ranges[j - 1];
        ranges[j] = r;
    }
    for (uint32_t i = 0; out && i < count && i < max; ++i)
        out[i] = ranges[i];
    return count;
}

} // namespace

uint32_t sl_mem_image_data(sl_mem_range* out, uint32_t max) {
    sonar::dump::ImageLayout layout;
    if (!sonar::dump::image_layout(layout))
        return 0;
    return run_time_ranges(layout.data, layout.data_count, layout.load_bias, out, max);
}

uint32_t sl_mem_image_zero_data(sl_mem_range* out, uint32_t max) {
    sonar::dump::ImageLayout layout;
    if (!sonar::dump::image_layout(layout))
        return 0;
    return run_time_ranges(layout.zero_data, layout.zero_data_count, layout.load_bias, out, max);
}
