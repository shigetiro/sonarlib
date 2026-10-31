#include "render/pipeline_list.hpp"

#include "fs/host_io.hpp"

#include <sonar/base/endian.h>
#include <sonar/base/hash.h>

#include <cstring>

namespace sonar::render {
namespace {

constexpr uint8_t magic[4] = {'S', 'L', 'P', 'L'};
constexpr uint32_t format_version = 1;
constexpr size_t header_size = 20;
constexpr size_t hash_size = 8;
constexpr uint64_t hash_seed = 0x534c504cu;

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

sl_result decode(const ByteBuffer& file, const PipelineListHeader& header, uint32_t max_records, ByteBuffer& out) {
    const uint8_t* data = file.data();
    const size_t size = file.size();
    if (size < header_size + hash_size || std::memcmp(data, magic, 4) != 0)
        return SL_ERROR_IO;
    if (sl_load_le64(data + size - hash_size) != sl_hash64(data, size - hash_size, hash_seed))
        return SL_ERROR_IO;
    if (sl_load_le32(data + 4) != format_version || sl_load_le32(data + 8) != header.key_version ||
        sl_load_le32(data + 12) != header.record_size)
        return SL_ERROR_VERSION_MISMATCH;
    const uint32_t count = sl_load_le32(data + 16);
    const size_t body = size - header_size - hash_size;
    if (count > max_records || body / header.record_size != count || body % header.record_size != 0)
        return SL_ERROR_IO;
    if (!out.resize(body))
        return SL_ERROR_OUT_OF_MEMORY;
    if (body)
        std::memcpy(out.data(), data + header_size, body);
    return SL_OK;
}

} // namespace

sl_result read_pipeline_list(const char* path, const PipelineListHeader& header, uint32_t max_records,
                             ByteBuffer& out) {
    out.clear();
    if (!path || header.record_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    ByteBuffer file;
    if (const sl_result result = fs::host_read_file(path, file); result != SL_OK)
        return result;
    const sl_result result = decode(file, header, max_records, out);
    if (result != SL_OK)
        out.clear();
    return result;
}

sl_result write_pipeline_list(const char* path, const PipelineListHeader& header, const void* records,
                              uint32_t count) {
    if (!path || header.record_size == 0 || (count && !records))
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t body = size_t{count} * header.record_size;
    if (body / header.record_size != count)
        return SL_ERROR_INVALID_ARGUMENT;
    ByteBuffer file;
    if (!file.resize(header_size + body + hash_size))
        return SL_ERROR_OUT_OF_MEMORY;
    uint8_t* data = file.data();
    std::memcpy(data, magic, 4);
    sl_store_le32(data + 4, format_version);
    sl_store_le32(data + 8, header.key_version);
    sl_store_le32(data + 12, header.record_size);
    sl_store_le32(data + 16, count);
    if (body)
        std::memcpy(data + header_size, records, body);
    sl_store_le64(data + header_size + body, sl_hash64(data, header_size + body, hash_seed));
    if (const sl_result result = create_parent(path); result != SL_OK)
        return result;
    return fs::host_write_atomic(path, file.data(), file.size());
}

} // namespace sonar::render
