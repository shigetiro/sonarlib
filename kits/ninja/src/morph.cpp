// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk model's shapes as morph targets (sl_ninja_morph_create). Each key moves the base's writes that its node
// writes alike, of the nodes the desc names: the key's record less the base's, position and normal. Each part of a
// vertex of the base's core meshes (compile.cpp, classify) then moves by its writes' moves, as the compile made it: a
// node's writes summed as one part by their weighted mean move, a part of one write by its move, and a part of the
// view joint not at all. A slot never written stays, and so does a vertex the CPU sums: its section sums the moved
// writes each draw (draw.cpp). The core meshes are the base's, laid out as the compile lays them out
// (make_chunk_core), with a morph target per key, which core draws at the draw's weights.
#include "morph.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/render.h>

#include <cmath>
#include <cstring>

namespace {

using sonar::Vector;
using sonar::ninja::Kind;
using sonar::ninja::none;
using sonar::ninja::Section;
using sonar::ninja::Term;
using sonar::ninja::Vertex;

// A model's writes grouped by node, each node's in order: node n's are order[first[n]] to order[first[n + 1] - 1];
// and each write's slot. make starts over each call.
struct Writes {
    Vector<uint32_t> first;
    Vector<uint32_t> order;
    Vector<uint32_t> slot;

    bool make(const sl_ninja_model& m) {
        const auto nodes = static_cast<uint32_t>(m.nodes.size());
        const auto terms = static_cast<uint32_t>(m.terms.size());
        first.clear();
        slot.clear();
        if (!first.resize(nodes + 1u, 0u) || !order.resize(terms) || !slot.resize(terms, none))
            return false;
        for (const Term& t : m.terms)
            if (t.node < nodes)
                ++first[t.node + 1u];
        for (uint32_t n = 0; n < nodes; ++n)
            first[n + 1u] += first[n];
        Vector<uint32_t> at;
        if (!at.assign(first.data(), nodes))
            return false;
        for (uint32_t t = 0; t < terms; ++t)
            if (m.terms[t].node < nodes)
                order[at[m.terms[t].node]++] = t;
        for (const sonar::ninja::Value& v : m.values) // each write makes a value whose last term it is
            if (v.last < terms)
                slot[v.last] = v.slot;
        return true;
    }
    uint32_t count(uint32_t node) const { return first[node + 1u] - first[node]; }
};

bool alike(const sl_ninja_model& a, const Writes& wa, uint32_t i, const sl_ninja_model& b, const Writes& wb,
           uint32_t j) {
    const Term& x = a.terms[i];
    const Term& y = b.terms[j];
    return x.kind == y.kind && x.add == y.add && x.layout == y.layout && wa.slot[i] == wb.slot[j];
}

// A part's move as a sum of its writes' moves, shares[first] to shares[first + count - 1]: each a write's move times
// its coefficient.
struct Recipe {
    uint32_t joint = 0;
    uint32_t first = 0, count = 0;
};
struct Share {
    uint32_t term = 0;
    float coefficient = 0.0f;
};

// The parts of a vertex as the compile makes them (compile.cpp, classify and add_writes), as recipes of their writes'
// moves into parts, their shares into shares: each node's writes, the oldest node first, one part where they are at
// one point and normal, or where their weights share a sign at their weighted mean, which moves by their weighted mean
// move; else a part each; a part of weight 0 left out; then the view joint's, which do not move. inexact is set where
// a key's moves of the writes cannot be the parts': a node's writes of weights that add up to 0, whose part is left
// out, or several writes in one part whose normals a key turns (turns) and which are made unit length each
// (normalize). False when out of memory.
bool vertex_parts(const sl_ninja_model& m, const Vertex& v, bool normal, bool normalize, const uint8_t* moved,
                  const uint8_t* turns, Vector<uint32_t>& chain, Vector<Recipe>& parts, Vector<Share>& shares,
                  bool& inexact) {
    parts.clear();
    shares.clear();
    inexact = false;
    Recipe view;
    view.joint = static_cast<uint32_t>(m.nodes.size()); // the compile's view joint, after the nodes'
    if (v.value == 0 || v.value >= m.values.size())
        return parts.push_back(view);
    chain.clear();
    for (uint32_t i = m.values[v.value].last; i != none && i < m.terms.size(); i = m.terms[i].prev)
        if (!chain.push_back(i))
            return false;
    const auto n = static_cast<uint32_t>(chain.size());
    if (n == 0)
        return parts.push_back(view);
    static const float none_normal[3] = {};
    const auto node_normal = [&](const Term& t) { return t.kind == Kind::colour ? none_normal : t.normal; };
    float total = 0.0f;
    for (uint32_t i = n; i-- > 0;) {
        const Term& at = m.terms[chain[i]];
        total += at.weight;
        bool seen = false;
        for (uint32_t k = i + 1; k < n && !seen; ++k)
            seen = m.terms[chain[k]].node == at.node;
        if (seen)
            continue;
        // add_writes(i): the node's writes, at and after i.
        bool same = true, one_sign = true, turned = false;
        uint32_t writes = 0;
        float sum = 0.0f;
        double p[3] = {}, q[3] = {};
        for (uint32_t k = i + 1; k-- > 0;) {
            const Term& t = m.terms[chain[k]];
            if (t.node != at.node)
                continue;
            ++writes;
            sum += t.weight;
            same = same && std::memcmp(t.position, at.position, sizeof t.position) == 0 &&
                   (!normal || std::memcmp(node_normal(t), node_normal(at), sizeof t.normal) == 0);
            one_sign = one_sign && t.weight != 0.0f && (t.weight > 0.0f) == (at.weight > 0.0f);
            turned = turned || (normal && turns[chain[k]]);
            for (int c = 0; c < 3; ++c) {
                p[c] += static_cast<double>(t.weight) * t.position[c];
                q[c] += static_cast<double>(t.weight) * node_normal(t)[c];
            }
        }
        bool one = same;
        if (!one && one_sign) {
            one = true;
            for (int c = 0; c < 3; ++c)
                one = one && std::isfinite(static_cast<float>(p[c] / sum)) &&
                      std::isfinite(static_cast<float>(q[c] / sum));
        }
        if (one) {
            if (sum == 0.0f) { // left out, though a key may move its writes' sum off 0
                for (uint32_t k = i + 1; k-- > 0;) {
                    const Term& t = m.terms[chain[k]];
                    inexact = inexact || (t.node == at.node && t.weight != 0.0f && moved[chain[k]]);
                }
                continue;
            }
            inexact = inexact || (writes > 1 && normalize && turned);
            Recipe part;
            part.joint = at.node;
            part.first = static_cast<uint32_t>(shares.size());
            for (uint32_t k = i + 1; k-- > 0;) {
                const Term& t = m.terms[chain[k]];
                if (t.node != at.node)
                    continue;
                if (!shares.push_back(Share{chain[k], writes == 1 ? 1.0f : t.weight / sum}))
                    return false;
            }
            part.count = static_cast<uint32_t>(shares.size()) - part.first;
            if (!parts.push_back(part))
                return false;
            continue;
        }
        for (uint32_t k = i + 1; k-- > 0;) {
            const Term& t = m.terms[chain[k]];
            if (t.node != at.node || t.weight == 0.0f)
                continue;
            Recipe part;
            part.joint = at.node;
            part.first = static_cast<uint32_t>(shares.size());
            part.count = 1;
            if (!shares.push_back(Share{chain[k], 1.0f}) || !parts.push_back(part))
                return false;
        }
    }
    if (normal && m.terms[chain[n - 1]].kind == Kind::colour) {
        if (!parts.push_back(view)) // up, of weight 1
            return false;
        if (-total != 0.0f && !parts.push_back(view))
            return false;
    } else if (1.0f - total != 0.0f && !parts.push_back(view)) {
        return false;
    }
    return true;
}

} // namespace

namespace sonar::ninja {

sl_result make_morph_core(sl_ninja_morph& morph, Vector<float>& deltas, Vector<uint8_t>& moved,
                          const Vector<uint8_t>& turns) {
    const sl_ninja_model* base = morph.base;
    const auto terms = static_cast<uint32_t>(base->terms.size());
    sl_ninja_morph_counts& counts = morph.counts;
    // Each part of the base's moves by each key, from its writes' moves, and each GPU vertex counted where a key
    // moves it.
    const bool normalize = (morph.flags & SL_NINJA_MORPH_NORMALIZE) != 0;
    const size_t part_count = base->parts.size();
    Vector<float> positions, normals;
    Vector<uint32_t> chain;
    Vector<Recipe> recipes;
    Vector<Share> shares;
    if (!positions.resize(static_cast<size_t>(morph.key_count) * part_count * 3, 0.0f) ||
        !normals.resize(static_cast<size_t>(morph.key_count) * part_count * 3, 0.0f))
        return SL_ERROR_OUT_OF_MEMORY;
    bool any_cpu = false;
    for (const Section& s : base->sections) {
        if (s.bits & strip_cpu) {
            any_cpu = true;
            counts.cpu_vertices += s.vertex_count;
            continue;
        }
        const bool with_normals = needs_normal(s.path, s.bits);
        for (uint32_t i = 0; i < s.vertex_count; ++i) {
            const Vertex& v = base->vertices[s.first_vertex + i];
            bool inexact = false;
            if (!vertex_parts(*base, v, with_normals, normalize, moved.data(), turns.data(), chain, recipes, shares,
                              inexact))
                return SL_ERROR_OUT_OF_MEMORY;
            // Parts that are not the vertex's, which a store of another kit could hold, do not move.
            bool paired = recipes.size() == v.part_count;
            for (uint32_t r = 0; paired && r < v.part_count; ++r)
                paired = recipes[r].joint == base->parts[v.first_part + r].joint;
            bool any = false;
            for (uint32_t r = 0; paired && r < v.part_count; ++r) {
                const Recipe& recipe = recipes[r];
                for (uint32_t k = 0; k < morph.key_count; ++k) {
                    const float* d = deltas.data() + static_cast<size_t>(k) * terms * 6;
                    const size_t at = (static_cast<size_t>(k) * part_count + v.first_part + r) * 3;
                    float* p = positions.data() + at;
                    float* q = normals.data() + at;
                    for (uint32_t x = 0; x < recipe.count; ++x) {
                        const Share& share = shares[recipe.first + x];
                        const float* move = d + static_cast<size_t>(share.term) * 6;
                        for (int c = 0; c < 3; ++c) {
                            p[c] += share.coefficient * move[c];
                            q[c] += with_normals ? share.coefficient * move[3 + c] : 0.0f;
                        }
                    }
                    for (int c = 0; c < 3; ++c) {
                        if (!std::isfinite(p[c]) || !std::isfinite(q[c]))
                            p[c] = q[c] = 0.0f;
                        any = any || p[c] != 0.0f || q[c] != 0.0f;
                    }
                }
            }
            if (!paired)
                for (uint32_t r = 0; r < recipes.size() && !inexact; ++r)
                    for (uint32_t x = 0; x < recipes[r].count && !inexact; ++x)
                        inexact = moved[shares[recipes[r].first + x].term] != 0;
            counts.vertices += any ? 1u : 0u;
            counts.spread_vertices += inexact ? 1u : 0u;
        }
    }
    Vector<uint32_t>{}.swap(chain);
    Vector<Recipe>{}.swap(recipes);
    Vector<Share>{}.swap(shares);
    if (any_cpu) {
        morph.term_deltas.swap(deltas);
        morph.moved.swap(moved);
    } else {
        Vector<float>{}.swap(deltas);
        Vector<uint8_t>{}.swap(moved);
    }

    if (!base->sections.empty()) {
        MeshMorph targets;
        targets.positions = positions.data();
        targets.normals = normals.data();
        targets.targets = morph.key_count;
        targets.flags = normalize ? SL_MESH_MORPH_NORMALIZE : 0u;
        if (!make_chunk_core(*base, &targets, morph.meshes, morph.mesh_count, morph.model, nullptr))
            return SL_ERROR_OUT_OF_MEMORY;
        if (morph.model.id == 0)
            return sl_render_is_initialized() ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_NOT_INITIALIZED;
    }
    return SL_OK;
}

} // namespace sonar::ninja

sl_ninja_morph::~sl_ninja_morph() {
    sl_model_release(model);
    for (uint32_t i = 0; i < mesh_count; ++i)
        sl_mesh_release(meshes[i]);
}

sl_result sl_ninja_morph_create(const sl_ninja_morph_desc* desc, sl_ninja_morph** out) {
    using namespace sonar::ninja;
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    sl_ninja_morph_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_ninja_morph_desc, desc, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_model* base = desc->base;
    if (!base || base->ginja || !desc->keys || desc->key_count == 0 || desc->key_count > SL_MESH_MAX_MORPH_TARGETS ||
        (desc->flags & ~SL_NINJA_MORPH_NORMALIZE) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t k = 0; k < desc->key_count; ++k) {
        const sl_ninja_model* key = desc->keys[k];
        if (!key || key->ginja)
            return SL_ERROR_INVALID_ARGUMENT;
    }
    if (!sl_render_is_initialized() || (!base->sections.empty() && base->model.id == 0))
        return SL_ERROR_NOT_INITIALIZED;

    auto* morph = sonar::mem_new<sl_ninja_morph>();
    if (!morph)
        return SL_ERROR_OUT_OF_MEMORY;
    const auto fail = [&](sl_result r) {
        sonar::mem_delete(morph);
        return r;
    };
    morph->base = base;
    morph->key_count = desc->key_count;
    morph->flags = desc->flags;
    sl_ninja_morph_counts& counts = morph->counts;
    counts.struct_size = sizeof counts;
    counts.keys = desc->key_count;

    // Each key's moves of the base's writes.
    const auto terms = static_cast<uint32_t>(base->terms.size());
    const auto nodes = static_cast<uint32_t>(base->nodes.size());
    Vector<float> deltas;
    Vector<uint8_t> moved, turns; // per write: 1 where a key moves it, and where a key turns its normal
    {
        Writes from, to;
        if (!deltas.resize(static_cast<size_t>(desc->key_count) * terms * 6, 0.0f) ||
            !moved.resize(terms, uint8_t{0}) || !turns.resize(terms, uint8_t{0}) || !from.make(*base))
            return fail(SL_ERROR_OUT_OF_MEMORY);
        for (uint32_t k = 0; k < desc->key_count; ++k) {
            const sl_ninja_model& key = *desc->keys[k];
            if (!to.make(key))
                return fail(SL_ERROR_OUT_OF_MEMORY);
            float* d = deltas.data() + static_cast<size_t>(k) * terms * 6;
            // Node n pairs with the key's node n, in the walk's order, as a blend pairs a table of the trees' nodes; a
            // node one tree has past the other's last pairs with none, and so matches only if it writes nothing.
            const auto key_nodes = static_cast<uint32_t>(key.nodes.size());
            for (uint32_t n = nodes; n < key_nodes; ++n)
                if (to.count(n) != 0)
                    ++counts.unmatched_nodes;
            for (uint32_t n = 0; n < nodes; ++n) {
                if (desc->moved_nodes && (desc->moved_nodes[n / 32] >> (n % 32) & 1u) == 0)
                    continue;
                const uint32_t count = from.count(n);
                bool match = count == (n < key_nodes ? to.count(n) : 0u);
                for (uint32_t i = 0; match && i < count; ++i)
                    match = alike(*base, from, from.order[from.first[n] + i], key, to, to.order[to.first[n] + i]);
                if (!match) {
                    ++counts.unmatched_nodes;
                    continue;
                }
                for (uint32_t i = 0; i < count; ++i) {
                    const uint32_t t = from.order[from.first[n] + i];
                    const Term& a = base->terms[t];
                    const Term& b = key.terms[to.order[to.first[n] + i]];
                    if (a.kind == Kind::weighted && std::memcmp(&a.weight, &b.weight, sizeof a.weight) != 0)
                        ++counts.weight_changes;
                    float* move = d + static_cast<size_t>(t) * 6;
                    for (int c = 0; c < 3; ++c) {
                        move[c] = b.position[c] - a.position[c];
                        move[3 + c] = a.kind == Kind::colour ? 0.0f : b.normal[c] - a.normal[c];
                    }
                    bool any = false;
                    for (int c = 0; c < 6; ++c) {
                        if (!std::isfinite(move[c]))
                            move[c] = 0.0f;
                        any = any || move[c] != 0.0f;
                    }
                    moved[t] = moved[t] || any;
                    turns[t] = turns[t] || move[3] != 0.0f || move[4] != 0.0f || move[5] != 0.0f;
                }
            }
        }
    }

    const sl_result r = make_morph_core(*morph, deltas, moved, turns);
    if (r != SL_OK)
        return fail(r);
    *out = morph;
    return SL_OK;
}

void sl_ninja_morph_destroy(sl_ninja_morph* morph) {
    if (morph)
        sonar::mem_delete(morph);
}

sl_result sl_ninja_morph_get_counts(const sl_ninja_morph* morph, sl_ninja_morph_counts* out) {
    if (!morph || !out || !SL_SIZED_CHECK(sl_ninja_morph_counts, out))
        return SL_ERROR_INVALID_ARGUMENT;
    SL_SIZED_WRITE(sl_ninja_morph_counts, out, morph->counts);
    return SL_OK;
}
