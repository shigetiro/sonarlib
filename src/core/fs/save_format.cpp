// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/save_format.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>

namespace sonar::fs::save {
namespace {

constexpr size_t meta_fixed_size = 32;

constexpr uint64_t align16(uint64_t value) { return (value + 15) & ~uint64_t{15}; }

bool section_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
}

// One section about to be written.
struct Pending {
    const char* id;
    size_t id_size;
    uint32_t version;
    const void* data;
    size_t size;
};

bool append_string(ByteBuffer& out, const char* text) {
    if (!text)
        text = "";
    const size_t size = std::strlen(text);
    if (size > UINT32_MAX - 1)
        return false;
    uint8_t length[4];
    sl_store_le32(length, static_cast<uint32_t>(size));
    return out.append(length, 4) && out.append(text, size + 1);
}

// Reads one metadata string at `at`, advancing it.
bool read_string(const uint8_t* data, size_t size, size_t& at, const char** out) {
    if (size - at < 4)
        return false;
    const uint32_t length = sl_load_le32(data + at);
    at += 4;
    if (size - at < static_cast<size_t>(length) + 1 || data[at + length] != 0 ||
        std::memchr(data + at, 0, length) != nullptr)
        return false;
    *out = reinterpret_cast<const char*>(data + at);
    at += static_cast<size_t>(length) + 1;
    return true;
}

sl_result decode_metadata(const DecodedSection& meta, const DecodedSection* image, Decoded& out) {
    if (meta.version > 1)
        return SL_ERROR_VERSION_MISMATCH;
    if (meta.version != 1 || meta.size < meta_fixed_size)
        return SL_ERROR_IO;
    const uint8_t* data = meta.data;
    sl_save_metadata& m = out.metadata;
    m.play_time_ms = sl_load_le64(data);
    m.saved_at_unix_ms = static_cast<int64_t>(sl_load_le64(data + 8));
    m.image_width = sl_load_le32(data + 16);
    m.image_height = sl_load_le32(data + 20);
    m.mod_count = sl_load_le32(data + 24);
    if (sl_load_le32(data + 28) != 0)
        return SL_ERROR_IO;
    size_t at = meta_fixed_size;
    if (!read_string(data, meta.size, at, &m.port_id) || !read_string(data, meta.size, at, &m.build))
        return SL_ERROR_IO;
    // Each mod string takes at least 5 bytes; checking first keeps a damaged count from reserving memory.
    if (m.mod_count > (meta.size - at) / 5)
        return SL_ERROR_IO;
    if (!out.mods.reserve(m.mod_count))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < m.mod_count; ++i) {
        const char* mod = nullptr;
        if (!read_string(data, meta.size, at, &mod))
            return SL_ERROR_IO;
        (void)out.mods.push_back(mod); // reserved above
    }
    if (at != meta.size)
        return SL_ERROR_IO;
    m.mods = out.mods.empty() ? nullptr : out.mods.data();

    const bool has_image = m.image_width != 0 && m.image_height != 0;
    if (has_image != (image != nullptr))
        return SL_ERROR_IO;
    if (image) {
        if (image->version > 1)
            return SL_ERROR_VERSION_MISMATCH;
        const uint64_t expected = uint64_t{m.image_width} * m.image_height;
        if (image->version != 1 || expected > UINT64_MAX / 4 || image->size != expected * 4)
            return SL_ERROR_IO;
        m.image_rgba8 = image->data;
    } else {
        m.image_width = m.image_height = 0;
        m.image_rgba8 = nullptr;
    }
    return SL_OK;
}

} // namespace

bool valid_save_name(const char* name) {
    if (!name)
        return false;
    size_t size = 0;
    for (; name[size] != '\0'; ++size) {
        const char c = name[size];
        if (size == SL_SAVE_NAME_MAX_LEN || !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    }
    return size > 0;
}

bool valid_section_id(const char* id) {
    if (!id)
        return false;
    size_t size = 0;
    for (; id[size] != '\0'; ++size) {
        if (size == SL_SAVE_SECTION_MAX_LEN || !section_char(id[size]))
            return false;
    }
    return size > 0;
}

bool reserved_section_id(const char* id) { return std::strncmp(id, reserved_prefix, sizeof reserved_prefix - 1) == 0; }

sl_result encode(const sl_save_write_desc& desc, uint64_t sequence, ByteBuffer& out) {
    const sl_save_metadata none{};
    const sl_save_metadata& m = desc.metadata ? *desc.metadata : none;
    if (desc.section_count > SL_SAVE_MAX_SECTIONS || (desc.section_count && !desc.sections) || (m.mod_count && !m.mods))
        return SL_ERROR_INVALID_ARGUMENT;

    // The metadata section.
    ByteBuffer meta;
    const bool has_image = m.image_rgba8 && m.image_width && m.image_height;
    const uint64_t pixels = has_image ? uint64_t{m.image_width} * m.image_height : 0;
    if (pixels > SIZE_MAX / 4)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!meta.resize(meta_fixed_size))
        return SL_ERROR_OUT_OF_MEMORY;
    sl_store_le64(meta.data(), m.play_time_ms);
    sl_store_le64(meta.data() + 8, static_cast<uint64_t>(m.saved_at_unix_ms));
    sl_store_le32(meta.data() + 16, has_image ? m.image_width : 0);
    sl_store_le32(meta.data() + 20, has_image ? m.image_height : 0);
    sl_store_le32(meta.data() + 24, m.mod_count);
    if (!append_string(meta, m.port_id) || !append_string(meta, m.build))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < m.mod_count; ++i) {
        if (!m.mods[i])
            return SL_ERROR_INVALID_ARGUMENT;
        if (!append_string(meta, m.mods[i]))
            return SL_ERROR_OUT_OF_MEMORY;
    }

    Vector<Pending> sections;
    if (!sections.reserve(size_t{desc.section_count} + 2))
        return SL_ERROR_OUT_OF_MEMORY;
    (void)sections.push_back(Pending{meta_id, sizeof meta_id - 1, 1, meta.data(), meta.size()});
    if (has_image)
        (void)sections.push_back(
            Pending{image_id, sizeof image_id - 1, 1, m.image_rgba8, static_cast<size_t>(pixels * 4)});
    for (uint32_t i = 0; i < desc.section_count; ++i) {
        const sl_save_section& s = desc.sections[i];
        if (!valid_section_id(s.id) || reserved_section_id(s.id) || (!s.data && s.size))
            return SL_ERROR_INVALID_ARGUMENT;
        for (uint32_t j = 0; j < i; ++j) {
            if (std::strcmp(desc.sections[j].id, s.id) == 0)
                return SL_ERROR_INVALID_ARGUMENT;
        }
        (void)sections.push_back(Pending{s.id, std::strlen(s.id), s.version, s.data, s.size});
    }

    // Lay the file out, then fill it in.
    const uint64_t table_end = header_size + uint64_t{entry_size} * sections.size();
    uint64_t end = table_end;
    for (const Pending& s : sections) {
        const uint64_t start = align16(end);
        if (s.size > SIZE_MAX - start)
            return SL_ERROR_INVALID_ARGUMENT;
        end = start + s.size;
    }
    if (end > SIZE_MAX)
        return SL_ERROR_INVALID_ARGUMENT;
    out.clear();
    if (!out.resize(static_cast<size_t>(end))) // zero-filled, so padding and reserved fields are zero
        return SL_ERROR_OUT_OF_MEMORY;
    uint8_t* file = out.data();
    uint64_t at = table_end;
    for (size_t i = 0; i < sections.size(); ++i) {
        const Pending& s = sections[i];
        at = align16(at);
        uint8_t* entry = file + header_size + i * entry_size;
        std::memcpy(entry, s.id, s.id_size);
        sl_store_le32(entry + 64, s.version);
        sl_store_le64(entry + 72, at);
        sl_store_le64(entry + 80, s.size);
        sl_store_le64(entry + 88, sl_hash_xxh3(s.data, s.size, 0));
        if (s.size)
            std::memcpy(file + at, s.data, s.size);
        at += s.size;
    }
    std::memcpy(file, magic, sizeof magic);
    sl_store_le16(file + 8, format_version);
    sl_store_le16(file + 10, static_cast<uint16_t>(header_size));
    sl_store_le32(file + 12, static_cast<uint32_t>(sections.size()));
    sl_store_le32(file + 16, static_cast<uint32_t>(entry_size));
    sl_store_le64(file + 24, end);
    sl_store_le64(file + 32, sequence);
    sl_store_le64(file + 40, sl_hash_xxh3(file + header_size, static_cast<size_t>(table_end) - header_size, 0));
    sl_store_le64(file + 56, sl_hash_xxh3(file, 56, 0));
    return SL_OK;
}

sl_result encode_single_prefix(const sl_save_write_desc& desc, uint64_t sequence, ByteBuffer& prefix) {
    const sl_save_metadata none{};
    const sl_save_metadata& m = desc.metadata ? *desc.metadata : none;
    if (desc.section_count != 1 || !desc.sections || (m.mod_count && !m.mods) ||
        (m.image_rgba8 && m.image_width && m.image_height))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_save_section& s = desc.sections[0];
    if (!valid_section_id(s.id) || reserved_section_id(s.id) || (!s.data && s.size))
        return SL_ERROR_INVALID_ARGUMENT;

    ByteBuffer meta;
    if (!meta.resize(meta_fixed_size))
        return SL_ERROR_OUT_OF_MEMORY;
    sl_store_le64(meta.data(), m.play_time_ms);
    sl_store_le64(meta.data() + 8, static_cast<uint64_t>(m.saved_at_unix_ms));
    sl_store_le32(meta.data() + 16, 0);
    sl_store_le32(meta.data() + 20, 0);
    sl_store_le32(meta.data() + 24, m.mod_count);
    if (!append_string(meta, m.port_id) || !append_string(meta, m.build))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < m.mod_count; ++i) {
        if (!m.mods[i])
            return SL_ERROR_INVALID_ARGUMENT;
        if (!append_string(meta, m.mods[i]))
            return SL_ERROR_OUT_OF_MEMORY;
    }

    const uint64_t table_end = header_size + uint64_t{entry_size} * 2;
    const uint64_t meta_at = align16(table_end);
    const uint64_t data_at = align16(meta_at + meta.size());
    if (s.size > SIZE_MAX - data_at)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint64_t total_end = data_at + s.size;
    prefix.clear();
    if (!prefix.resize(static_cast<size_t>(data_at)))
        return SL_ERROR_OUT_OF_MEMORY;
    uint8_t* file = prefix.data();

    uint8_t* e0 = file + header_size;
    std::memcpy(e0, meta_id, sizeof meta_id - 1);
    sl_store_le32(e0 + 64, 1);
    sl_store_le64(e0 + 72, meta_at);
    sl_store_le64(e0 + 80, meta.size());
    sl_store_le64(e0 + 88, sl_hash_xxh3(meta.data(), meta.size(), 0));
    if (!meta.empty())
        std::memcpy(file + meta_at, meta.data(), meta.size());

    uint8_t* e1 = file + header_size + entry_size;
    std::memcpy(e1, s.id, std::strlen(s.id));
    sl_store_le32(e1 + 64, s.version);
    sl_store_le64(e1 + 72, data_at);
    sl_store_le64(e1 + 80, s.size);
    sl_store_le64(e1 + 88, sl_hash_xxh3(s.data, s.size, 0));

    std::memcpy(file, magic, sizeof magic);
    sl_store_le16(file + 8, format_version);
    sl_store_le16(file + 10, static_cast<uint16_t>(header_size));
    sl_store_le32(file + 12, 2);
    sl_store_le32(file + 16, static_cast<uint32_t>(entry_size));
    sl_store_le64(file + 24, total_end);
    sl_store_le64(file + 32, sequence);
    sl_store_le64(file + 40, sl_hash_xxh3(file + header_size, static_cast<size_t>(table_end) - header_size, 0));
    sl_store_le64(file + 56, sl_hash_xxh3(file, 56, 0));
    return SL_OK;
}

sl_result decode(const uint8_t* data, size_t size, Decoded& out) {
    out.sections.clear();
    out.mods.clear();
    out.metadata = {};
    if (size < header_size || std::memcmp(data, magic, sizeof magic) != 0 ||
        sl_load_le64(data + 56) != sl_hash_xxh3(data, 56, 0))
        return SL_ERROR_IO;
    if (sl_load_le16(data + 8) > format_version)
        return SL_ERROR_VERSION_MISMATCH;
    const uint32_t count = sl_load_le32(data + 12);
    if (sl_load_le16(data + 8) != format_version || sl_load_le16(data + 10) != header_size ||
        sl_load_le32(data + 16) != entry_size || sl_load_le32(data + 20) != 0 || sl_load_le64(data + 24) != size ||
        sl_load_le64(data + 48) != 0 || count == 0 || count > max_sections)
        return SL_ERROR_IO;
    const size_t table_end = header_size + size_t{count} * entry_size;
    if (table_end > size || sl_load_le64(data + 40) != sl_hash_xxh3(data + header_size, table_end - header_size, 0))
        return SL_ERROR_IO;
    out.sequence = sl_load_le64(data + 32);
    if (!out.sections.reserve(count))
        return SL_ERROR_OUT_OF_MEMORY;

    uint64_t end = table_end;
    const DecodedSection* image = nullptr;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* entry = data + header_size + size_t{i} * entry_size;
        const char* id = reinterpret_cast<const char*>(entry);
        // The id is NUL-terminated inside its field and zero after the terminator.
        const void* nul = std::memchr(id, 0, id_field_size);
        if (!nul)
            return SL_ERROR_IO;
        const size_t id_size = static_cast<size_t>(static_cast<const char*>(nul) - id);
        for (size_t j = id_size; j < id_field_size; ++j) {
            if (entry[j] != 0)
                return SL_ERROR_IO;
        }
        if (!valid_section_id(id) || sl_load_le32(entry + 68) != 0)
            return SL_ERROR_IO;
        const uint64_t offset = sl_load_le64(entry + 72);
        const uint64_t section_size = sl_load_le64(entry + 80);
        if (offset != align16(end) || offset > size || section_size > size - offset)
            return SL_ERROR_IO;
        for (uint64_t j = end; j < offset; ++j) {
            if (data[j] != 0)
                return SL_ERROR_IO;
        }
        const size_t at = static_cast<size_t>(offset);
        const size_t length = static_cast<size_t>(section_size);
        if (sl_load_le64(entry + 88) != sl_hash_xxh3(data + at, length, 0))
            return SL_ERROR_IO;
        for (const DecodedSection& other : out.sections) {
            if (std::strcmp(other.id, id) == 0)
                return SL_ERROR_IO;
        }
        if ((i == 0) != (std::strcmp(id, meta_id) == 0))
            return SL_ERROR_IO;
        (void)out.sections.push_back(DecodedSection{id, sl_load_le32(entry + 64), data + at, length});
        if (std::strcmp(id, image_id) == 0)
            image = &out.sections.back();
        end = offset + section_size;
    }
    if (end != size)
        return SL_ERROR_IO;
    return decode_metadata(out.sections[0], image, out);
}

} // namespace sonar::fs::save
