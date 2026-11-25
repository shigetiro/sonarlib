// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/base/shader_blob.h>

#include <cstring>

extern "C" {

const sl_shader_blob_set* sl_shader_blob_library_find(const sl_shader_blob_library* library, const char* name) {
    if (library == nullptr || name == nullptr)
        return nullptr;
    // The generator sorts the sets by name (strcmp order).
    uint32_t low = 0;
    uint32_t high = library->count;
    while (low < high) {
        const uint32_t mid = low + (high - low) / 2;
        const int order = std::strcmp(library->sets[mid]->name, name);
        if (order == 0)
            return library->sets[mid];
        if (order < 0)
            low = mid + 1;
        else
            high = mid;
    }
    return nullptr;
}

const sl_shader_blob* sl_shader_blob_set_find(const sl_shader_blob_set* set, sl_shader_blob_format format) {
    if (set == nullptr)
        return nullptr;
    for (uint32_t i = 0; i < set->blob_count; ++i) {
        if (set->blobs[i].format == format)
            return &set->blobs[i];
    }
    return nullptr;
}

} // extern "C"
