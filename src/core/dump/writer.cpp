// SPDX-License-Identifier: GPL-3.0-or-later
// Writes a state dump (format.hpp). The image's writable data and the game threads' stack ranges are copied into
// buffers first, so the dump holds one moment even while the file is written; arenas are copied in pieces with
// their lock held.
#include "dump/dump.hpp"
#include "dump/format.hpp"
#include "dump/image.hpp"
#include "mem/arena.hpp"
#include "os/cpu.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/config.h>
#include <sonar/base/endian.h>
#include <sonar/base/log.h>
#include <sonar/fs.h>

#include <cstring>

namespace sonar::dump {
namespace {

constexpr size_t copy_piece = 64 * 1024;

// Positional writes that remember the first failure, so a writer checks once at the end.
class FileWriter {
  public:
    explicit FileWriter(sl_file file) : file_(file) {}

    void write(const void* data, size_t size) {
        if (status_ == SL_OK && size)
            status_ = sl_fs_write(file_, offset_, data, size);
        offset_ += size;
    }
    void write_at(uint64_t offset, const void* data, size_t size) {
        if (status_ == SL_OK)
            status_ = sl_fs_write(file_, offset, data, size);
    }
    void pad() {
        static const uint8_t zeros[8] = {};
        write(zeros, pad8(static_cast<size_t>(offset_)) - static_cast<size_t>(offset_));
    }
    void fail(sl_result result) {
        if (status_ == SL_OK)
            status_ = result;
    }
    void chunk(uint32_t type, uint64_t payload_size) {
        uint8_t head[chunk_header_size] = {};
        sl_store_le32(head, type);
        sl_store_le64(head + 8, payload_size);
        write(head, sizeof head);
    }
    sl_result status() const { return status_; }

  private:
    sl_file file_;
    uint64_t offset_ = 0;
    sl_result status_ = SL_OK;
};

void store_name(uint8_t* out, const char* name) {
    if (!name)
        return;
    for (size_t i = 0; i < record_name_size - 1 && name[i]; ++i)
        out[i] = static_cast<uint8_t>(name[i]);
}

// The length of the arena once its trailing run of equal bytes, often a fill pattern or zeros, is cut off.
#if defined(SL_COMPILER_GCC) || defined(SL_COMPILER_CLANG)
__attribute__((no_sanitize("address", "thread")))
#endif
size_t stored_length(const unsigned char* base, size_t size, uint8_t& tail) {
    if (size == 0) {
        tail = 0;
        return 0;
    }
    const volatile unsigned char* p = base;
    tail = p[size - 1];
    size_t length = size;
    while (length && p[length - 1] == tail)
        --length;
    return length;
}

class ArenaWriter final : public mem::ArenaVisitor {
  public:
    ArenaWriter(FileWriter& out, uint8_t* piece) : out_(out), piece_(piece) {}

    bool arena(const mem::ArenaView& view) override {
        view_ = view;
        heaps_.clear();
        return true;
    }
    bool heap(const mem::HeapView& heap) override {
        uint8_t record[heap_record_size] = {};
        sl_store_le64(record, heap.offset);
        sl_store_le64(record + 8, heap.size);
        sl_store_le64(record + 16, heap.used);
        sl_store_le64(record + 24, heap.high_water);
        store_name(record + 32, heap.name);
        if (!heaps_.append(record, sizeof record)) {
            out_.fail(SL_ERROR_OUT_OF_MEMORY);
            return false;
        }
        return true;
    }
    bool end() override {
        uint8_t tail = 0;
        const size_t stored = stored_length(view_.base, view_.size, tail);
        uint8_t head[arena_chunk_head] = {};
        sl_store_le64(head, reinterpret_cast<uintptr_t>(view_.base));
        sl_store_le64(head + 8, view_.size);
        sl_store_le64(head + 16, stored);
        sl_store_le32(head + 24, static_cast<uint32_t>(view_.kind));
        sl_store_le32(head + 28, static_cast<uint32_t>(heaps_.size() / heap_record_size));
        head[32] = tail;
        store_name(head + 40, view_.name);
        out_.chunk(chunk_arena, arena_chunk_head + heaps_.size() + stored);
        out_.write(head, sizeof head);
        out_.write(heaps_.data(), heaps_.size());
        for (size_t done = 0; done < stored && out_.status() == SL_OK;) {
            const size_t n = stored - done < copy_piece ? stored - done : copy_piece;
            raw_copy(piece_, view_.base + done, n);
            out_.write(piece_, n);
            done += n;
        }
        out_.pad();
        ++count_;
        return out_.status() == SL_OK;
    }
    uint32_t count() const { return count_; }

  private:
    FileWriter& out_;
    uint8_t* piece_;
    mem::ArenaView view_{};
    ByteBuffer heaps_;
    uint32_t count_ = 0;
};

// One stack record per game thread whose host thread has run game code or attached and has not finished, read
// under os's lock. False when out of memory.
bool collect_stacks(ByteBuffer& out, uint32_t& count) {
    count = 0;
    os::Cpu* c = os::cpu();
    if (!c)
        return true;
    bool ok = true;
    os::Lock lock(c->m);
    c->threads.for_each([&](uint32_t, const os::Thread& thread) {
        if (!ok || !thread.entered || thread.state == os::ThreadState::Exited || thread.stack_low == 0 ||
            thread.stack_low >= thread.stack_anchor)
            return;
        uint8_t record[stack_chunk_size] = {};
        sl_store_le64(record, thread.stack_low);
        sl_store_le64(record + 8, thread.stack_anchor);
        sl_store_le32(record + 16, thread.id);
        store_name(record + 24, thread.name);
        if (!out.append(record, sizeof record))
            ok = false;
        else
            ++count;
    });
    return ok;
}

sl_result create_parent(const char* path) {
    const char* slash = std::strrchr(path, '/');
    if (!slash || !std::strchr(path, ':') || slash < std::strchr(path, ':'))
        return SL_OK;
    char parent[SL_FS_MAX_PATH];
    const size_t length = static_cast<size_t>(slash - path);
    if (length >= sizeof parent)
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(parent, path, length);
    parent[length] = '\0';
    return sl_fs_create_directory(parent);
}

} // namespace

sl_result write_dump(const char* path, uint64_t tick, uint32_t flags) {
    ImageLayout layout;
    if (!image_layout(layout))
        return SL_ERROR_UNSUPPORTED;
    size_t total = 0;
    for (uint32_t i = 0; i < layout.writable_count; ++i)
        total += static_cast<size_t>(layout.writable[i].size);
    ByteBuffer image;
    ByteBuffer piece;
    if (!image.resize(total) || !piece.resize(copy_piece))
        return SL_ERROR_OUT_OF_MEMORY;
    size_t at = 0;
    for (uint32_t i = 0; i < layout.writable_count; ++i) {
        const AddressRange& range = layout.writable[i];
        raw_copy(image.data() + at, reinterpret_cast<const void*>(layout.load_bias + range.address),
                 static_cast<size_t>(range.size));
        at += static_cast<size_t>(range.size);
    }
    ByteBuffer stacks;
    uint32_t stack_count = 0;
    if (!collect_stacks(stacks, stack_count))
        return SL_ERROR_OUT_OF_MEMORY;

    sl_result result = create_parent(path);
    sl_file file{};
    if (result == SL_OK)
        result = sl_fs_open(path, SL_OPEN_WRITE, &file);
    if (result != SL_OK)
        return result;
    FileWriter out(file);
    uint8_t zeros[dump_header_size] = {};
    out.write(zeros, sizeof zeros);
    at = 0;
    for (uint32_t i = 0; i < layout.writable_count; ++i) {
        const AddressRange& range = layout.writable[i];
        uint8_t head[image_chunk_head];
        sl_store_le64(head, range.address);
        sl_store_le64(head + 8, range.size);
        out.chunk(chunk_image, image_chunk_head + range.size);
        out.write(head, sizeof head);
        out.write(image.data() + at, static_cast<size_t>(range.size));
        out.pad();
        at += static_cast<size_t>(range.size);
    }
    ArenaWriter arenas(out, piece.data());
    (void)mem::visit_arenas(arenas);
    for (uint32_t i = 0; i < stack_count; ++i) {
        out.chunk(chunk_stack, stack_chunk_size);
        out.write(stacks.data() + i * stack_chunk_size, stack_chunk_size);
        out.pad();
    }

    uint8_t header[dump_header_size] = {};
    std::memcpy(header, dump_magic, sizeof dump_magic);
    sl_store_le32(header + dump_off_version, dump_version);
    sl_store_le32(header + dump_off_header_size, static_cast<uint32_t>(dump_header_size));
    sl_store_le64(header + dump_off_tick, tick);
    sl_store_le64(header + dump_off_load_bias, layout.load_bias);
    sl_store_le64(header + dump_off_image_start, layout.start);
    sl_store_le64(header + dump_off_image_end, layout.end);
    sl_store_le32(header + dump_off_flags, flags);
    header[dump_off_pointer_size] = static_cast<uint8_t>(sizeof(void*));
    header[dump_off_build_id_size] = static_cast<uint8_t>(layout.build_id_size);
    sl_store_le32(header + dump_off_chunk_count, layout.writable_count + arenas.count() + stack_count);
    std::memcpy(header + dump_off_build_id, layout.build_id, layout.build_id_size);
    out.write_at(0, header, sizeof header);

    result = out.status();
    const sl_result closed = sl_fs_close(file);
    if (result == SL_OK)
        result = closed;
    if (result != SL_OK)
        (void)sl_fs_remove(path);
    return result;
}

} // namespace sonar::dump
