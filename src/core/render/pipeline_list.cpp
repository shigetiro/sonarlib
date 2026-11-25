// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/pipeline_list.hpp"

#include "fs/host_io.hpp"

#include <sonar/base/endian.h>
#include <sonar/base/hash.h>

#include <cstring>

namespace sonar::render {
namespace {

constexpr uint8_t magic[4] = {'S', 'L', 'P', 'L'};
constexpr uint32_t format_version = 2;
constexpr size_t fixed_size = 16; // magic, format version, key version, table count
constexpr size_t table_size = 8;  // a table's record size and record count
constexpr size_t hash_size = 8;
constexpr uint64_t hash_seed = 0x534c504cu;

bool valid_header(const PipelineListHeader& header) {
    if (header.table_count == 0 || header.table_count > pipeline_list_max_tables)
        return false;
    for (uint32_t i = 0; i < header.table_count; ++i)
        if (header.tables[i].record_size == 0)
            return false;
    return true;
}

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

sl_result decode(const ByteBuffer& file, const PipelineListHeader& header, ByteBuffer* out) {
    const uint8_t* data = file.data();
    const size_t size = file.size();
    if (size < fixed_size + hash_size || std::memcmp(data, magic, 4) != 0)
        return SL_ERROR_IO;
    if (sl_load_le64(data + size - hash_size) != sl_hash64(data, size - hash_size, hash_seed))
        return SL_ERROR_IO;
    if (sl_load_le32(data + 4) != format_version || sl_load_le32(data + 8) != header.key_version ||
        sl_load_le32(data + 12) != header.table_count)
        return SL_ERROR_VERSION_MISMATCH;
    const size_t tables_end = fixed_size + table_size * header.table_count;
    if (size < tables_end + hash_size)
        return SL_ERROR_IO;
    size_t body = 0;
    for (uint32_t i = 0; i < header.table_count; ++i) {
        const uint8_t* table = data + fixed_size + table_size * i;
        if (sl_load_le32(table) != header.tables[i].record_size)
            return SL_ERROR_VERSION_MISMATCH;
        const uint32_t count = sl_load_le32(table + 4);
        if (count > header.tables[i].max_records)
            return SL_ERROR_IO;
        body += size_t{count} * header.tables[i].record_size;
    }
    if (size - tables_end - hash_size != body)
        return SL_ERROR_IO;
    const uint8_t* records = data + tables_end;
    for (uint32_t i = 0; i < header.table_count; ++i) {
        const size_t bytes =
            size_t{sl_load_le32(data + fixed_size + table_size * i + 4)} * header.tables[i].record_size;
        if (!out[i].resize(bytes))
            return SL_ERROR_OUT_OF_MEMORY;
        if (bytes)
            std::memcpy(out[i].data(), records, bytes);
        records += bytes;
    }
    return SL_OK;
}

} // namespace

sl_result read_pipeline_list(const char* path, const PipelineListHeader& header, ByteBuffer* out) {
    if (out)
        for (uint32_t i = 0; i < header.table_count && i < pipeline_list_max_tables; ++i)
            out[i].clear();
    if (!path || !out || !valid_header(header))
        return SL_ERROR_INVALID_ARGUMENT;
    ByteBuffer file;
    if (const sl_result result = fs::host_read_file(path, file); result != SL_OK)
        return result;
    const sl_result result = decode(file, header, out);
    if (result != SL_OK)
        for (uint32_t i = 0; i < header.table_count; ++i)
            out[i].clear();
    return result;
}

sl_result write_pipeline_list(const char* path, const PipelineListHeader& header, const PipelineListRecords* tables) {
    if (!path || !tables || !valid_header(header))
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t tables_end = fixed_size + table_size * header.table_count;
    size_t body = 0;
    for (uint32_t i = 0; i < header.table_count; ++i) {
        if (tables[i].count && !tables[i].records)
            return SL_ERROR_INVALID_ARGUMENT;
        body += size_t{tables[i].count} * header.tables[i].record_size;
    }
    ByteBuffer file;
    if (!file.resize(tables_end + body + hash_size))
        return SL_ERROR_OUT_OF_MEMORY;
    uint8_t* data = file.data();
    std::memcpy(data, magic, 4);
    sl_store_le32(data + 4, format_version);
    sl_store_le32(data + 8, header.key_version);
    sl_store_le32(data + 12, header.table_count);
    uint8_t* records = data + tables_end;
    for (uint32_t i = 0; i < header.table_count; ++i) {
        sl_store_le32(data + fixed_size + table_size * i, header.tables[i].record_size);
        sl_store_le32(data + fixed_size + table_size * i + 4, tables[i].count);
        const size_t bytes = size_t{tables[i].count} * header.tables[i].record_size;
        if (bytes)
            std::memcpy(records, tables[i].records, bytes);
        records += bytes;
    }
    sl_store_le64(data + tables_end + body, sl_hash64(data, tables_end + body, hash_seed));
    if (const sl_result result = create_parent(path); result != SL_OK)
        return result;
    return fs::host_write_atomic(path, file.data(), file.size());
}

} // namespace sonar::render
