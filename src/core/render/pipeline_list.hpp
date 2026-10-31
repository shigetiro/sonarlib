// The GPU sink's pipeline list (rendering.md, Pipelines): the keys of the pipelines a game has used, kept in a host
// file so that the next start makes them before the first frame needs them. Only keys are stored, never driver
// binaries, so a list stays valid across drivers and GPUs; the drivers keep their own caches of compiled code.
//
// Format, little-endian: "SLPL", the format version, the caller's key version, the record size and the record
// count (u32 each), the records, then sl_hash64 of everything before it. A file that is missing, truncated, of
// another version or with a wrong hash reads as empty: the list is a cache, rebuilt as the game runs.
#pragma once

#include <sonar/base/byte_buffer.hpp>
#include <sonar/sonar.h>

#include <cstdint>

namespace sonar::render {

struct PipelineListHeader {
    uint32_t key_version; // the caller's, bumped when its records change meaning
    uint32_t record_size; // bytes per record, nonzero
};

// Reads the records of a list written with the same header into out, record after record. SL_ERROR_NOT_FOUND when
// the file is missing, SL_ERROR_VERSION_MISMATCH when it has another format or key version or record size,
// SL_ERROR_IO when it is damaged or holds more than max_records; out is then empty.
sl_result read_pipeline_list(const char* path, const PipelineListHeader& header, uint32_t max_records,
                             ByteBuffer& out);

// Replaces the file atomically with count records from records, creating its directory when missing.
sl_result write_pipeline_list(const char* path, const PipelineListHeader& header, const void* records,
                              uint32_t count);

} // namespace sonar::render
