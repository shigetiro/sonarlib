// SPDX-License-Identifier: GPL-3.0-or-later
// A tree a port's host build keeps in its own memory, as host structures with pointers of the host's size: its
// objects, models and lists read once into the console's layout, words in the host's order, and compiled from there
// as a tree in the console's memory.
#include <sonar/kit/ninja/ninja.h>

#include "compile.hpp"
#include "read.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/vector.hpp>

#include <cstdint>
#include <cstring>

namespace {

constexpr uint32_t image_base = 0x1000;               // the first object's address: 0 is none
constexpr size_t object_bytes = 0x38;                 // NJS_OBJECT's on the console
constexpr size_t model_bytes = 0x18;                  // NJS_CNK_MODEL's
constexpr size_t list_limit = size_t{1} << 24;        // the most bytes of one list
constexpr size_t image_limit = 0xFFFFF000u - 0x1000u; // the image's bytes, so that every address fits 32 bits

uint64_t key_of(const void* p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

// The tree in the console's layout: its objects, then its models, then their lists, at image_base.
struct Image {
    sonar::Vector<const sl_ninja_host_object*> objects;
    sonar::Vector<const sl_ninja_host_chunk_model*> models;
    sonar::HashMap<uint64_t, uint32_t> object_index; // each object's index in objects
    sonar::HashMap<uint64_t, uint32_t> model_index;  // each model's in models
    sonar::Vector<uint8_t> bytes;

    // The index of p in list under index, added at the end when new; false when out of memory.
    template <class T>
    static bool add(sonar::Vector<const T*>& list, sonar::HashMap<uint64_t, uint32_t>& index, const T* p) {
        if (index.find(key_of(p)))
            return true;
        const auto at = static_cast<uint32_t>(list.size());
        return index.insert(key_of(p), at).value && list.push_back(p);
    }

    // Every object the root reaches by children and siblings, each once, and their models.
    sl_result gather(const sl_ninja_host_object* root) {
        sonar::Vector<const sl_ninja_host_object*> stack;
        if (!stack.push_back(root))
            return SL_ERROR_OUT_OF_MEMORY;
        while (!stack.empty()) {
            const sl_ninja_host_object* o = stack.back();
            stack.pop_back();
            if (object_index.find(key_of(o)))
                continue;
            if (objects.size() >= sonar::ninja::node_limit)
                return SL_ERROR_UNSUPPORTED;
            if (!add(objects, object_index, o))
                return SL_ERROR_OUT_OF_MEMORY;
            if (o->model && !add(models, model_index, static_cast<const sl_ninja_host_chunk_model*>(o->model)))
                return SL_ERROR_OUT_OF_MEMORY;
            if ((o->sibling && !stack.push_back(o->sibling)) || (o->child && !stack.push_back(o->child)))
                return SL_ERROR_OUT_OF_MEMORY;
        }
        return SL_OK;
    }

    uint32_t object_address(const sl_ninja_host_object* o) const {
        const uint32_t* i = o ? object_index.find(key_of(o)) : nullptr;
        return i ? image_base + static_cast<uint32_t>(*i * object_bytes) : 0;
    }
    uint32_t models_base() const { return image_base + static_cast<uint32_t>(objects.size() * object_bytes); }
    uint32_t model_address(const void* m) const {
        const uint32_t* i = m ? model_index.find(key_of(m)) : nullptr;
        return i ? models_base() + static_cast<uint32_t>(*i * model_bytes) : 0;
    }

    void put(size_t at, uint32_t word) { std::memcpy(bytes.data() + at, &word, 4); }
    void put(size_t at, const void* words, size_t count) { std::memcpy(bytes.data() + at, words, 4 * count); }

    // The records and the lists, in the console's layout with the host's words: SL_OK, or a list's failure.
    sl_result lay_out() {
        // Each model's lists' sizes, the vertex list's then the polygon list's.
        sonar::Vector<size_t> sizes;
        if (!sizes.resize(2 * models.size(), 0))
            return SL_ERROR_OUT_OF_MEMORY;
        size_t total = objects.size() * object_bytes + models.size() * model_bytes;
        for (size_t m = 0; m < models.size(); ++m) {
            const void* lists[2] = {models[m]->vertices, models[m]->polygons};
            for (size_t k = 0; k < 2; ++k) {
                if (!lists[k])
                    continue;
                const sl_result r = sonar::ninja::host_list_size(
                    lists[k], list_limit, k == 0 ? SL_NINJA_LIST_VERTEX : SL_NINJA_LIST_POLYGON, &sizes[2 * m + k]);
                if (r != SL_OK)
                    return r;
                total += (sizes[2 * m + k] + 3) & ~size_t{3};
                if (total > image_limit)
                    return SL_ERROR_UNSUPPORTED;
            }
        }
        if (!bytes.resize(total, 0))
            return SL_ERROR_OUT_OF_MEMORY;
        for (size_t i = 0; i < objects.size(); ++i) {
            const sl_ninja_host_object& o = *objects[i];
            const size_t at = i * object_bytes;
            put(at, o.flags);
            put(at + 0x04, model_address(o.model));
            put(at + 0x08, o.position, 3);
            put(at + 0x14, o.angles, 3);
            put(at + 0x20, o.scale, 3);
            put(at + 0x2C, object_address(o.child));
            put(at + 0x30, object_address(o.sibling));
            put(at + 0x34, &o.quaternion_w, 1);
        }
        size_t list_at = objects.size() * object_bytes + models.size() * model_bytes;
        for (size_t m = 0; m < models.size(); ++m) {
            const sl_ninja_host_chunk_model& model = *models[m];
            const size_t at = objects.size() * object_bytes + m * model_bytes;
            const void* lists[2] = {model.vertices, model.polygons};
            for (size_t k = 0; k < 2; ++k) {
                if (!lists[k])
                    continue;
                std::memcpy(bytes.data() + list_at, lists[k], sizes[2 * m + k]);
                put(at + 4 * static_cast<size_t>(k), image_base + static_cast<uint32_t>(list_at));
                list_at += (sizes[2 * m + k] + 3) & ~size_t{3};
            }
            put(at + 0x08, model.center, 3);
            put(at + 0x14, &model.radius, 1);
        }
        return SL_OK;
    }
};

} // namespace

extern "C" {

sl_result sl_ninja_compile_chunk_host(const void* root, uint32_t flags, sl_ninja_model** out, sl_ninja_host_node* nodes,
                                      uint32_t node_capacity) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!root || (!nodes && node_capacity) || (flags & ~sonar::ninja::compile_flags) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    Image image;
    const bool alone = (flags & SL_NINJA_COMPILE_MODEL) != 0;
    sl_result r = SL_OK;
    if (alone) {
        if (!Image::add(image.models, image.model_index, static_cast<const sl_ninja_host_chunk_model*>(root)))
            return SL_ERROR_OUT_OF_MEMORY;
    } else if ((r = image.gather(static_cast<const sl_ninja_host_object*>(root))) != SL_OK) {
        return r;
    }
    if ((r = image.lay_out()) != SL_OK)
        return r;

    sl_ninja_buffer buffer{image.bytes.data(), image.bytes.size(), image_base};
    sl_ninja_source source{};
    source.struct_size = sizeof source;
    source.memory = sl_ninja_buffer_memory;
    source.user = &buffer;
    source.flags = SL_NINJA_SOURCE_HOST_ORDER;
    const uint32_t address = alone ? image.models_base() : image_base;
    if ((r = sl_ninja_compile_chunk(&source, address, flags, out)) != SL_OK)
        return r;

    const sl_ninja_model_node* compiled = nullptr;
    const uint32_t count = sl_ninja_model_nodes(*out, &compiled);
    const uint32_t models_base = image.models_base();
    for (uint32_t i = 0; i < count && i < node_capacity; ++i) {
        const sl_ninja_model_node& n = compiled[i];
        nodes[i] = sl_ninja_host_node{};
        if (n.address >= image_base && n.address < models_base)
            nodes[i].object = image.objects[(n.address - image_base) / object_bytes];
        if (n.model >= models_base && (n.model - models_base) / model_bytes < image.models.size())
            nodes[i].model = image.models[(n.model - models_base) / model_bytes];
    }
    return SL_OK;
}

} // extern "C"
