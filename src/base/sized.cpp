// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/sized.h>

#include <sonar/log.h>

#include <cstring>

namespace {

uint32_t struct_size_of(const void* p) {
    uint32_t size;
    std::memcpy(&size, p, sizeof size);
    return size;
}

void log_refused(const char* type, uint32_t size, size_t first, size_t full) {
    if (first == full)
        SL_ERROR("sonar", "a %s with struct_size %u: this library's is %zu; set it with SL_SIZE(%s)", type,
                 unsigned{size}, full, type);
    else
        SL_ERROR("sonar", "a %s with struct_size %u: this library reads %zu to %zu; set it with SL_SIZE(%s)", type,
                 unsigned{size}, first, full, type);
}

} // namespace

const void* sl_sized_read(const void* in, void* scratch, size_t first, size_t full, const char* type) {
    const uint32_t size = struct_size_of(in);
    if (size == full)
        return in;
    if (size < first || size > full) {
        log_refused(type, size, first, full);
        return nullptr;
    }
    std::memcpy(scratch, in, size);
    std::memset(static_cast<unsigned char*>(scratch) + size, 0, full - size);
    const auto whole = static_cast<uint32_t>(full);
    std::memcpy(scratch, &whole, sizeof whole);
    return scratch;
}

int sl_sized_write(void* out, const void* value, size_t first, size_t full, const char* type) {
    const uint32_t size = struct_size_of(out);
    if (size < first || size > full) {
        log_refused(type, size, first, full);
        return 0;
    }
    std::memcpy(static_cast<unsigned char*>(out) + sizeof size, static_cast<const unsigned char*>(value) + sizeof size,
                size - sizeof size);
    return 1;
}

int sl_sized_check(const void* p, size_t first, size_t full, const char* type) {
    const uint32_t size = struct_size_of(p);
    if (size < first || size > full) {
        log_refused(type, size, first, full);
        return 0;
    }
    return 1;
}
