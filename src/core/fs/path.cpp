// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/path.hpp"

namespace sonar::fs {

bool valid_mount_name(const char* name) {
    if (!name)
        return false;
    size_t size = 0;
    for (; name[size] != '\0'; ++size) {
        const char c = name[size];
        if (size >= max_mount_name || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return false;
    }
    return size > 0;
}

bool equal_folded(const char* a, size_t a_size, const char* b, size_t b_size) {
    if (a_size != b_size)
        return false;
    for (size_t i = 0; i < a_size; ++i)
        if (fold_ascii(a[i]) != fold_ascii(b[i]))
            return false;
    return true;
}

sl_result parse_virtual_path(const char* path, VirtualPath& out) {
    if (!path)
        return SL_ERROR_INVALID_ARGUMENT;
    const char* colon = std::strchr(path, ':');
    if (!colon)
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t name_size = static_cast<size_t>(colon - path);
    if (name_size == 0 || name_size > max_mount_name)
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(out.mount, path, name_size);
    out.mount[name_size] = '\0';
    if (!valid_mount_name(out.mount))
        return SL_ERROR_INVALID_ARGUMENT;

    // Components are copied into rel one by one; ".." truncates back to the previous separator.
    size_t size = 0;
    const char* p = colon + 1;
    while (*p != '\0') {
        while (*p == '/' || *p == '\\')
            ++p;
        const char* begin = p;
        while (*p != '\0' && *p != '/' && *p != '\\') {
            const auto c = static_cast<unsigned char>(*p);
            if (c < 0x20 || c == 0x7f || c == ':')
                return SL_ERROR_INVALID_ARGUMENT;
            ++p;
        }
        const size_t length = static_cast<size_t>(p - begin);
        if (length == 0 || (length == 1 && begin[0] == '.'))
            continue;
        if (length == 2 && begin[0] == '.' && begin[1] == '.') {
            if (size == 0)
                return SL_ERROR_INVALID_ARGUMENT; // would leave the mount
            while (size > 0 && out.rel[size - 1] != '/')
                --size;
            if (size > 0)
                --size; // the separator before the removed component
            continue;
        }
        const size_t needed = (size > 0 ? 1 : 0) + length;
        if (needed >= SL_FS_PATH_SIZE - size)
            return SL_ERROR_INVALID_ARGUMENT;
        if (size > 0)
            out.rel[size++] = '/';
        std::memcpy(out.rel + size, begin, length);
        size += length;
    }
    out.rel[size] = '\0';
    out.rel_size = size;
    return SL_OK;
}

} // namespace sonar::fs
