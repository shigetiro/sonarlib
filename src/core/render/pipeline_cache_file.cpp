// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/pipeline_cache_file.hpp"

#include "fs/host_io.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>

#include <cstring>

namespace sonar::render {
namespace {

constexpr uint8_t magic[4] = {'S', 'L', 'P', 'D'};
constexpr uint32_t format_version = 1;
// magic, format version, cache format, vendor, device, driver version (u32 each), cache UUID, data size (u64)
constexpr size_t header_size = 24 + 16 + 8;
constexpr size_t hash_size = 8;
constexpr uint64_t hash_seed = 0x534c5044u;

// Creates the directory that holds path, when path has one.
sl_result create_parent(const char* path) {
    const char* slash = nullptr;
    for (const char* c = path; *c; ++c)
        if (*c == '/' || *c == '\\')
            slash = c;
    if (!slash || slash == path)
        return SL_OK;
    fs::PathBuf parent;
    if (!parent.assign(path, static_cast<size_t>(slash - path)))
        return SL_ERROR_INVALID_ARGUMENT;
    return fs::host_create_directories(parent.c_str());
}

sl_result decode(const ByteBuffer& file, PipelineCacheFile& out) {
    const uint8_t* data = file.data();
    const size_t size = file.size();
    if (size < header_size + hash_size || std::memcmp(data, magic, 4) != 0)
        return SL_ERROR_IO;
    if (sl_load_le64(data + size - hash_size) != sl_hash_xxh3(data, size - hash_size, hash_seed))
        return SL_ERROR_IO;
    if (sl_load_le32(data + 4) != format_version)
        return SL_ERROR_VERSION_MISMATCH;
    const uint64_t data_size = sl_load_le64(data + 40);
    if (data_size == 0 || data_size > pipeline_cache_max_size || data_size != size - header_size - hash_size)
        return SL_ERROR_IO;
    out.id.format = sl_load_le32(data + 8);
    out.id.vendor = sl_load_le32(data + 12);
    out.id.device = sl_load_le32(data + 16);
    out.id.driver_version = sl_load_le32(data + 20);
    std::memcpy(out.id.cache_uuid, data + 24, sizeof out.id.cache_uuid);
    out.data = data + header_size;
    out.size = static_cast<size_t>(data_size);
    return SL_OK;
}

} // namespace

sl_result read_pipeline_cache(const char* path, ByteBuffer& file, PipelineCacheFile& out) {
    out = {};
    file.clear();
    if (!path)
        return SL_ERROR_INVALID_ARGUMENT;
    const fs::HostEntry entry = fs::host_stat(path);
    if (entry.kind == fs::HostKind::missing)
        return SL_ERROR_NOT_FOUND;
    // Refused before it is read: a file past the largest a cache writes is damaged, whatever it holds.
    if (entry.kind != fs::HostKind::file || entry.size > header_size + pipeline_cache_max_size + hash_size)
        return SL_ERROR_IO;
    sl_result result = fs::host_read_file(path, file);
    if (result == SL_OK)
        result = decode(file, out);
    if (result != SL_OK) {
        out = {};
        file.reset();
    }
    return result;
}

sl_result write_pipeline_cache(const char* path, const gpu::PipelineCacheId& id, const void* data, size_t size) {
    if (!path || !data || size == 0 || size > pipeline_cache_max_size || id.format == gpu::pipeline_cache_none)
        return SL_ERROR_INVALID_ARGUMENT;
    ByteBuffer file;
    if (!file.resize(header_size + size + hash_size))
        return SL_ERROR_OUT_OF_MEMORY;
    uint8_t* bytes = file.data();
    std::memcpy(bytes, magic, 4);
    sl_store_le32(bytes + 4, format_version);
    sl_store_le32(bytes + 8, id.format);
    sl_store_le32(bytes + 12, id.vendor);
    sl_store_le32(bytes + 16, id.device);
    sl_store_le32(bytes + 20, id.driver_version);
    std::memcpy(bytes + 24, id.cache_uuid, sizeof id.cache_uuid);
    sl_store_le64(bytes + 40, size);
    std::memcpy(bytes + header_size, data, size);
    sl_store_le64(bytes + header_size + size, sl_hash_xxh3(bytes, header_size + size, hash_seed));
    if (const sl_result result = create_parent(path); result != SL_OK)
        return result;
    return fs::host_write_atomic(path, file.data(), file.size());
}

bool pipeline_cache_path(const char* list_path, fs::PathBuf& out) {
    out.truncate(0);
    if (!list_path || !*list_path)
        return false;
    const size_t length = std::strlen(list_path);
    size_t name = 0;
    for (size_t i = 0; i < length; ++i)
        if (list_path[i] == '/' || list_path[i] == '\\')
            name = i + 1;
    // The name's last dot, unless it starts the name (a hidden file's name has no extension). A list named .slpd
    // itself keeps its extension, so the two never share a file.
    size_t stem = length;
    for (size_t i = length; i > name + 1; --i)
        if (list_path[i - 1] == '.') {
            stem = i - 1;
            break;
        }
    if (length - stem == 5 && std::memcmp(list_path + stem, ".slpd", 5) == 0)
        stem = length;
    if (!(out.assign(list_path, stem) && out.append_raw(".slpd", 5))) {
        out.truncate(0);
        return false;
    }
    return true;
}

} // namespace sonar::render
