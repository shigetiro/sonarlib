// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's pipeline list: the keys of the pipelines a game has used, kept in a host file so that the next start
// makes them before the first frame needs them. Only keys are stored, never driver binaries, so a list stays valid
// across drivers and GPUs; the driver's compiled pipelines go in the pipeline cache beside it
// (pipeline_cache_file.hpp).
//
// Format 2, little-endian: "SLPL", the format version, the caller's key version and the table count, then each
// table's record size and record count (u32 each), then each table's records in order, then sl_hash_xxh3 of everything
// before it. A file that is missing, truncated, of another version or layout or with a wrong hash reads as empty: the
// list is a cache, rebuilt as the game runs.
#pragma once

#include <sonar/base/byte_buffer.hpp>
#include <sonar/sonar.h>

#include <cstdint>

namespace sonar::render {

constexpr uint32_t pipeline_list_max_tables = 4;

struct PipelineListTable {
    uint32_t record_size; // bytes per record, nonzero
    uint32_t max_records; // the most a read takes; a file with more is damaged
};

struct PipelineListHeader {
    uint32_t key_version; // the caller's, bumped when its records change meaning
    uint32_t table_count; // 1 to pipeline_list_max_tables
    PipelineListTable tables[pipeline_list_max_tables];
};

// One table's records for a write: count records of the table's size, one after another.
struct PipelineListRecords {
    const void* records;
    uint32_t count;
};

// Reads the tables of a list written with the same key version, table count and record sizes into out[0] to
// out[table_count - 1], each its table's records one after another. SL_ERROR_NOT_FOUND when the file is missing,
// SL_ERROR_VERSION_MISMATCH when it has another format, key version, table count or record size, SL_ERROR_IO when it
// is damaged or a table holds more than its max_records; every out is then empty.
sl_result read_pipeline_list(const char* path, const PipelineListHeader& header, ByteBuffer* out);

// Replaces the file atomically with tables[0] to tables[table_count - 1], creating its directory when missing.
sl_result write_pipeline_list(const char* path, const PipelineListHeader& header, const PipelineListRecords* tables);

} // namespace sonar::render
