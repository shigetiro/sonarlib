// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated hardware auxiliary/sound RAM (include/sonar/mem.h): forwards to the platform backend so kits never include
// console SDK headers directly.
#include "platform/platform.hpp"

#include <sonar/mem.h>

extern "C" {

sl_mem_aux sl_mem_aux_alloc(uint32_t max_bytes, uint32_t reserve_bytes, uint32_t* out_size) {
    sl_mem_aux handle{sonar::platform::aux_ram_alloc(max_bytes, reserve_bytes, out_size)};
    return handle;
}

void sl_mem_aux_free(sl_mem_aux region) { sonar::platform::aux_ram_free(region.id); }

void sl_mem_aux_read(sl_mem_aux region, uint32_t offset, void* dst, uint32_t size) {
    sonar::platform::aux_ram_read(region.id, offset, dst, size);
}

void sl_mem_aux_write(sl_mem_aux region, uint32_t offset, const void* src, uint32_t size) {
    sonar::platform::aux_ram_write(region.id, offset, src, size);
}

void sl_mem_aux_zero(sl_mem_aux region, uint32_t offset, uint32_t size) {
    sonar::platform::aux_ram_zero(region.id, offset, size);
}

} // extern "C"
