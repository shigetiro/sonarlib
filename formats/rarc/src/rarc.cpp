// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/endian.h>
#include <sonar/fmt/rarc/bti.h>
#include <sonar/fmt/rarc/rarc.h>

#include <cctype>
#include <cstring>

namespace {

bool eq_icase(const char* a, size_t a_len, const char* b) {
    for (size_t i = 0; i < a_len; ++i) {
        if (b[i] == '\0')
            return false;
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return b[a_len] == '\0';
}

const char* safe_str(const sl_rarc_view* view, uint32_t offset) {
    if (!view || offset >= view->string_table_length)
        return nullptr;
    const size_t base = static_cast<size_t>(view->header_length) + view->string_table_offset;
    const size_t start = base + offset;
    const size_t limit = base + view->string_table_length;
    if (start >= view->size || limit > view->size)
        return nullptr;
    for (size_t i = start; i < limit; ++i) {
        if (view->base[i] == 0)
            return reinterpret_cast<const char*>(view->base + start);
    }
    return nullptr;
}

} // namespace

extern "C" {

uint16_t sl_rarc_hash_name(const char* name) {
    if (!name)
        return 0;
    uint16_t hash = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(name); *p != 0; ++p)
        hash = static_cast<uint16_t>(hash * 3u + *p);
    return hash;
}

sl_result sl_rarc_parse(const void* data, size_t size, sl_rarc_view* out) {
    if (!data || !out || size < SL_RARC_HEADER_SIZE + 32u)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* p = static_cast<const uint8_t*>(data);
    if (p[0] != 'R' || p[1] != 'A' || p[2] != 'R' || p[3] != 'C')
        return SL_ERROR_INVALID_ARGUMENT;

    const uint32_t header_length = sl_load_be32(p + 8);
    const uint32_t data_offset = sl_load_be32(p + 12);
    const uint32_t data_length = sl_load_be32(p + 16);
    if (header_length < SL_RARC_HEADER_SIZE || static_cast<size_t>(header_length) + 32u > size)
        return SL_ERROR_INVALID_ARGUMENT;

    const uint8_t* info = p + header_length;
    const uint32_t num_nodes = sl_load_be32(info + 0);
    const uint32_t node_offset = sl_load_be32(info + 4);
    const uint32_t num_entries = sl_load_be32(info + 8);
    const uint32_t entry_offset = sl_load_be32(info + 12);
    const uint32_t str_len = sl_load_be32(info + 16);
    const uint32_t str_offset = sl_load_be32(info + 20);
    const uint16_t next_id = sl_load_be16(info + 24);
    const uint8_t sync_ids = info[26];

    const size_t nodes_end =
        static_cast<size_t>(header_length) + node_offset + static_cast<size_t>(num_nodes) * SL_RARC_NODE_SIZE;
    const size_t entries_end =
        static_cast<size_t>(header_length) + entry_offset + static_cast<size_t>(num_entries) * SL_RARC_ENTRY_SIZE;
    const size_t str_end = static_cast<size_t>(header_length) + str_offset + str_len;
    const size_t data_base = static_cast<size_t>(header_length) + data_offset;
    if (nodes_end > size || entries_end > size || str_end > size || data_base > size)
        return SL_ERROR_INVALID_ARGUMENT;

    out->base = p;
    out->size = size;
    out->header_length = header_length;
    out->data_offset = data_offset;
    out->data_length = data_length;
    out->node_count = num_nodes;
    out->node_offset = node_offset;
    out->entry_count = num_entries;
    out->entry_offset = entry_offset;
    out->string_table_offset = str_offset;
    out->string_table_length = str_len;
    out->next_free_file_id = next_id;
    out->sync_ids = sync_ids;
    return SL_OK;
}

sl_result sl_rarc_get_node(const sl_rarc_view* view, uint32_t index, sl_rarc_node* out) {
    if (!view || !out || index >= view->node_count)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint8_t* p =
        view->base + view->header_length + view->node_offset + static_cast<size_t>(index) * SL_RARC_NODE_SIZE;
    const uint32_t name_offset = sl_load_be32(p + 4);
    const char* name = safe_str(view, name_offset);
    if (!name)
        return SL_ERROR_INVALID_ARGUMENT;
    out->type = sl_load_be32(p + 0);
    out->name = name;
    out->name_hash = sl_load_be16(p + 8);
    out->entry_count = sl_load_be16(p + 10);
    out->first_entry = sl_load_be32(p + 12);
    return SL_OK;
}

sl_result sl_rarc_get_entry(const sl_rarc_view* view, uint32_t index, sl_rarc_entry* out) {
    if (!view || !out || index >= view->entry_count)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint8_t* p =
        view->base + view->header_length + view->entry_offset + static_cast<size_t>(index) * SL_RARC_ENTRY_SIZE;
    const uint32_t flags_and_name = sl_load_be32(p + 4);
    const uint8_t flags = static_cast<uint8_t>(flags_and_name >> 24);
    const uint32_t name_offset = flags_and_name & 0x00FFFFFFu;
    const char* name = safe_str(view, name_offset);
    if (!name)
        return SL_ERROR_INVALID_ARGUMENT;

    const uint32_t data_offset = sl_load_be32(p + 8);
    const uint32_t data_size = sl_load_be32(p + 12);
    const uint8_t* data_ptr = nullptr;
    if ((flags & SL_RARC_ATTR_DIR) == 0) {
        const size_t file_start = static_cast<size_t>(view->header_length) + view->data_offset + data_offset;
        if (file_start + data_size > view->size)
            return SL_ERROR_INVALID_ARGUMENT;
        data_ptr = view->base + file_start;
    }

    out->file_id = sl_load_be16(p + 0);
    out->name_hash = sl_load_be16(p + 2);
    out->flags = flags;
    out->name = name;
    out->data_offset = data_offset;
    out->data_size = data_size;
    out->data = data_ptr;
    return SL_OK;
}

sl_result sl_rarc_find_file(const sl_rarc_view* view, const char* path, sl_rarc_entry* out) {
    if (!view || !path || !out || view->node_count == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    while (*path == '/')
        ++path;
    if (*path == '\0')
        return SL_ERROR_NOT_FOUND;

    uint32_t cur_node_idx = 0;
    const char* p = path;
    while (*p != '\0') {
        const char* slash = std::strchr(p, '/');
        const size_t seg_len = slash ? static_cast<size_t>(slash - p) : std::strlen(p);
        const bool is_last = (slash == nullptr) || (slash[1] == '\0');

        sl_rarc_node node{};
        if (sl_rarc_get_node(view, cur_node_idx, &node) != SL_OK)
            return SL_ERROR_INVALID_ARGUMENT;

        bool found = false;
        for (uint32_t i = 0; i < node.entry_count; ++i) {
            sl_rarc_entry entry{};
            if (sl_rarc_get_entry(view, node.first_entry + i, &entry) != SL_OK)
                continue;
            if (!eq_icase(p, seg_len, entry.name))
                continue;
            if (is_last) {
                if ((entry.flags & SL_RARC_ATTR_DIR) != 0)
                    return SL_ERROR_NOT_FOUND;
                *out = entry;
                return SL_OK;
            }
            if ((entry.flags & SL_RARC_ATTR_DIR) == 0 || entry.data_offset >= view->node_count)
                return SL_ERROR_NOT_FOUND;
            cur_node_idx = entry.data_offset;
            found = true;
            break;
        }
        if (!found)
            return SL_ERROR_NOT_FOUND;
        if (!slash)
            break;
        p = slash + 1;
        while (*p == '/')
            ++p;
    }
    return SL_ERROR_NOT_FOUND;
}

sl_result sl_rarc_find_by_id(const sl_rarc_view* view, uint16_t file_id, sl_rarc_entry* out) {
    if (!view || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < view->entry_count; ++i) {
        sl_rarc_entry entry{};
        if (sl_rarc_get_entry(view, i, &entry) != SL_OK)
            continue;
        if ((entry.flags & SL_RARC_ATTR_DIR) == 0 && entry.file_id == file_id) {
            *out = entry;
            return SL_OK;
        }
    }
    return SL_ERROR_NOT_FOUND;
}

sl_result sl_bti_read_be(const void* data, size_t size, sl_bti_header* out) {
    if (!data || !out || size < SL_BTI_HEADER_SIZE)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto* p = static_cast<const uint8_t*>(data);
    out->format = p[0x00];
    out->alpha_enabled = p[0x01];
    out->width = sl_load_be16(p + 0x02);
    out->height = sl_load_be16(p + 0x04);
    out->wrap_s = p[0x06];
    out->wrap_t = p[0x07];
    out->index_texture = p[0x08];
    out->palette_format = p[0x09];
    out->palette_count = sl_load_be16(p + 0x0A);
    out->palette_offset = sl_load_be32(p + 0x0C);
    out->mipmap_enabled = p[0x10];
    out->edge_lod = p[0x11];
    out->bias_clamp = p[0x12];
    out->max_aniso = p[0x13];
    out->min_filter = p[0x14];
    out->mag_filter = p[0x15];
    out->min_lod = static_cast<int8_t>(p[0x16]);
    out->max_lod = static_cast<int8_t>(p[0x17]);
    out->mipmap_count = p[0x18];
    out->unknown = p[0x19];
    out->lod_bias = static_cast<int16_t>(sl_load_be16(p + 0x1A));
    out->image_offset = sl_load_be32(p + 0x1C);
    return SL_OK;
}

} // extern "C"
