// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink's pipeline cache file: the driver's compiled pipelines (gpu::Device::pipeline_cache_data), kept beside
// the pipeline list so that the pipelines the list makes again at the next start are not compiled again. The list
// names the pipelines by their keys and stays valid on any GPU; this file holds driver binaries, valid only for the
// GPU and driver that wrote them, so it carries their identity and is given only to a device of the same one.
//
// Format 1, little-endian: "SLPD", the format version, the cache's format (gpu::pipeline_cache_*), the GPU's vendor
// and device IDs and the driver's version (u32 each), the driver's cache UUID (16 bytes) and the data's size (u64),
// then the data, then sl_hash_xxh3 of everything before it. A file that is missing, damaged or of another version is
// left out and written anew: the cache is rebuilt as the game runs.
#pragma once

#include "fs/path.hpp"
#include "gpu/types.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/sonar.h>

#include <cstddef>
#include <cstdint>

namespace sonar::render {

// The most data a file holds: a larger cache is not written, and a file that claims more is damaged.
constexpr size_t pipeline_cache_max_size = size_t{256} << 20;

// A cache file read: the identity it was saved with and its data, inside the buffer it was read into.
struct PipelineCacheFile {
    gpu::PipelineCacheId id;
    const uint8_t* data;
    size_t size;
};

// Reads the file at path into file and points out at its data there. SL_ERROR_NOT_FOUND when it is missing,
// SL_ERROR_VERSION_MISMATCH when it has another format version, SL_ERROR_IO when it is damaged: shorter or longer
// than its size says, a wrong magic or hash, no data, or more than pipeline_cache_max_size. out and file are then
// empty, file's memory freed.
sl_result read_pipeline_cache(const char* path, ByteBuffer& file, PipelineCacheFile& out);

// Replaces the file atomically with id and size bytes of data, creating its directory when missing.
// SL_ERROR_INVALID_ARGUMENT for no data, more than pipeline_cache_max_size or an id of format none.
sl_result write_pipeline_cache(const char* path, const gpu::PipelineCacheId& id, const void* data, size_t size);

// The cache file beside a pipeline list: the list's path with its name's extension replaced by ".slpd", or with
// ".slpd" added to a name without one. False, out empty, when that is too long for the host.
bool pipeline_cache_path(const char* list_path, fs::PathBuf& out);

} // namespace sonar::render
