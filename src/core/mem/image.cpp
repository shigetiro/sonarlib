// The image's read-only and initialized data (mem.h, sl_mem_image_data), from dump's image search, which reads the
// loaded image's segments where the host gives a way to (only ELF hosts so far).
#include "dump/image.hpp"

#include <sonar/mem.h>

#include <cstdint>

uint32_t sl_mem_image_data(sl_mem_range* out, uint32_t max) {
    sonar::dump::ImageLayout layout;
    if (!sonar::dump::image_layout(layout))
        return 0;
    // At run-time addresses, in address order: a loader keeps loadable segments in address order, but the count is
    // small, so this does not rely on it.
    sl_mem_range ranges[sonar::dump::max_writable_ranges];
    const uint32_t count = layout.data_count;
    for (uint32_t i = 0; i < count; ++i) {
        const uintptr_t begin = static_cast<uintptr_t>(layout.data[i].address + layout.load_bias);
        sl_mem_range r{reinterpret_cast<const void*>(begin),
                       reinterpret_cast<const void*>(begin + static_cast<uintptr_t>(layout.data[i].size))};
        uint32_t j = i;
        for (; j > 0 && reinterpret_cast<uintptr_t>(ranges[j - 1].begin) > begin; --j)
            ranges[j] = ranges[j - 1];
        ranges[j] = r;
    }
    for (uint32_t i = 0; out && i < count && i < max; ++i)
        out[i] = ranges[i];
    return count;
}
