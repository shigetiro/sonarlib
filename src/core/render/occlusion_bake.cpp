// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/occlusion_bake.hpp"

#include <algorithm>
#include <cmath>

namespace sonar::render {

namespace {

constexpr uint32_t leaf_most = 4;   // a leaf's triangles at most, unless they cannot be split
constexpr uint32_t bins = 12;       // a split's candidate places along its axis
constexpr uint32_t depth_most = 60; // a node this deep is a leaf, so that a ray's stack of nodes holds 2 a level

struct Item {
    float lo[3], hi[3], center[3];
    uint32_t index;
};

struct Box {
    float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    void add(const float (&l)[3], const float (&h)[3]) {
        for (int c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], l[c]);
            hi[c] = std::max(hi[c], h[c]);
        }
    }
    float half_area() const {
        const float x = hi[0] - lo[0], y = hi[1] - lo[1], z = hi[2] - lo[2];
        return x < 0.0f ? 0.0f : x * y + y * z + z * x;
    }
};

struct Pending {
    uint32_t node, first, count, depth;
};

void cross(const float (&a)[3], const float (&b)[3], float (&out)[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

float dot(const float (&a)[3], const float (&b)[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// The bin of a center along an axis whose centers span lo to lo + 1 / scale.
uint32_t bin_of(float center, float lo, float scale) {
    const float b = (center - lo) * scale;
    return b <= 0.0f ? 0u : std::min(bins - 1, static_cast<uint32_t>(b));
}

// The radical inverse of i in base 2: the second coordinate of Hammersley's points.
float radical_inverse(uint32_t i) {
    i = (i << 16) | (i >> 16);
    i = ((i & 0x55555555u) << 1) | ((i & 0xAAAAAAAAu) >> 1);
    i = ((i & 0x33333333u) << 2) | ((i & 0xCCCCCCCCu) >> 2);
    i = ((i & 0x0F0F0F0Fu) << 4) | ((i & 0xF0F0F0F0u) >> 4);
    i = ((i & 0x00FF00FFu) << 8) | ((i & 0xFF00FF00u) >> 8);
    return static_cast<float>(i) * 2.3283064365386963e-10f;
}

// A point's turn of its rays about its normal, 0 to 1, so that neighboring points' rays differ: the plastic
// constant's sequence.
float turn_of(uint64_t point) {
    const double t = 0.5 + 0.7548776662466927 * static_cast<double>(point + 1);
    return static_cast<float>(t - std::floor(t));
}

// Ray i of rays about a normal along z, cosine-weighted: Hammersley's point i on the disc, lifted to the hemisphere.
void cosine_ray(uint32_t i, uint32_t rays, float (&out)[3]) {
    const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(rays);
    const float r = std::sqrt(u), phi = 6.28318530718f * radical_inverse(i);
    out[0] = r * std::cos(phi);
    out[1] = r * std::sin(phi);
    out[2] = std::sqrt(std::max(0.0f, 1.0f - u));
}

} // namespace

bool OcclusionScene::build(const float* triangles, uint32_t count, const OcclusionCutouts* cutouts) {
    nodes_.clear();
    triangles_.clear();
    cut_of_.clear();
    cuts_.clear();
    records_.clear();
    words_.clear();
    if (count == 0)
        return true;
    Vector<Item> items;
    Vector<Item> sorted;
    Vector<Pending> pending;
    if (!items.resize(count) || !sorted.resize(count) || !nodes_.reserve(size_t{count} * 2) ||
        !triangles_.resize(size_t{count} * 9) || !pending.reserve(depth_most * 2 + 2))
        return false;
    for (uint32_t t = 0; t < count; ++t) {
        Item& item = items[t];
        const float* v = triangles + size_t{t} * 9;
        for (int c = 0; c < 3; ++c) {
            item.lo[c] = std::min({v[c], v[3 + c], v[6 + c]});
            item.hi[c] = std::max({v[c], v[3 + c], v[6 + c]});
            item.center[c] = 0.5f * (item.lo[c] + item.hi[c]);
        }
        item.index = t;
    }
    if (!nodes_.push_back(Node{}) || !pending.push_back(Pending{0, 0, count, 0}))
        return false;
    while (!pending.empty()) {
        const Pending p = pending[pending.size() - 1];
        pending.pop_back();
        Box box, centers;
        for (uint32_t i = p.first; i < p.first + p.count; ++i) {
            box.add(items[i].lo, items[i].hi);
            centers.add(items[i].center, items[i].center);
        }
        Node& node = nodes_[p.node];
        for (int c = 0; c < 3; ++c) {
            node.lo[c] = box.lo[c];
            node.hi[c] = box.hi[c];
        }
        node.first = p.first;
        node.count = p.count;
        if (p.count <= leaf_most || p.depth >= depth_most)
            continue;
        // The split by surface area: of the bins along each axis, the place that leaves the least area times
        // triangles on its two sides.
        int axis = -1;
        uint32_t split = 0;
        float best = INFINITY;
        for (int c = 0; c < 3; ++c) {
            const float extent = centers.hi[c] - centers.lo[c];
            if (!(extent > 0.0f))
                continue;
            const float scale = static_cast<float>(bins) / extent;
            Box bin_box[bins];
            uint32_t bin_count[bins] = {};
            for (uint32_t i = p.first; i < p.first + p.count; ++i) {
                const uint32_t b = bin_of(items[i].center[c], centers.lo[c], scale);
                bin_box[b].add(items[i].lo, items[i].hi);
                ++bin_count[b];
            }
            float right_area[bins];
            uint32_t right_count[bins];
            Box right;
            uint32_t right_n = 0;
            for (uint32_t b = bins - 1; b > 0; --b) {
                right.add(bin_box[b].lo, bin_box[b].hi);
                right_n += bin_count[b];
                right_area[b] = right.half_area();
                right_count[b] = right_n;
            }
            Box left;
            uint32_t left_n = 0;
            for (uint32_t b = 1; b < bins; ++b) {
                left.add(bin_box[b - 1].lo, bin_box[b - 1].hi);
                left_n += bin_count[b - 1];
                if (left_n == 0 || right_count[b] == 0)
                    continue;
                const float cost =
                    left.half_area() * static_cast<float>(left_n) + right_area[b] * static_cast<float>(right_count[b]);
                if (cost < best) {
                    best = cost;
                    axis = c;
                    split = b;
                }
            }
        }
        uint32_t mid = p.first;
        if (axis >= 0) {
            const float scale = static_cast<float>(bins) / (centers.hi[axis] - centers.lo[axis]);
            uint32_t back = p.first + p.count;
            while (mid < back) {
                if (bin_of(items[mid].center[axis], centers.lo[axis], scale) < split)
                    ++mid;
                else
                    std::swap(items[mid], items[--back]);
            }
        }
        if (mid == p.first || mid == p.first + p.count)
            continue; // all at one center: a leaf of them all
        const uint32_t child = static_cast<uint32_t>(nodes_.size());
        if (!nodes_.push_back(Node{}) || !nodes_.push_back(Node{}))
            return false;
        Node& parent = nodes_[p.node];
        parent.first = child;
        parent.count = 0;
        if (!pending.push_back(Pending{child, p.first, mid - p.first, p.depth + 1}) ||
            !pending.push_back(Pending{child + 1, mid, p.first + p.count - mid, p.depth + 1}))
            return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const float* v = triangles + size_t{items[i].index} * 9;
        float* out = triangles_.data() + size_t{i} * 9;
        for (int c = 0; c < 3; ++c) {
            out[c] = v[c];
            out[3 + c] = v[3 + c] - v[c];
            out[6 + c] = v[6 + c] - v[c];
        }
    }
    // The cut-outs' triangles, in the leaves' order.
    if (!cutouts || !cutouts->record_count || !cutouts->triangle_cutouts || !cutouts->triangle_attributes)
        return true;
    if (!records_.assign(cutouts->records, cutouts->record_count) ||
        (cutouts->word_count && !words_.assign(cutouts->words, cutouts->word_count)) || !cut_of_.resize(count))
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t t = items[i].index, record = cutouts->triangle_cutouts[t];
        cut_of_[i] = occlusion_uncut;
        if (record >= cutouts->record_count)
            continue;
        Cut c{};
        c.record = record;
        std::copy(cutouts->triangle_attributes + size_t{t} * 9, cutouts->triangle_attributes + size_t{t} * 9 + 9,
                  c.attributes);
        cut_of_[i] = static_cast<uint32_t>(cuts_.size());
        if (!cuts_.push_back(c))
            return false;
    }
    return true;
}

bool OcclusionScene::passes(uint32_t triangle, float w1, float w2) const {
    const uint32_t at = cut_of_[triangle];
    if (at == occlusion_uncut)
        return true;
    // The vertices' coordinates and alpha weighed by the hit's barycentrics, in the GPU's order.
    const Cut& c = cuts_[at];
    const float w0 = 1.0f - w1 - w2;
    const float* a = c.attributes;
    float s = 0.0f, t = 0.0f, alpha = 0.0f;
    const float w[3] = {w0, w1, w2};
    for (int k = 0; k < 3; ++k) {
        s += w[k] * a[k * 3];
        t += w[k] * a[k * 3 + 1];
        alpha += w[k] * a[k * 3 + 2];
    }
    return cutout_hit_passes(records_[c.record], words_.data(), words_.size(), s, t, alpha);
}

float OcclusionScene::nearest(const float (&o)[3], const float (&d)[3], float tmax) const {
    if (nodes_.empty())
        return tmax;
    float inverse[3];
    for (int c = 0; c < 3; ++c)
        inverse[c] = d[c] != 0.0f ? 1.0f / d[c] : (std::signbit(d[c]) ? -INFINITY : INFINITY);
    uint32_t stack[depth_most * 2 + 2];
    uint32_t top = 0;
    stack[top++] = 0;
    while (top) {
        const Node& node = nodes_[stack[--top]];
        float near = 0.0f, far = tmax;
        for (int c = 0; c < 3; ++c) {
            float a = (node.lo[c] - o[c]) * inverse[c], b = (node.hi[c] - o[c]) * inverse[c];
            if (a > b)
                std::swap(a, b);
            near = a > near ? a : near; // NaN (0 times infinity) keeps the bound it had
            far = b < far ? b : far;
        }
        if (near > far)
            continue;
        if (node.count == 0) {
            stack[top++] = node.first;
            stack[top++] = node.first + 1;
            continue;
        }
        for (uint32_t t = node.first; t < node.first + node.count; ++t) {
            const float* v = triangles_.data() + size_t{t} * 9;
            const float e1[3] = {v[3], v[4], v[5]}, e2[3] = {v[6], v[7], v[8]};
            float p[3];
            cross(d, e2, p);
            const float det = dot(e1, p);
            if (std::fabs(det) < 1e-12f)
                continue;
            const float inv = 1.0f / det;
            const float s[3] = {o[0] - v[0], o[1] - v[1], o[2] - v[2]};
            const float u = dot(s, p) * inv;
            if (u < 0.0f || u > 1.0f)
                continue;
            float q[3];
            cross(s, e1, q);
            const float w = dot(d, q) * inv;
            if (w < 0.0f || u + w > 1.0f)
                continue;
            const float hit = dot(e2, q) * inv;
            if (hit > 0.0f && hit < tmax && (cut_of_.empty() || passes(t, u, w)))
                tmax = hit;
        }
    }
    return tmax;
}

bool bake_occlusion(const OcclusionScene& scene, const float* positions, uint32_t vertex_count,
                    const uint32_t* triangles, const uint8_t* sides, uint32_t triangle_count, const OcclusionBake& how,
                    float* out, OcclusionStats* stats) {
    Vector<double> sum, weight;
    if (!sum.resize(vertex_count, 0.0) || !weight.resize(vertex_count, 0.0))
        return false;
    // The rays about a normal along z.
    const uint32_t rays = std::max(how.rays, 1u);
    Vector<float> local;
    if (!local.resize(size_t{rays} * 3))
        return false;
    for (uint32_t i = 0; i < rays; ++i) {
        float l[3];
        cosine_ray(i, rays, l);
        std::copy_n(l, 3, local.data() + size_t{i} * 3);
    }
    // Each point's triangle, weights and occlusion, for the measures once the vertices are known.
    struct Point {
        uint32_t triangle;
        float b1, b2, occlusion, area;
    };
    Vector<Point> points;
    const float spacing = std::max(how.spacing, 1e-3f);
    const float radius = std::max(how.radius, 1e-3f);
    uint64_t point_serial = 0;
    for (uint32_t t = 0; t < triangle_count; ++t) {
        const uint32_t* index = triangles + size_t{t} * 3;
        if (index[0] >= vertex_count || index[1] >= vertex_count || index[2] >= vertex_count)
            continue;
        const float* a = positions + size_t{index[0]} * 3;
        const float* b = positions + size_t{index[1]} * 3;
        const float* c = positions + size_t{index[2]} * 3;
        const float e1[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, e2[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        float n[3];
        cross(e1, e2, n);
        const float twice = std::sqrt(dot(n, n));
        const float e1_length = std::sqrt(dot(e1, e1));
        if (!(twice > 1e-12f) || !(e1_length > 0.0f))
            continue;
        for (float& v : n)
            v /= twice;
        const float tangent[3] = {e1[0] / e1_length, e1[1] / e1_length, e1[2] / e1_length};
        float bitangent[3];
        cross(n, tangent, bitangent);
        const float area = 0.5f * twice;
        const uint32_t count = static_cast<uint32_t>(
            std::clamp(std::ceil(area / (spacing * spacing)), 1.0f, static_cast<float>(std::max(how.most_points, 1u))));
        const uint8_t side = sides ? sides[t] : uint8_t{occlusion_front};
        for (uint32_t k = 0; k < count; ++k, ++point_serial) {
            // The point: the plastic constant's pairs folded into the triangle.
            double u = 0.5 + 0.7548776662466927 * (k + 1), v = 0.5 + 0.5698402909980532 * (k + 1);
            u -= std::floor(u);
            v -= std::floor(v);
            if (u + v > 1.0) {
                u = 1.0 - u;
                v = 1.0 - v;
            }
            const float b1 = static_cast<float>(u), b2 = static_cast<float>(v), b0 = 1.0f - b1 - b2;
            const float turn = 6.28318530718f * turn_of(point_serial);
            const float cs = std::cos(turn), sn = std::sin(turn);
            float occlusion = INFINITY;
            for (uint8_t s = occlusion_front; s <= occlusion_back; s = static_cast<uint8_t>(s << 1)) {
                if (!(side & s))
                    continue;
                const float facing = s == occlusion_front ? 1.0f : -1.0f;
                float o[3];
                for (int i = 0; i < 3; ++i)
                    o[i] = a[i] + b1 * e1[i] + b2 * e2[i] + facing * how.lift * n[i];
                float occluded = 0.0f;
                for (uint32_t r = 0; r < rays; ++r) {
                    const float* l = local.data() + size_t{r} * 3;
                    const float x = l[0] * cs - l[1] * sn, y = l[0] * sn + l[1] * cs, z = l[2] * facing;
                    const float d[3] = {x * tangent[0] + y * bitangent[0] + z * n[0],
                                        x * tangent[1] + y * bitangent[1] + z * n[1],
                                        x * tangent[2] + y * bitangent[2] + z * n[2]};
                    const float hit = scene.nearest(o, d, radius);
                    if (hit < radius)
                        occluded += 1.0f - hit / radius;
                }
                occlusion = std::min(occlusion, occluded / static_cast<float>(rays));
                if (stats)
                    stats->rays += rays;
            }
            if (occlusion == INFINITY)
                continue;
            const double w = static_cast<double>(area) / count;
            sum[index[0]] += w * b0 * occlusion;
            sum[index[1]] += w * b1 * occlusion;
            sum[index[2]] += w * b2 * occlusion;
            weight[index[0]] += w * b0;
            weight[index[1]] += w * b1;
            weight[index[2]] += w * b2;
            if (stats && !points.push_back(Point{t, b1, b2, occlusion, static_cast<float>(w)}))
                return false;
        }
    }
    for (uint32_t v = 0; v < vertex_count; ++v)
        out[v] = weight[v] > 0.0 ? static_cast<float>(1.0 - sum[v] / weight[v]) : 1.0f;
    if (stats) {
        stats->points += points.size();
        for (const Point& p : points) {
            const uint32_t* index = triangles + size_t{p.triangle} * 3;
            const float fit = (1.0f - p.b1 - p.b2) * (1.0f - out[index[0]]) + p.b1 * (1.0f - out[index[1]]) +
                              p.b2 * (1.0f - out[index[2]]);
            stats->area += p.area;
            stats->sum += static_cast<double>(p.area) * p.occlusion;
            stats->sum_squares += static_cast<double>(p.area) * p.occlusion * p.occlusion;
            stats->residual += static_cast<double>(p.area) * (p.occlusion - fit) * (p.occlusion - fit);
            if (p.occlusion > 0.1f)
                stats->occluded_area += p.area;
        }
    }
    return true;
}

float openness_above(const OcclusionScene& scene, const float (&o)[3], uint32_t rays, float radius) {
    rays = std::max(rays, 1u);
    radius = std::max(radius, 1e-3f);
    float occluded = 0.0f;
    for (uint32_t i = 0; i < rays; ++i) {
        float l[3];
        cosine_ray(i, rays, l);
        const float d[3] = {l[0], l[2], l[1]};
        const float hit = scene.nearest(o, d, radius);
        if (hit < radius)
            occluded += 1.0f - hit / radius;
    }
    return 1.0f - occluded / static_cast<float>(rays);
}

} // namespace sonar::render
