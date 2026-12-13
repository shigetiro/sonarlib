// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/normals.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::render {

namespace {

struct Vec3 {
    double x = 0.0, y = 0.0, z = 0.0;
};

Vec3 sub(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double length(const Vec3& a) { return std::sqrt(dot(a, a)); }

// The vertex's position, as the GPU sink draws it; false where it is not finite.
bool read_position(const uint8_t* p, uint32_t format, Vec3& out) {
    float q[3] = {0.0f, 0.0f, 0.0f};
    if (format == SL_VERTEX_FLOAT3 || format == SL_VERTEX_FLOAT4) {
        std::memcpy(q, p, 12);
    } else if (format == SL_VERTEX_FLOAT2) {
        std::memcpy(q, p, 8);
    } else {
        int16_t s[4] = {};
        std::memcpy(s, p, format == SL_VERTEX_SNORM16X4 ? 8 : 4);
        for (int c = 0; c < 3; ++c)
            q[c] = std::max(s[c] / 32767.0f, -1.0f);
    }
    if (!std::isfinite(q[0]) || !std::isfinite(q[1]) || !std::isfinite(q[2]))
        return false;
    // -0 is 0, so the two meet as one position.
    out = {q[0] + 0.0, q[1] + 0.0, q[2] + 0.0};
    return true;
}

} // namespace

bool make_normals(const Mesh& mesh, const void* vertices, const void* indices, Vector<float>& out) {
    out.reset();
    if (mesh.primitive != SL_PRIMITIVE_TRIANGLES || !vertices || mesh.vertex_count == 0 ||
        (mesh.index_format != SL_INDEX_NONE && !indices))
        return false;
    const sl_vertex_attribute* position = nullptr;
    const sl_vertex_attribute* attrs = mesh_attributes(mesh);
    for (uint32_t a = 0; attrs && a < mesh.attribute_count && !position; ++a)
        if (attrs[a].semantic == SL_VERTEX_POSITION)
            position = &attrs[a];
    if (!position)
        return false;
    const uint32_t format = static_cast<uint32_t>(position->format);
    if (format != SL_VERTEX_FLOAT2 && format != SL_VERTEX_FLOAT3 && format != SL_VERTEX_FLOAT4 &&
        format != SL_VERTEX_SNORM16X2 && format != SL_VERTEX_SNORM16X4)
        return false;
    const uint32_t n = mesh.vertex_count;
    Vector<Vec3> positions, own;
    Vector<uint8_t> finite;
    Vector<uint32_t> order;
    if (!positions.resize(n) || !own.resize(n) || !finite.resize(n, 0) || !order.resize(n) ||
        !out.resize(size_t{n} * 3)) {
        out.reset();
        return false;
    }
    const auto* bytes = static_cast<const uint8_t*>(vertices);
    for (uint32_t v = 0; v < n; ++v)
        finite[v] = read_position(bytes + size_t{v} * mesh.vertex_stride + position->offset, format, positions[v]);

    // Each vertex's own normal: its triangles' unit normals, each weighted by its angle there.
    const uint32_t elements = mesh.element_count();
    const auto index = [&](uint32_t e) -> uint32_t {
        if (mesh.index_format == SL_INDEX_U32) {
            uint32_t i;
            std::memcpy(&i, static_cast<const uint8_t*>(indices) + size_t{e} * 4, 4);
            return i;
        }
        if (mesh.index_format == SL_INDEX_U16) {
            uint16_t i;
            std::memcpy(&i, static_cast<const uint8_t*>(indices) + size_t{e} * 2, 2);
            return i;
        }
        return e;
    };
    for (uint32_t e = 0; e + 3 <= elements; e += 3) {
        const uint32_t t[3] = {index(e), index(e + 1), index(e + 2)};
        if (t[0] >= n || t[1] >= n || t[2] >= n || !finite[t[0]] || !finite[t[1]] || !finite[t[2]])
            continue;
        const Vec3 face = cross(sub(positions[t[1]], positions[t[0]]), sub(positions[t[2]], positions[t[0]]));
        const double area = length(face);
        if (!(area > 0.0) || !std::isfinite(area))
            continue;
        const Vec3 unit{face.x / area, face.y / area, face.z / area};
        for (uint32_t c = 0; c < 3; ++c) {
            const Vec3& at = positions[t[c]];
            const Vec3 a = sub(positions[t[(c + 1) % 3]], at), b = sub(positions[t[(c + 2) % 3]], at);
            const double la = length(a), lb = length(b);
            if (!(la > 0.0) || !(lb > 0.0))
                continue;
            const double angle = std::acos(std::clamp(dot(a, b) / (la * lb), -1.0, 1.0));
            Vec3& o = own[t[c]];
            o = {o.x + angle * unit.x, o.y + angle * unit.y, o.z + angle * unit.z};
        }
    }

    // The vertices in order of position, so those at one position are together, those without one last.
    for (uint32_t v = 0; v < n; ++v)
        order[v] = v;
    const auto before = [&positions, &finite](uint32_t a, uint32_t b) {
        if (finite[a] != finite[b])
            return finite[a] > finite[b];
        const Vec3 &p = positions[a], &q = positions[b];
        if (p.x != q.x)
            return p.x < q.x;
        if (p.y != q.y)
            return p.y < q.y;
        if (p.z != q.z)
            return p.z < q.z;
        return a < b;
    };
    const auto same = [&positions](uint32_t a, uint32_t b) {
        const Vec3 &p = positions[a], &q = positions[b];
        return p.x == q.x && p.y == q.y && p.z == q.z;
    };
    std::sort(order.begin(), order.end(), before);
    constexpr double within = 0.5; // cos 60 degrees
    for (uint32_t first = 0; first < n;) {
        uint32_t end = first + 1;
        while (end < n && finite[order[first]] && finite[order[end]] && same(order[first], order[end]))
            ++end;
        const bool compare = end - first > 1 && end - first <= made_normals_most_shared;
        for (uint32_t i = first; i < end; ++i) {
            const uint32_t v = order[i];
            const Vec3& mine = own[v];
            const double lm = length(mine);
            Vec3 sum = mine;
            if (compare && lm > 0.0)
                for (uint32_t j = first; j < end; ++j) {
                    const Vec3& other = own[order[j]];
                    const double lo = length(other);
                    if (j == i || !(lo > 0.0) || dot(mine, other) < within * lm * lo)
                        continue;
                    sum = {sum.x + other.x, sum.y + other.y, sum.z + other.z};
                }
            const double ls = length(sum);
            float* o = out.data() + size_t{v} * 3;
            if (ls > 0.0 && std::isfinite(ls)) {
                o[0] = static_cast<float>(sum.x / ls);
                o[1] = static_cast<float>(sum.y / ls);
                o[2] = static_cast<float>(sum.z / ls);
            } else {
                o[0] = o[1] = o[2] = 0.0f;
            }
        }
        first = end;
    }
    return true;
}

} // namespace sonar::render
