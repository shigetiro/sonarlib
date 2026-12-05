// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/world_occlusion.hpp"

#include "fs/host_io.hpp"
#include "render/classes.hpp"
#include "render/hit_records.hpp"
#include "render/lights.hpp"
#include "render/occlusion_bake.hpp"
#include "render/shadows.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/log.h>
#include <sonar/time.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace sonar::render {

namespace {

constexpr uint8_t magic[4] = {'S', 'L', 'A', 'O'};
constexpr uint32_t format_version = 2;
constexpr size_t pack_header = 20; // magic, version, entries, neighbors, values
constexpr size_t entry_size = 24;  // key, first neighbor and count, first value and count
constexpr size_t hash_size = 8;
constexpr uint64_t hash_seed = 0x534c414fu;
constexpr uint32_t open_word = 0xFFFFFFFFu;
constexpr uint32_t none = UINT32_MAX;
constexpr uint32_t records_a_key = 4; // a key's records kept, the newest
constexpr char pack_extension[] = ".slao";
constexpr size_t pack_name_size = 16 + 5;

uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0xff51afd7ed558ccdull;
}

// A word's openness as a fade of 1 to 255 shows it: its high half mixed toward its low half, 0 to 65535.
uint32_t shown_at(uint32_t word, uint32_t fade) {
    const uint32_t fresh = word & 0xFFFFu, shown = word >> 16;
    return (shown * (255 - fade) + fresh * fade + 127) / 255;
}

// Whether a transform moved from where it was first seen: its translation by more than a tenth of a meter (of a
// unit without one), or its other parts by more than a hundredth.
bool moved(const sl_mat34& a, const sl_mat34& b, float meter) {
    const float reach = 0.1f * (meter > 0.0f ? meter : 1.0f);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            if (std::fabs(a.m[i][j] - b.m[i][j]) > (j == 3 ? reach : 0.01f))
                return true;
    return false;
}

float determinant(const sl_mat34& w) {
    return w.m[0][0] * (w.m[1][1] * w.m[2][2] - w.m[1][2] * w.m[2][1]) -
           w.m[0][1] * (w.m[1][0] * w.m[2][2] - w.m[1][2] * w.m[2][0]) +
           w.m[0][2] * (w.m[1][0] * w.m[2][1] - w.m[1][1] * w.m[2][0]);
}

uint32_t read_index(const uint8_t* indices, uint32_t format, uint32_t at) {
    if (format == SL_INDEX_U16) {
        uint16_t i;
        std::memcpy(&i, indices + size_t{at} * 2, 2);
        return i;
    }
    uint32_t i;
    std::memcpy(&i, indices + size_t{at} * 4, 4);
    return i;
}

// A normal of a format the shapes read (FLOAT3, FLOAT4 or SNORM16X4); false for any other.
bool read_normal(const uint8_t* p, uint32_t format, float (&n)[3]) {
    if (format == SL_VERTEX_FLOAT3 || format == SL_VERTEX_FLOAT4) {
        std::memcpy(n, p, sizeof n);
        return std::isfinite(n[0]) && std::isfinite(n[1]) && std::isfinite(n[2]);
    }
    if (format == SL_VERTEX_SNORM16X4) {
        int16_t s[3];
        std::memcpy(s, p, sizeof s);
        for (int k = 0; k < 3; ++k)
            n[k] = static_cast<float>(s[k]) / 32767.0f;
        return true;
    }
    return false;
}

} // namespace

bool place_contacts(const Frame& current, const Frame* previous, float alpha, Vector<FrameContact>& out) {
    out.clear();
    const size_t before = previous ? previous->contacts.size() : 0;
    if (!out.reserve(current.contacts.size() + before))
        return false;
    alpha = std::clamp(alpha, 0.0f, 1.0f);
    // Both by owner (classes.cpp), walked together; those gone kept apart, after current's.
    FrameContact gone[max_contacts];
    uint32_t gone_count = 0;
    const auto leave = [&](const FrameContact& was) {
        if (was.owner != 0 && gone_count < max_contacts && was.fade * (1.0f - alpha) > 0.0f) {
            gone[gone_count] = was;
            gone[gone_count++].fade *= 1.0f - alpha;
        }
    };
    size_t p = 0;
    for (const FrameContact& c : current.contacts) {
        for (; p < before && previous->contacts[p].owner < c.owner; ++p)
            leave(previous->contacts[p]);
        FrameContact placed = c;
        if (c.owner != 0 && p < before && previous->contacts[p].owner == c.owner) {
            const FrameContact& was = previous->contacts[p++];
            float d2 = 0.0f, largest = 0.0f;
            for (int k = 0; k < 3; ++k) {
                d2 += (c.center[k] - was.center[k]) * (c.center[k] - was.center[k]);
                largest = std::max(largest, std::max(c.half[k], was.half[k]));
            }
            if (d2 <= 16.0f * largest * largest) {
                for (int k = 0; k < 3; ++k) {
                    placed.center[k] = was.center[k] + (c.center[k] - was.center[k]) * alpha;
                    placed.half[k] = was.half[k] + (c.half[k] - was.half[k]) * alpha;
                }
                placed.fade = was.fade + (c.fade - was.fade) * alpha;
            }
        } else if (c.owner != 0 && previous) {
            placed.fade *= alpha;
        }
        if (placed.fade > 0.0f)
            (void)out.push_back(placed);
    }
    for (; p < before; ++p)
        leave(previous->contacts[p]);
    for (uint32_t g = 0; g < gone_count && out.size() < max_contacts; ++g)
        (void)out.push_back(gone[g]);
    return true;
}

void contact_uniforms(const sl_mat34& view, const FrameContact* contacts, uint32_t count, ContactUniforms& out) {
    std::memset(&out, 0, sizeof out);
    Mat34 world;
    if (!inverse_affine(Mat34(view), world))
        return;
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k) {
            out.world[r][k] = world.m[r][k];
            // A normal goes to eye space by the inverse transpose of the view's rotation, so back by its transpose.
            out.normal[r][k] = k < 3 ? view.m[k][r] : 0.0f;
        }
    count = std::min(count, max_contacts);
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const FrameContact& c = contacts[i];
        if (!(std::min(c.half[0], std::min(c.half[1], c.half[2])) > 0.0f) || !(c.fade > 0.0f))
            continue;
        float (&rows)[3][4] = out.contacts[n++];
        for (int k = 0; k < 3; ++k) {
            rows[0][k] = c.center[k];
            rows[1][k] = 1.0f / c.half[k];
            rows[2][k] = c.half[k] * c.half[k];
        }
        rows[0][3] = contact_strength * std::min(c.fade, 1.0f);
    }
    out.count[0] = n;
}

struct WorldOcclusion::Shape {
    // Captured on the game thread.
    sl_mat34 world{};
    uint32_t stride = 0, position_offset = 0, position_format = 0, normal_offset = 0, normal_format = 0;
    bool normals = false;
    bool cull_front = false;
    Vector<uint8_t> vertices;   // the span's
    Vector<uint32_t> triangles; // three of the span's vertices each
    // A cut-out's (occlusion_cut): its record, its mask (null: none) and its span's vertices' s, t and alpha (0 to
    // 255), three floats each; or one that stops no ray.
    bool cut = false, unseen = false;
    CutoutRecord record{};
    Mask* mask = nullptr;
    Vector<float> cut_attributes;
    // Made by the bake.
    bool made = false, broken = false, mirrored = false, undecided = false;
    Vector<float> positions; // the span's, in the world
    Vector<uint8_t> sides;   // a triangle's: occlusion_front or occlusion_back; 0: the side the meshes' normals face
    float lo[3] = {}, hi[3] = {};
    uint64_t content = 0;
    double vote = 0.0; // the area whose normals face their winding's side, less the area whose face the other

    // Makes the rest from what was captured, which it then frees.
    void make() {
        made = true;
        build();
        vertices.reset();
    }
    void build();
};

struct WorldOcclusion::Mask {
    uint64_t hash = 0;
    uint32_t users = 0;
    Vector<uint32_t> words;
};

struct WorldOcclusion::Placement {
    uint64_t key = 0;
    uint32_t mesh = 0;
    uint32_t lowest = 0, span = 0;
    sl_mat34 world{}; // at first sight
    Shape* shape = nullptr;
    uint32_t region = 0; // 0: none
    uint32_t fade = 0;
    uint32_t group = 0; // 0: none yet
    uint64_t first_seen = 0, seen = 0, counted = 0, advanced = 0;
    uint64_t shows = 0; // the record its region holds; 0: none
    bool captured = false, broken = false, occluder = false, receiver = false, moving = false;
};

struct WorldOcclusion::Job {
    struct Item {
        Shape* shape;
        uint64_t place_key;
        uint64_t shows; // the record its values are of; 0: none
        uint32_t span;
        bool occluder;
        bool receiver;
    };
    struct Result {
        uint64_t place_key;
        uint64_t record;
        uint32_t first; // into values
        uint32_t count;
    };
    // A receiver's values under a key, baked with the occluders whose contents neighbors names (sorted): in a pack, at
    // its first value, or in kept without one (pack none).
    struct Record {
        uint64_t id;
        uint32_t next; // the key's record before it; none: the first
        uint32_t pack;
        uint32_t first, count;
        uint32_t neighbors_first, neighbors_count;
    };
    struct Pack {
        uint64_t sequence;
        uint64_t size;
        uint64_t values_at; // its values' offset
        bool removed;
    };
    struct Side {
        uint32_t group;
        bool agree;
    };
    // A receiver to bake: its item, key and the contents of its neighbors, near_count of them from near_first.
    struct Due {
        uint32_t item;
        uint64_t key;
        uint32_t near_first, near_count;
    };

    // Handed over by the game thread.
    Vector<Item> items;
    Vector<uint64_t> gone; // the contents of the occluders that moved away, sorted
    uint32_t group = 0;
    const OcclusionScene* held = nullptr; // the game thread's scene, of scene_key's occluders
    fs::PathBuf directory;
    float meter = 0.0f;
    std::atomic<bool> cancel{false};
    // Kept between bakes.
    bool fixed = false;
    OcclusionBake how;
    Vector<Side> sides; // by group, the side a triangle undecided shows
    bool indexed = false;
    HashMap<uint64_t, uint32_t> keys; // a key's newest record
    Vector<Record> records;
    Vector<uint64_t> neighbors;
    Vector<uint16_t> kept;
    Vector<Pack> packs;
    uint64_t next_sequence = 1;
    uint64_t scene_key = 0; // the occluders of the game thread's scene; 0: none
    // Handed back.
    Vector<Result> results;
    Vector<uint16_t> values;
    OcclusionScene scene; // the occluders', where scene_built
    bool scene_built = false;
    uint32_t baked = 0, read = 0;
    uint32_t scene_triangles = 0;
    OcclusionStats stats;
    uint64_t ns = 0;
    const char* problem = nullptr;

    static void run(void* job) { static_cast<Job*>(job)->bake(); }
    void bake();
    void load_index();
    bool pack_path(uint64_t sequence, fs::PathBuf& out) const;
    uint32_t keep(uint64_t key, const uint64_t* near, uint32_t near_count, uint32_t pack, uint32_t first,
                  uint32_t count);
    bool fits(const Record& r, const Vector<uint64_t>& near, const Vector<uint64_t>& held_occluders) const;
    bool read_record(const Record& r, ByteBuffer& file, uint32_t& file_pack);
    void write_pack(const Vector<Due>& due, const Vector<uint64_t>& near, const Vector<uint32_t>& made);
};

void WorldOcclusion::Shape::build() {
    const uint32_t span = stride ? static_cast<uint32_t>(vertices.size() / stride) : 0u;
    const uint32_t triangle_count = static_cast<uint32_t>(triangles.size() / 3);
    if (span == 0 || !positions.resize(size_t{span} * 3) || !sides.resize(triangle_count)) {
        broken = true;
        return;
    }
    const sl_mat34& w = world;
    mirrored = determinant(w) < 0.0f;
    for (int k = 0; k < 3; ++k) {
        lo[k] = INFINITY;
        hi[k] = -INFINITY;
    }
    for (uint32_t v = 0; v < span; ++v) {
        float o[3];
        if (!read_position(vertices.data() + size_t{v} * stride + position_offset, position_format, o)) {
            broken = true;
            return;
        }
        float* q = positions.data() + size_t{v} * 3;
        for (int i = 0; i < 3; ++i) {
            q[i] = w.m[i][0] * o[0] + w.m[i][1] * o[1] + w.m[i][2] * o[2] + w.m[i][3];
            lo[i] = std::min(lo[i], q[i]);
            hi[i] = std::max(hi[i], q[i]);
        }
    }
    vote = 0.0;
    undecided = false;
    for (uint32_t t = 0; t < triangle_count; ++t) {
        const uint32_t* tri = triangles.data() + size_t{t} * 3;
        const float* a = positions.data() + size_t{tri[0]} * 3;
        const float* b = positions.data() + size_t{tri[1]} * 3;
        const float* c = positions.data() + size_t{tri[2]} * 3;
        const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        const float cr[3] = {u[1] * e[2] - u[2] * e[1], u[2] * e[0] - u[0] * e[2], u[0] * e[1] - u[1] * e[0]};
        float facing = 0.0f;
        if (normals) {
            float sum[3] = {};
            for (int k = 0; k < 3; ++k) {
                float n[3];
                if (!read_normal(vertices.data() + size_t{tri[k]} * stride + normal_offset, normal_format, n))
                    continue;
                for (int i = 0; i < 3; ++i)
                    sum[i] += w.m[i][0] * n[0] + w.m[i][1] * n[1] + w.m[i][2] * n[2];
            }
            facing = cr[0] * sum[0] + cr[1] * sum[1] + cr[2] * sum[2];
        }
        if (facing > 0.0f || facing < 0.0f) {
            sides[t] = facing > 0.0f ? occlusion_front : occlusion_back;
            // The normals' side of the winding in the mesh's own space, which a mirrored transform turns over.
            const double area = 0.5 * std::sqrt(double{cr[0]} * cr[0] + double{cr[1]} * cr[1] + double{cr[2]} * cr[2]);
            vote += (facing > 0.0f) != mirrored ? area : -area;
        } else {
            sides[t] = 0;
            undecided = true;
        }
    }
    sl_hash_state h;
    sl_hash_reset(&h, hash_seed);
    sl_hash_update(&h, positions.data(), positions.size() * sizeof(float));
    sl_hash_update(&h, triangles.data(), triangles.size() * sizeof(uint32_t));
    sl_hash_update(&h, sides.data(), sides.size());
    const uint8_t flags[2] = {mirrored ? uint8_t{1} : uint8_t{0}, cull_front ? uint8_t{1} : uint8_t{0}};
    sl_hash_update(&h, flags, sizeof flags);
    if (cut) {
        const uint64_t mask_hash = mask ? mask->hash : 0u;
        sl_hash_update(&h, &record, sizeof record);
        sl_hash_update(&h, &mask_hash, sizeof mask_hash);
        sl_hash_update(&h, cut_attributes.data(), cut_attributes.size() * sizeof(float));
    }
    content = sl_hash_digest(&h);
}

bool WorldOcclusion::Job::pack_path(uint64_t sequence, fs::PathBuf& out) const {
    char name[pack_name_size + 1];
    std::snprintf(name, sizeof name, "%016llx%s", static_cast<unsigned long long>(sequence), pack_extension);
    return out.assign(directory.c_str(), directory.size()) && out.join(name);
}

// Records a key's values made with near's neighbors, as the key's newest; the oldest goes past records_a_key.
// Returns the record, none when out of memory.
uint32_t WorldOcclusion::Job::keep(uint64_t key, const uint64_t* near, uint32_t near_count, uint32_t pack,
                                   uint32_t first, uint32_t count) {
    const uint32_t at = static_cast<uint32_t>(records.size());
    const uint32_t neighbors_first = static_cast<uint32_t>(neighbors.size());
    uint32_t* head = keys.find(key);
    const uint64_t id = mix(key, sl_hash_xxh3(near, size_t{near_count} * sizeof(uint64_t), hash_seed)) | 1u;
    if (neighbors.size() + near_count > UINT32_MAX || !neighbors.resize(neighbors.size() + near_count) ||
        !records.push_back({id, head ? *head : none, pack, first, count, neighbors_first, near_count}))
        return none;
    std::copy_n(near, near_count, neighbors.begin() + neighbors_first);
    if (head) {
        *head = at;
    } else if (!keys.insert(key, at).inserted) {
        return none;
    }
    uint32_t r = at;
    for (uint32_t n = 1; n < records_a_key && r != none; ++n)
        r = records[r].next;
    if (r != none)
        records[r].next = none;
    return at;
}

// Whether a record holds a receiver as its neighbors near have it: every one of them among the record's, and none of
// the record's an occluder gone that is not held again.
bool WorldOcclusion::Job::fits(const Record& r, const Vector<uint64_t>& near,
                               const Vector<uint64_t>& held_occluders) const {
    const uint64_t* had = neighbors.data() + r.neighbors_first;
    const uint64_t* had_end = had + r.neighbors_count;
    const uint64_t* at = had;
    for (const uint64_t n : near) {
        at = std::lower_bound(at, had_end, n);
        if (at == had_end || *at != n)
            return false;
    }
    if (gone.empty())
        return true;
    for (const uint64_t* h = had; h != had_end; ++h)
        if (std::binary_search(gone.begin(), gone.end(), *h) &&
            !std::binary_search(held_occluders.begin(), held_occluders.end(), *h))
            return false;
    return true;
}

void WorldOcclusion::Job::load_index() {
    indexed = true;
    if (directory.empty())
        return;
    struct Listing {
        Vector<uint64_t> sequences;
    } listing;
    const auto add = [](void* user, const char* name, bool is_directory) {
        const size_t size = std::strlen(name);
        if (is_directory || size != pack_name_size || std::memcmp(name + 16, pack_extension, 5) != 0)
            return true;
        uint64_t sequence = 0;
        for (size_t i = 0; i < 16; ++i) {
            const char c = name[i];
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0)
                return true;
            sequence = sequence << 4 | static_cast<uint64_t>(digit);
        }
        (void)static_cast<Listing*>(user)->sequences.push_back(sequence);
        return true;
    };
    if (fs::host_list(directory.c_str(), add, &listing) != SL_OK)
        return;
    std::sort(listing.sequences.begin(), listing.sequences.end());
    ByteBuffer file;
    for (const uint64_t sequence : listing.sequences) {
        next_sequence = std::max(next_sequence, sequence + 1);
        fs::PathBuf path;
        if (!pack_path(sequence, path) || fs::host_read_file(path.c_str(), file) != SL_OK)
            continue;
        const uint8_t* data = file.data();
        const size_t size = file.size();
        if (size < pack_header + hash_size || std::memcmp(data, magic, 4) != 0)
            continue;
        // An earlier version's pack is never read again: it goes.
        const uint32_t version = sl_load_le32(data + 4);
        if (version < format_version) {
            (void)fs::host_remove(path.c_str());
            continue;
        }
        if (version != format_version ||
            sl_load_le64(data + size - hash_size) != sl_hash_xxh3(data, size - hash_size, hash_seed))
            continue;
        const uint32_t entries = sl_load_le32(data + 8), neighbor_count = sl_load_le32(data + 12),
                       value_count = sl_load_le32(data + 16);
        const uint64_t values_at = pack_header + uint64_t{entries} * entry_size + uint64_t{neighbor_count} * 8;
        if (values_at + uint64_t{value_count} * 2 + hash_size != size)
            continue;
        const uint32_t pack = static_cast<uint32_t>(packs.size());
        Vector<uint64_t> near;
        if (!packs.push_back({sequence, size, values_at, false}) || !near.resize(neighbor_count))
            return;
        for (uint32_t n = 0; n < neighbor_count; ++n)
            near[n] = sl_load_le64(data + pack_header + size_t{entries} * entry_size + size_t{n} * 8);
        for (uint32_t e = 0; e < entries; ++e) {
            const uint8_t* at = data + pack_header + size_t{e} * entry_size;
            const uint32_t near_first = sl_load_le32(at + 8), near_count = sl_load_le32(at + 12);
            const uint32_t first = sl_load_le32(at + 16), count = sl_load_le32(at + 20);
            if (uint64_t{near_first} + near_count > neighbor_count || uint64_t{first} + count > value_count)
                continue;
            if (keep(sl_load_le64(at), near.data() + near_first, near_count, pack, first, count) == none)
                return;
        }
    }
}

bool WorldOcclusion::Job::read_record(const Record& r, ByteBuffer& file, uint32_t& file_pack) {
    const uint32_t first = static_cast<uint32_t>(values.size());
    if (r.pack == none) {
        if (uint64_t{r.first} + r.count > kept.size() || !values.resize(values.size() + r.count))
            return false;
        std::copy_n(kept.begin() + r.first, r.count, values.begin() + first);
        return true;
    }
    if (r.pack >= packs.size() || packs[r.pack].removed)
        return false;
    if (file_pack != r.pack) {
        file_pack = none;
        fs::PathBuf path;
        if (!pack_path(packs[r.pack].sequence, path) || fs::host_read_file(path.c_str(), file) != SL_OK ||
            file.size() != packs[r.pack].size ||
            sl_load_le64(file.data() + file.size() - hash_size) !=
                sl_hash_xxh3(file.data(), file.size() - hash_size, hash_seed))
            return false;
        file_pack = r.pack;
    }
    const uint8_t* values_at = file.data() + packs[r.pack].values_at;
    if (!values.resize(values.size() + r.count))
        return false;
    for (uint32_t v = 0; v < r.count; ++v)
        values[first + v] = sl_load_le16(values_at + (size_t{r.first} + v) * 2);
    return true;
}

// The receivers baked, due's made of them (their results from results' first on, in order), into a pack, and their
// records; without a folder, or one that cannot be written, their values are kept.
void WorldOcclusion::Job::write_pack(const Vector<Due>& due, const Vector<uint64_t>& near,
                                     const Vector<uint32_t>& made) {
    const size_t first_result = results.size() - made.size();
    uint64_t value_count = 0, neighbor_count = 0;
    for (const uint32_t m : made) {
        value_count += items[due[m].item].span;
        neighbor_count += due[m].near_count;
    }
    const uint64_t values_at = pack_header + made.size() * entry_size + neighbor_count * 8;
    const uint64_t size = values_at + value_count * 2 + hash_size;
    ByteBuffer file;
    bool written = false;
    uint32_t pack = none;
    if (!directory.empty() && value_count <= UINT32_MAX && size <= directory_limit &&
        file.resize(static_cast<size_t>(size))) {
        uint8_t* data = file.data();
        std::memcpy(data, magic, 4);
        sl_store_le32(data + 4, format_version);
        sl_store_le32(data + 8, static_cast<uint32_t>(made.size()));
        sl_store_le32(data + 12, static_cast<uint32_t>(neighbor_count));
        sl_store_le32(data + 16, static_cast<uint32_t>(value_count));
        uint32_t near_first = 0, first = 0;
        for (size_t e = 0; e < made.size(); ++e) {
            const Due& d = due[made[e]];
            const Result& r = results[first_result + e];
            uint8_t* at = data + pack_header + e * entry_size;
            sl_store_le64(at, d.key);
            sl_store_le32(at + 8, near_first);
            sl_store_le32(at + 12, d.near_count);
            sl_store_le32(at + 16, first);
            sl_store_le32(at + 20, r.count);
            for (uint32_t n = 0; n < d.near_count; ++n)
                sl_store_le64(data + pack_header + made.size() * entry_size + (size_t{near_first} + n) * 8,
                              near[d.near_first + n]);
            for (uint32_t v = 0; v < r.count; ++v)
                sl_store_le16(data + values_at + (size_t{first} + v) * 2, values[r.first + v]);
            near_first += d.near_count;
            first += r.count;
        }
        sl_store_le64(data + size - hash_size, sl_hash_xxh3(data, static_cast<size_t>(size - hash_size), hash_seed));
        fs::PathBuf path;
        const uint64_t sequence = next_sequence++;
        if (pack_path(sequence, path) && fs::host_create_directories(directory.c_str()) == SL_OK &&
            fs::host_write_atomic(path.c_str(), data, static_cast<size_t>(size)) == SL_OK) {
            pack = static_cast<uint32_t>(packs.size());
            written = packs.push_back({sequence, size, values_at, false});
        } else {
            problem = "its folder could not be written";
        }
    }
    // Each made record, at its value in the pack or kept.
    uint32_t first = 0;
    for (size_t e = 0; e < made.size(); ++e) {
        const Due& d = due[made[e]];
        Result& r = results[first_result + e];
        uint32_t at = first;
        if (!written) {
            at = static_cast<uint32_t>(kept.size());
            if (kept.size() + r.count > UINT32_MAX || !kept.resize(kept.size() + r.count)) {
                problem = "out of memory";
                return;
            }
            std::copy_n(values.begin() + r.first, r.count, kept.begin() + at);
        }
        const uint32_t record =
            keep(d.key, near.data() + d.near_first, d.near_count, written ? pack : none, at, r.count);
        if (record == none) {
            problem = "out of memory";
            return;
        }
        r.record = records[record].id;
        first += r.count;
    }
    if (!written)
        return;
    // The oldest packs go while all of them hold more than the folder's limit.
    uint64_t total = 0;
    for (const Pack& p : packs)
        total += p.removed ? 0u : p.size;
    for (Pack& p : packs) {
        if (total <= directory_limit || &p == &packs.back())
            break;
        if (p.removed)
            continue;
        fs::PathBuf old;
        if (pack_path(p.sequence, old))
            (void)fs::host_remove(old.c_str());
        p.removed = true;
        total -= p.size;
    }
}

void WorldOcclusion::Job::bake() {
    const uint64_t start = sl_time_now_ns();
    results.clear();
    values.clear();
    baked = read = 0;
    scene_triangles = 0;
    scene_built = false;
    stats = OcclusionStats{};
    problem = nullptr;
    for (const Item& item : items)
        if (!item.shape->made)
            item.shape->make();
    // The settings, fixed at the first bake: by the meter, or by the largest box side.
    if (!fixed) {
        float unit = meter;
        if (unit <= 0.0f) {
            float largest = 0.0f;
            for (const Item& item : items)
                if (!item.shape->broken)
                    for (int k = 0; k < 3; ++k)
                        largest = std::max(largest, item.shape->hi[k] - item.shape->lo[k]);
            unit = largest / 64.0f / 1.5f;
        }
        if (!(unit > 0.0f))
            return; // nothing with an extent yet: no bake fixes the settings
        how.radius = 1.5f * unit;
        how.rays = 16;
        how.spacing = 0.75f * unit;
        how.most_points = 32;
        how.lift = meter > 0.0f ? 0.025f * unit : how.radius / 60.0f;
        fixed = true;
    }
    // The side a triangle undecided shows, by most of the area of the group's placements at its first bake.
    bool agree = true, found = false;
    for (const Side& s : sides)
        if (s.group == group) {
            agree = s.agree;
            found = true;
        }
    if (!found) {
        double vote = 0.0;
        for (const Item& item : items)
            if (!item.shape->broken)
                vote += item.shape->vote;
        agree = vote >= 0.0;
        (void)sides.push_back({group, agree});
    }
    const auto side_of = [agree](const Shape& s, uint8_t side) -> uint8_t {
        if (side != 0)
            return side;
        const bool front = (agree != s.mirrored) != s.cull_front;
        return front ? occlusion_front : occlusion_back;
    };
    // The occluders, and their key by their contents: the characters' scene is built again wherever they changed.
    Vector<uint32_t> occluders;
    Vector<uint64_t> held_occluders;
    uint64_t sum = 0;
    for (uint32_t i = 0; i < items.size(); ++i)
        if (items[i].occluder && !items[i].shape->broken) {
            if (!occluders.push_back(i) || !held_occluders.push_back(items[i].shape->content))
                return;
            sum += mix(0, items[i].shape->content);
        }
    const uint64_t occluders_key = mix(sum, occluders.size()) | 1;
    std::sort(held_occluders.begin(), held_occluders.end());
    if (!indexed && !directory.empty())
        load_index();
    // Each receiver's key, from the settings and its content, and its neighbors, the occluders whose boxes come within
    // the bake's reach of its own. One of the key's records that holds them is read, the one it shows kept; with none,
    // it is baked.
    const float reach = how.radius + how.lift;
    Vector<Due> due;
    Vector<uint64_t> near, near_all;
    ByteBuffer file;
    uint32_t file_pack = none;
    for (uint32_t i = 0; i < items.size(); ++i) {
        const Item& item = items[i];
        const Shape& s = *item.shape;
        if (!item.receiver || s.broken)
            continue;
        near.clear();
        for (const uint32_t o : occluders) {
            const Shape& t = *items[o].shape;
            bool meets = true;
            for (int k = 0; k < 3 && meets; ++k)
                meets = t.lo[k] <= s.hi[k] + reach && t.hi[k] >= s.lo[k] - reach;
            if (meets && !near.push_back(t.content))
                return;
        }
        std::sort(near.begin(), near.end());
        (void)near.resize(static_cast<size_t>(std::unique(near.begin(), near.end()) - near.begin()));
        uint32_t settings[6] = {format_version, 0, how.rays, 0, how.most_points, s.undecided ? (agree ? 1u : 0u) : 2u};
        std::memcpy(&settings[1], &how.radius, 4);
        std::memcpy(&settings[3], &how.spacing, 4);
        uint32_t lift_bits;
        std::memcpy(&lift_bits, &how.lift, 4);
        const uint64_t key = mix(mix(sl_hash_xxh3(settings, sizeof settings, hash_seed), s.content), lift_bits) | 1;
        const uint32_t* head = keys.find(key);
        const Record* fit = nullptr;
        bool kept_shown = false;
        for (uint32_t r = head ? *head : none; r != none && !kept_shown; r = records[r].next) {
            const Record& record = records[r];
            if (record.count != item.span || !fits(record, near, held_occluders))
                continue;
            kept_shown = record.id == item.shows;
            if (!fit && (record.pack == none || !packs[record.pack].removed))
                fit = &record;
        }
        if (kept_shown)
            continue;
        const uint32_t first = static_cast<uint32_t>(values.size());
        if (fit && read_record(*fit, file, file_pack)) {
            if (!results.push_back({item.place_key, fit->id, first, item.span}))
                return;
            ++read;
            continue;
        }
        (void)values.resize(first);
        const uint32_t near_first = static_cast<uint32_t>(near_all.size());
        if (!near_all.resize(near_all.size() + near.size()) ||
            !due.push_back({i, key, near_first, static_cast<uint32_t>(near.size())}))
            return;
        std::copy(near.begin(), near.end(), near_all.begin() + near_first);
    }
    file.reset();
    if (due.empty() && occluders_key == scene_key) {
        ns = sl_time_now_ns() - start;
        return;
    }
    // The rest are baked against one scene of the occluders: the game thread's where they are the same, else a new
    // one handed back to it.
    const OcclusionScene* use = held;
    if (occluders_key != scene_key || !held) {
        Vector<float> triangles;
        size_t floats = 0;
        bool any_cut = false;
        for (const uint32_t o : occluders) {
            floats += items[o].shape->triangles.size() * 3;
            any_cut = any_cut || items[o].shape->cut;
        }
        scene = OcclusionScene{};
        // With cut-outs among them, each triangle's record or none and its vertices' attributes, and each cut-out's
        // record, its mask's words once.
        Vector<uint32_t> cuts;
        Vector<float> attributes;
        Vector<CutoutRecord> records_cut;
        Vector<uint32_t> words;
        Vector<const Mask*> masks;
        Vector<uint32_t> mask_at;
        if (!triangles.reserve(floats) || (any_cut && (!cuts.reserve(floats / 9) || !attributes.resize(floats)))) {
            problem = "out of memory";
            return;
        }
        for (const uint32_t o : occluders) {
            const Shape& s = *items[o].shape;
            const uint32_t first = static_cast<uint32_t>(triangles.size() / 9);
            for (const uint32_t v : s.triangles)
                for (int k = 0; k < 3; ++k)
                    (void)triangles.push_back(s.positions[size_t{v} * 3 + static_cast<size_t>(k)]);
            if (!any_cut)
                continue;
            uint32_t record = occlusion_uncut;
            if (s.cut) {
                CutoutRecord r = s.record;
                if (s.mask) {
                    size_t m = 0;
                    while (m < masks.size() && masks[m] != s.mask)
                        ++m;
                    if (m == masks.size()) {
                        const size_t at = words.size();
                        if (!masks.push_back(s.mask) || !mask_at.push_back(static_cast<uint32_t>(at)) ||
                            !words.resize(at + s.mask->words.size())) {
                            problem = "out of memory";
                            return;
                        }
                        std::copy(s.mask->words.begin(), s.mask->words.end(), words.begin() + at);
                    }
                    r.mask = mask_at[m];
                }
                record = static_cast<uint32_t>(records_cut.size());
                if (!records_cut.push_back(r)) {
                    problem = "out of memory";
                    return;
                }
            }
            const uint32_t count = static_cast<uint32_t>(s.triangles.size() / 3);
            for (uint32_t t = 0; t < count; ++t) {
                (void)cuts.push_back(record);
                if (record == occlusion_uncut)
                    continue;
                float* out = attributes.data() + (size_t{first} + t) * 9;
                for (size_t k = 0; k < 3; ++k)
                    std::copy_n(s.cut_attributes.data() + size_t{s.triangles[size_t{t} * 3 + k]} * 3, 3, out + k * 3);
            }
        }
        OcclusionCutouts cutouts;
        cutouts.records = records_cut.data();
        cutouts.record_count = static_cast<uint32_t>(records_cut.size());
        cutouts.words = words.data();
        cutouts.word_count = static_cast<uint32_t>(words.size());
        cutouts.triangle_cutouts = cuts.data();
        cutouts.triangle_attributes = attributes.data();
        if (!scene.build(triangles.data(), static_cast<uint32_t>(triangles.size() / 9), any_cut ? &cutouts : nullptr)) {
            problem = "out of memory";
            return;
        }
        scene_triangles = scene.triangle_count();
        scene_built = true;
        scene_key = occluders_key;
        use = &scene;
    }
    Vector<uint8_t> triangle_sides;
    Vector<float> open;
    Vector<uint32_t> made;
    for (uint32_t d = 0; d < due.size(); ++d) {
        if (cancel.load(std::memory_order_relaxed)) {
            results.clear();
            return;
        }
        const Item& item = items[due[d].item];
        const Shape& s = *item.shape;
        const uint32_t triangle_count = static_cast<uint32_t>(s.sides.size());
        if (!triangle_sides.resize(triangle_count) || !open.resize(item.span)) {
            problem = "out of memory";
            return;
        }
        for (uint32_t t = 0; t < triangle_count; ++t)
            triangle_sides[t] = side_of(s, s.sides[t]);
        if (!bake_occlusion(*use, s.positions.data(), item.span, s.triangles.data(), triangle_sides.data(),
                            triangle_count, how, open.data(), &stats)) {
            problem = "out of memory";
            return;
        }
        const uint32_t first = static_cast<uint32_t>(values.size());
        if (!values.resize(values.size() + item.span) || !made.push_back(d) ||
            !results.push_back({item.place_key, 0, first, item.span})) {
            problem = "out of memory";
            return;
        }
        for (uint32_t v = 0; v < item.span; ++v)
            values[first + v] = static_cast<uint16_t>(std::lround(std::clamp(open[v], 0.0f, 1.0f) * 65535.0f));
        ++baked;
    }
    if (!made.empty())
        write_pack(due, near_all, made);
    ns = sl_time_now_ns() - start;
}

WorldOcclusion::~WorldOcclusion() { stop(); }

void WorldOcclusion::configure(const char* directory, float meter) {
    if (!directory || !directory_.assign(directory))
        directory_.truncate(0);
    meter_ = meter > 0.0f && std::isfinite(meter) ? meter : 0.0f;
}

void WorldOcclusion::read(ReadFn fn, void* user) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    fn(user, words_.data(), static_cast<uint32_t>(words_.size()), version_.load(std::memory_order_relaxed),
       clears_.load(std::memory_order_relaxed));
}

WorldOcclusion::Mask* WorldOcclusion::keep_mask(const uint32_t* words, uint32_t count) {
    const uint64_t hash = mix(sl_hash_xxh3(words, size_t{count} * sizeof(uint32_t), hash_seed), count);
    if (Mask** found = masks_.find(hash)) {
        ++(*found)->users;
        return *found;
    }
    Mask* m = mem_new<Mask>();
    if (!m || !m->words.assign(words, count) || !masks_.insert(hash, m).inserted) {
        mem_delete(m);
        return nullptr;
    }
    m->hash = hash;
    m->users = 1;
    return m;
}

// Never while a bake runs, which reads the shapes and their masks.
void WorldOcclusion::drop_shape(Shape* s) {
    if (s && s->mask && --s->mask->users == 0) {
        (void)masks_.erase(s->mask->hash);
        mem_delete(s->mask);
    }
    mem_delete(s);
}

void WorldOcclusion::delete_shapes() {
    for (Placement* p : placements_) {
        drop_shape(p->shape);
        mem_delete(p);
    }
    placements_.clear();
    index_.clear();
    draw_cache_.clear();
}

void WorldOcclusion::clear() {
    if (running_) {
        job_->cancel.store(true, std::memory_order_relaxed);
        worker_.wait(group_);
        running_ = false;
    }
    // The job's settings and records stay, so that the same world reads its values again.
    if (job_) {
        job_->scene_key = 0;
        job_->scene = OcclusionScene{};
        job_->scene_built = false;
        job_->results.clear();
        job_->values.clear();
    }
    scene_ = OcclusionScene{};
    shown_.clear();
    changed_ = false;
    current_group_ = 0;
    if (placements_.empty() && words_.size() <= 1)
        return;
    delete_shapes();
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        words_.clear();
        free_.clear();
        delayed_.clear();
        clears_.fetch_add(1, std::memory_order_release);
        version_.fetch_add(1, std::memory_order_release);
    }
}

void WorldOcclusion::stop() {
    clear();
    worker_.stop();
    mem_delete(job_);
    job_ = nullptr;
}

uint32_t WorldOcclusion::allocate(uint32_t count) {
    for (size_t i = 0; i < free_.size(); ++i) {
        Range& r = free_[i];
        if (r.count < count)
            continue;
        const uint32_t first = r.first;
        r.first += count;
        r.count -= count;
        if (r.count == 0)
            free_.erase(i);
        return first;
    }
    const size_t first = words_.size();
    if (first + count > region_limit || !words_.resize(first + count))
        return 0;
    return static_cast<uint32_t>(first);
}

void WorldOcclusion::free_later(Range range) {
    // Out of memory, the range is lost to the words until clear().
    if (range.first != 0 && range.count != 0)
        (void)delayed_.push_back({range, submits_});
}

void WorldOcclusion::free_due() {
    for (size_t i = 0; i < delayed_.size();) {
        if (submits_ - delayed_[i].submit < free_delay) {
            ++i;
            continue;
        }
        const Range r = delayed_[i].range;
        delayed_.erase(i);
        // Into the free ranges by first, joined to its neighbors.
        size_t at = 0;
        while (at < free_.size() && free_[at].first < r.first)
            ++at;
        bool joined = false;
        if (at > 0 && free_[at - 1].first + free_[at - 1].count == r.first) {
            free_[at - 1].count += r.count;
            joined = true;
            if (at < free_.size() && free_[at - 1].first + free_[at - 1].count == free_[at].first) {
                free_[at - 1].count += free_[at].count;
                free_.erase(at);
            }
        } else if (at < free_.size() && r.first + r.count == free_[at].first) {
            free_[at].first = r.first;
            free_[at].count += r.count;
            joined = true;
        }
        if (!joined && free_.push_back(r))
            std::rotate(free_.begin() + at, free_.end() - 1, free_.end());
    }
}

void WorldOcclusion::fade_out(Placement& p) {
    if (p.region == 0)
        return;
    const std::lock_guard<std::mutex> lock(mutex_);
    const uint32_t region = allocate(p.span);
    if (region != 0) {
        for (uint32_t v = 0; v < p.span; ++v)
            words_[region + v] = shown_at(words_[p.region + v], p.fade) << 16 | 0xFFFFu;
    }
    free_later({p.region, p.span});
    p.region = region;
    p.fade = 1;
    p.advanced = 0;
    version_.fetch_add(1, std::memory_order_release);
}

void WorldOcclusion::capture_cut(const Mesh& mesh, uint32_t lowest, const OcclusionCut& cut, Shape& s) {
    if (cut.cover == RayCover::opaque || cut.cover == RayCover::cutout_whole)
        return;
    s.unseen = true;
    const uint32_t span = static_cast<uint32_t>(s.vertices.size() / s.stride);
    if (cut.cover != RayCover::cutout || !s.cut_attributes.resize(size_t{span} * 3))
        return;
    // Each vertex's first coordinates and color 0's alpha, white without, as the rays' words hold them.
    const HitVertexFormat format = hit_vertex_format(mesh, false);
    for (uint32_t v = 0; v < span; ++v) {
        uint8_t bytes[hit_vertex_bytes];
        hit_vertex(format, mesh.data.data() + size_t{lowest + v} * mesh.vertex_stride, bytes);
        float* out = s.cut_attributes.data() + size_t{v} * 3;
        uint32_t packed;
        std::memcpy(out, bytes + 12, 8);
        std::memcpy(&packed, bytes + 20, 4);
        out[2] = static_cast<float>(packed >> 24);
    }
    s.record = cut.record;
    s.record.mask = hit_none;
    if (cut.record.mask != hit_none && cut.mask && cut.mask_words) {
        s.mask = keep_mask(cut.mask, cut.mask_words);
        if (!s.mask) {
            s.cut_attributes.reset();
            return;
        }
        s.record.mask = 0;
    }
    s.cut = true;
    s.unseen = false;
}

bool WorldOcclusion::capture(const Frame& frame, const Resources& resources, uint32_t draw, Placement& p, bool holes,
                             CutFn cut, void* user) {
    p.captured = true;
    p.broken = true;
    const sl_draw_desc& d = frame.draws[draw].desc;
    const Mesh* mesh = resources.mesh(d.mesh.id, frame.serial);
    const Material* material = resources.material(d.material.id, frame.serial);
    if (!mesh || !material || raw(mesh->primitive) != SL_PRIMITIVE_TRIANGLES || mesh->terms ||
        mesh->morph_target_count != 0 || mesh->vertex_stride == 0)
        return false;
    const sl_vertex_attribute* position = nullptr;
    const sl_vertex_attribute* normal = nullptr;
    for (uint32_t a = 0; a < mesh->attribute_count; ++a) {
        const sl_vertex_attribute& attribute = mesh->attributes[a];
        const uint32_t semantic = raw(attribute.semantic), format = raw(attribute.format);
        if (semantic == SL_VERTEX_JOINTS)
            return false;
        if (semantic == SL_VERTEX_POSITION && shape_position(format))
            position = &attribute;
        if (semantic == SL_VERTEX_NORMAL &&
            (format == SL_VERTEX_FLOAT3 || format == SL_VERTEX_FLOAT4 || format == SL_VERTEX_SNORM16X4))
            normal = &attribute;
    }
    if (!position)
        return false;
    const uint32_t index_format = raw(mesh->index_format);
    const uint32_t elements = mesh->element_count();
    const uint32_t first = d.range.first;
    if (first >= elements)
        return false;
    uint32_t count = d.range.count ? d.range.count : elements - first;
    count -= count % 3;
    if (count == 0 || count > elements - first)
        return false;
    const size_t vertex_bytes = size_t{mesh->vertex_count} * mesh->vertex_stride;
    const size_t index_size = index_format == SL_INDEX_U16 ? 2u : index_format == SL_INDEX_U32 ? 4u : 0u;
    if (mesh->data.size() < vertex_bytes + size_t{mesh->index_count} * index_size)
        return false;
    const uint8_t* indices = index_size ? mesh->data.data() + vertex_bytes : nullptr;
    const auto vertex_at = [&](uint32_t e) { return indices ? read_index(indices, index_format, e) : e; };
    uint32_t lowest = UINT32_MAX, highest = 0;
    for (uint32_t e = first; e < first + count; ++e) {
        const uint32_t v = vertex_at(e);
        if (v >= mesh->vertex_count)
            return false;
        lowest = std::min(lowest, v);
        highest = std::max(highest, v);
    }
    const uint32_t span = highest - lowest + 1;
    if (span > span_limit)
        return false;
    Shape* s = mem_new<Shape>();
    if (!s ||
        !s->vertices.assign(mesh->data.data() + size_t{lowest} * mesh->vertex_stride,
                            size_t{span} * mesh->vertex_stride) ||
        !s->triangles.resize(count)) {
        mem_delete(s);
        return false;
    }
    for (uint32_t e = 0; e < count; ++e)
        s->triangles[e] = vertex_at(first + e) - lowest;
    s->world = p.world;
    s->stride = mesh->vertex_stride;
    s->position_offset = position->offset;
    s->position_format = raw(position->format);
    s->normals = normal != nullptr;
    s->normal_offset = normal ? normal->offset : 0u;
    s->normal_format = normal ? raw(normal->format) : 0u;
    s->cull_front = raw(material->cull) == SL_CULL_FRONT;
    if (holes) {
        OcclusionCut c;
        if (cut)
            cut(user, draw, c);
        capture_cut(*mesh, lowest, c, *s);
    }
    p.shape = s;
    p.lowest = lowest;
    p.span = span;
    p.broken = false;
    return true;
}

uint32_t WorldOcclusion::add(const Frame& frame, uint32_t draw, uint64_t key) {
    Placement* p = mem_new<Placement>();
    if (!p)
        return none;
    const uint32_t at = static_cast<uint32_t>(placements_.size());
    if (!placements_.push_back(p) || !index_.insert(key, at).inserted) {
        if (placements_.size() > at)
            placements_.pop_back();
        mem_delete(p);
        return none;
    }
    const sl_draw_desc& d = frame.draws[draw].desc;
    p->key = key;
    p->mesh = d.mesh.id;
    p->first_seen = submits_;
    const uint32_t x = d.xform_count && d.xforms ? d.xforms[0].id : 0u;
    if (x >= 1 && x <= frame.xform_count) {
        p->world = frame.xforms[x - 1].world;
    } else {
        for (int i = 0; i < 3; ++i)
            p->world.m[i][i] = 1.0f;
    }
    return at;
}

// Never while a bake runs, which reads the shapes: the movers' shapes go, the contents of those that occluded among
// the gone.
void WorldOcclusion::release_movers() {
    for (Placement* p : placements_) {
        if (!p->moving || !p->shape)
            continue;
        if (p->shape->made && !p->shape->broken && p->occluder) {
            if (gone_.size() >= gone_limit)
                gone_.erase(0);
            (void)gone_.push_back(p->shape->content);
        }
        drop_shape(p->shape);
        p->shape = nullptr;
    }
}

void WorldOcclusion::start_job(bool wait) {
    if (!job_) {
        job_ = mem_new<Job>();
        if (!job_)
            return;
    }
    release_movers();
    Job& job = *job_;
    job.items.clear();
    for (Placement* p : placements_)
        if (p->group == current_group_ && p->captured && !p->broken && !p->moving && (p->occluder || p->receiver) &&
            !job.items.push_back({p->shape, p->key, p->shows, p->span, p->occluder, p->receiver}))
            return;
    if (!job.gone.assign(gone_.data(), gone_.size()))
        return;
    std::sort(job.gone.begin(), job.gone.end());
    changed_ = false;
    job.group = current_group_;
    job.held = &scene_;
    // A goldens run's bake neither reads the disk nor writes it.
    if (wait || !job.directory.assign(directory_.c_str(), directory_.size()))
        job.directory.truncate(0);
    job.meter = meter_;
    job.cancel.store(false, std::memory_order_relaxed);
    if (wait) {
        job.bake();
        adopt();
        return;
    }
    // Never on the game thread outside a goldens run: without a worker, nothing bakes.
    if (!worker_.running() && !worker_.start(1, 2)) {
        if (!logged_) {
            logged_ = true;
            SL_WARN("render", "the baked ambient occlusion is off: its worker could not start");
        }
        return;
    }
    worker_.submit(group_, &Job::run, &job);
    running_ = true;
}

void WorldOcclusion::adopt() {
    Job& job = *job_;
    if (job.problem && !logged_) {
        logged_ = true;
        SL_WARN("render", "the baked ambient occlusion is missing some of the world: %s", job.problem);
    }
    if (job.scene_built) {
        std::swap(scene_, job.scene);
        job.scene = OcclusionScene{};
        job.scene_built = false;
        scene_radius_ = job.how.radius;
    }
    if (job.results.empty())
        return;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        for (const Job::Result& r : job.results) {
            const uint32_t* found = index_.find(r.place_key);
            if (!found)
                continue;
            Placement& p = *placements_[*found];
            if (p.moving || r.count != p.span)
                continue;
            const uint32_t region = allocate(p.span);
            if (region == 0) {
                if (!logged_) {
                    logged_ = true;
                    SL_WARN("render", "the baked ambient occlusion is missing some of the world: its words are full");
                }
                continue;
            }
            for (uint32_t v = 0; v < p.span; ++v) {
                const uint32_t shown = p.region ? shown_at(words_[p.region + v], p.fade) : 0xFFFFu;
                words_[region + v] = shown << 16 | uint32_t{job.values[r.first + v]};
            }
            free_later({p.region, p.span});
            p.region = region;
            p.fade = 1;
            p.advanced = 0;
            p.shows = r.record;
        }
        version_.fetch_add(1, std::memory_order_release);
    }
    baked_ += job.baked;
    read_ += job.read;
    // Once a group of placements seen together, at its first bake that baked or read any; after it, debug.
    const bool first = job.group != logged_group_;
    logged_group_ = job.group;
    if (job.baked == 0) {
        SL_LOG(first ? SL_LOG_INFO : SL_LOG_DEBUG, "render",
               "ambient occlusion: %u of the world's placements read, in %.1f ms on its worker", job.read,
               static_cast<double>(job.ns) / 1e6);
    } else {
        // Over the points' area: the mean occlusion, and the share of its variance the vertices hold (what a
        // vertex's value, interpolated, keeps of the occlusion across its triangles).
        const OcclusionStats& s = job.stats;
        const double area = std::max(s.area, 1e-30), mean = s.sum / area;
        const double variance = s.sum_squares / area - mean * mean;
        const double held = variance > 1e-12 ? std::clamp(1.0 - s.residual / area / variance, 0.0, 1.0) : 1.0;
        SL_LOG(first ? SL_LOG_INFO : SL_LOG_DEBUG, "render",
               "ambient occlusion: %u of the world's placements baked and %u read, in %.1f ms on its worker: %u "
               "triangles occluding, %llu points, %llu rays; occlusion %.3f on average, more than a tenth over %.0f%% "
               "of the area, %.0f%% of its variance held by the vertices",
               job.baked, job.read, static_cast<double>(job.ns) / 1e6, job.scene_triangles,
               static_cast<unsigned long long>(s.points), static_cast<unsigned long long>(s.rays), mean,
               100.0 * s.occluded_area / area, 100.0 * held);
    }
    job.results.clear();
    job.values.clear();
}

void WorldOcclusion::characters(const FrameContact* contacts, uint32_t count, bool wait, uint16_t* out) {
    // The fade's step: the share of fade_ms since the last call, at most 100 ms of it; a goldens run's at once.
    const uint64_t now = sl_time_now_ns();
    float step = 1.0f;
    if (!wait) {
        const uint64_t elapsed =
            characters_ns_ != 0 && now > characters_ns_ ? std::min<uint64_t>(now - characters_ns_, 100'000'000u) : 0u;
        step = static_cast<float>(static_cast<double>(elapsed) / (static_cast<double>(fade_ms) * 1e6));
    }
    characters_ns_ = now;
    shown_next_.clear();
    for (uint32_t i = 0; i < count; ++i) {
        const FrameContact& c = contacts[i];
        if (c.owner == 0) {
            out[i] = 0xFFFFu;
            continue;
        }
        const float target = scene_.triangle_count() && scene_radius_ > 0.0f
                                 ? openness_above(scene_, c.center, character_rays, scene_radius_)
                                 : 1.0f;
        // An owner seen at the last call moves toward it; one new to the contacts takes it.
        float open = target;
        for (const Shown& s : shown_)
            if (s.owner == c.owner) {
                open = s.open + std::clamp(target - s.open, -step, step);
                break;
            }
        (void)shown_next_.push_back({c.owner, open});
        const float fade = std::clamp(c.fade, 0.0f, 1.0f);
        out[i] = static_cast<uint16_t>(std::lround(std::clamp(1.0f - fade * (1.0f - open), 0.0f, 1.0f) * 65535.0f));
    }
    shown_.swap(shown_next_);
}

void WorldOcclusion::evict(const Frame& frame, const Resources& resources) {
    release_movers();
    bool removed = false;
    for (size_t i = 0; i < placements_.size();) {
        Placement* p = placements_[i];
        // The current group's are kept while their meshes are, seen or not: the world they stand in stays.
        const bool kept = p->group == current_group_ && !p->moving;
        if (resources.mesh(p->mesh, frame.serial) && (kept || submits_ - p->seen <= unseen_limit)) {
            ++i;
            continue;
        }
        if (kept && p->captured && !p->broken && p->occluder) {
            changed_ = true;
            last_change_ = submits_;
        }
        free_later({p->region, p->span});
        drop_shape(p->shape);
        mem_delete(p);
        placements_.swap_remove(i);
        removed = true;
    }
    if (!removed)
        return;
    index_.clear();
    for (uint32_t i = 0; i < placements_.size(); ++i)
        (void)index_.insert(placements_[i]->key, i);
    for (DrawCache& c : draw_cache_)
        c = {0, none};
}

void WorldOcclusion::submit(const Frame& frame, const Resources& resources, const OcclusionDraw* draws, bool wait,
                            ReadyFn ready, CutFn cut, void* user, uint32_t* words) {
    ++submits_;
    std::fill(words, words + frame.draw_count, 0u);
    if (words_.empty()) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!words_.push_back(open_word))
            return;
    }
    // The fade's step: its share of fade_ms since the last submit, at most 100 ms of it.
    const uint64_t now = sl_time_now_ns();
    uint32_t step = 8;
    if (wait) {
        step = 255;
    } else if (last_ns_ != 0 && now > last_ns_) {
        const uint64_t elapsed = std::min<uint64_t>(now - last_ns_, 100'000'000u);
        step = static_cast<uint32_t>(std::clamp<uint64_t>(elapsed * 255 / (fade_ms * 1'000'000u), 1, 255));
    }
    last_ns_ = now;
    if (running_ && group_.done()) {
        running_ = false;
        adopt();
    }
    if (draw_cache_.size() < frame.draw_count && !draw_cache_.resize(frame.draw_count, DrawCache{0, none}))
        return;
    // Each draw's placement, found by its key or made of a still draw (SL_DRAW_STATIC) seen for the first time. One
    // that moved from where it was first seen leaves for good. The groups of the others seen are counted, and those
    // new to this submit kept apart.
    tally_.clear();
    fresh_.clear();
    for (uint32_t i = 0; i < frame.draw_count; ++i) {
        DrawCache& c = draw_cache_[i];
        const uint32_t flags = draws[i].flags;
        const uint32_t view = frame.draws[i].view.id - 1;
        if (flags == 0 || !frame.draw_ok[i] || frame.classes[i].cls != SL_DRAW_CLASS_WORLD ||
            view >= frame.view_count || !lights_view(frame.views[view])) {
            c.placement = none;
            continue;
        }
        const DrawClass& cls = frame.classes[i];
        const sl_draw_desc& d = frame.draws[i].desc;
        const uint32_t x = d.xform_count && d.xforms ? d.xforms[0].id : 0u;
        const bool placed = x >= 1 && x <= frame.xform_count;
        uint64_t key = placed ? frame.xforms[x - 1].id : 0u;
        if (key == 0 && placed) {
            // A transform without an id is told apart by where it is, to a 16th of a unit.
            for (int k = 0; k < 3; ++k)
                key = mix(key, static_cast<uint64_t>(std::llround(frame.xforms[x - 1].world.m[k][3] * 16.0f)));
        }
        key = mix(mix(mix(key, d.mesh.id), d.range.first), d.range.count);
        const bool occluder = (flags & (occlusion_solid | occlusion_cut)) && cls.occludes && !cls.layer;
        const bool receiver = (flags & occlusion_receives) != 0;
        uint32_t p = c.key == key ? c.placement : none;
        if (p == none) {
            const uint32_t* found = index_.find(key);
            p = found ? *found : (cls.flags & SL_DRAW_STATIC) && (occluder || receiver) ? add(frame, i, key) : none;
        }
        c = {key, p};
        if (p == none)
            continue;
        Placement& pl = *placements_[p];
        pl.seen = submits_;
        if (pl.moving)
            continue;
        if (placed && moved(pl.world, frame.xforms[x - 1].world, meter_)) {
            pl.moving = true;
            fade_out(pl);
            if (pl.captured && !pl.broken && (pl.occluder || pl.receiver)) {
                changed_ = true;
                last_change_ = submits_;
            }
            continue;
        }
        if (pl.counted == submits_)
            continue;
        pl.counted = submits_;
        if (pl.group == 0) {
            (void)fresh_.push_back(p);
            continue;
        }
        size_t t = 0;
        while (t < tally_.size() && tally_[t].group != pl.group)
            ++t;
        if (t < tally_.size())
            ++tally_[t].count;
        else
            (void)tally_.push_back({pl.group, 1});
    }
    // The group of the placements seen together: one frame draws one world, so the groups it shows enough of become
    // the one it shows most of, and those new to it join it; new ones with no group shown enough start one, a world not
    // seen before or forgotten. A few of another group's (a model two worlds share) join none. The world of the
    // current group, the one seen last, is the one baked.
    uint32_t total = static_cast<uint32_t>(fresh_.size());
    for (const GroupTally& t : tally_)
        total += t.count;
    const uint32_t least = std::clamp(total / 8, 1u, group_least);
    uint32_t top = 0, most = 0, shown = 0;
    for (const GroupTally& t : tally_) {
        if (t.count < least)
            continue;
        ++shown;
        if (t.count > most) {
            top = t.group;
            most = t.count;
        }
    }
    if (shown > 1)
        for (Placement* p : placements_)
            for (const GroupTally& t : tally_)
                if (p->group == t.group && t.count >= least) {
                    p->group = top;
                    break;
                }
    if (top == 0 && !fresh_.empty())
        top = ++groups_;
    for (const uint32_t p : fresh_)
        placements_[p]->group = top;
    if (top != 0 && (top != current_group_ || shown > 1)) {
        current_group_ = top;
        changed_ = true;
        last_change_ = submits_;
    }
    // The current group's placements seen settle_submits submits since their first sight join: each is captured,
    // under a budget of elements a submit past the first, and its parts turn on, each staying on.
    const uint64_t settle = wait ? 0u : settle_submits;
    uint32_t budget = wait ? UINT32_MAX : capture_budget;
    bool captured_one = false, uncaptured = false;
    for (uint32_t i = 0; i < frame.draw_count; ++i) {
        const uint32_t p = draw_cache_[i].placement;
        if (p == none)
            continue;
        Placement& pl = *placements_[p];
        if (pl.moving || pl.group != current_group_ || submits_ - pl.first_seen < settle)
            continue;
        const uint32_t flags = draws[i].flags;
        const DrawClass& cls = frame.classes[i];
        const sl_draw_desc& d = frame.draws[i].desc;
        if (!pl.captured) {
            uint32_t elements = d.range.count;
            if (elements == 0) {
                const Mesh* mesh = resources.mesh(d.mesh.id, frame.serial);
                elements = mesh ? mesh->element_count() : 0u;
            }
            if (captured_one && elements > budget) {
                uncaptured = true;
                continue;
            }
            captured_one = true;
            (void)capture(frame, resources, i, pl, (flags & occlusion_cut) != 0, cut, user);
            budget -= std::min(budget, elements);
        }
        if (pl.broken)
            continue;
        // A cut-out whose alpha its capture could not follow stops no ray, unless a solid draw shares its placement.
        const bool occluder = (flags & (occlusion_solid | occlusion_cut)) && cls.occludes && !cls.layer &&
                              ((flags & occlusion_solid) || !pl.shape->unseen);
        const bool receiver = (flags & occlusion_receives) != 0;
        if ((occluder && !pl.occluder) || (receiver && !pl.receiver)) {
            pl.occluder = pl.occluder || occluder;
            pl.receiver = pl.receiver || receiver;
            changed_ = true;
            last_change_ = submits_;
        }
    }
    if (changed_ && !running_ && !uncaptured && (wait || submits_ - last_change_ >= quiet_submits))
        start_job(wait);
    // Each draw's word, its placement's fade risen once a submit while its pipeline is made.
    for (uint32_t i = 0; i < frame.draw_count; ++i) {
        const uint32_t p = draw_cache_[i].placement;
        if (p == none || !(draws[i].flags & occlusion_receives))
            continue;
        Placement& pl = *placements_[p];
        if (pl.region == 0)
            continue;
        if (pl.fade < 255 && pl.advanced != submits_ && (wait || ready(user, i))) {
            pl.fade = std::min(255u, pl.fade + step);
            pl.advanced = submits_;
        }
        if (pl.moving && pl.fade >= 255) {
            const std::lock_guard<std::mutex> lock(mutex_);
            free_later({pl.region, pl.span});
            pl.region = 0;
            continue;
        }
        words[i] = ((pl.region - pl.lowest - draws[i].base) & 0xFFFFFFu) | pl.fade << 24;
    }
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        free_due();
    }
    if (submits_ % evict_every == 0 && !running_)
        evict(frame, resources);
}

} // namespace sonar::render
