// SPDX-License-Identifier: GPL-3.0-or-later
// sl_schema_walk (sonar/import_walk.h): finds a region's objects through the visitors sl-schema writes, checks that
// they account for its slots and bytes, and lays them out again at the host's sizes.
//
// The walk keeps a queue of requests, each a target at a console offset with its count worked out. A request makes a
// run: elements of one type from one offset. A structure's element is converted and visited once for each offset,
// and each of its pointers, once checked, makes a further request. An extent's count is unknown, so its run grows one
// element a round, every extent in turn, each up to the next run the walk knows. When a run found later starts inside
// the elements an extent already took, the walk records how many elements the extent may take and starts again.
// Scalar extents lead to nothing, so they are counted last.
//
// sl_schema_walk_gaps is the same walk with another coverage check: the bytes no object covers that are not padding
// become gaps, which the copy holds at their console size between the same objects, filled with one byte.
#include <sonar/alloc.h>
#include <sonar/base/hash.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/endian.h>
#include <sonar/import_walk.h>

#include <algorithm>
#include <cstring>

namespace {

using sonar::HashMap;
using sonar::Vector;

constexpr uint64_t none = ~uint64_t{0};
// A request's count while it is an extent.
constexpr uint64_t extent = ~uint64_t{0};
// How often an extent found too long may start the walk again before it fails with SL_SCHEMA_WALK_BAD_EXTENT.
constexpr int max_restarts = 256;

const uint8_t scalar_sizes[] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
const char* const scalar_names[] = {"u8", "s8", "u16", "s16", "u32", "s32", "u64", "s64", "f32", "f64"};

// An object's type as the walk tells objects apart: runs of one key over the same elements are one object.
struct Key {
    uint64_t kind;  // an sl_schema_target_kind
    uint64_t which; // a structure's type, a scalar's type and order, a ptr's order; 0 for a string
    bool operator==(const Key&) const = default;
};

// What the walk needs of a target's elements.
struct Shape {
    Key key;
    uint64_t size;  // console bytes of one element
    uint64_t align; // the console alignment of one
    size_t host_size;
    size_t host_align;
    const char* name;
};

Shape shape_of(const sl_schema_target* t) {
    switch (t->kind) {
    case SL_SCHEMA_TARGET_STRUCT: {
        const sl_schema_type* type = t->type;
        return {{0, static_cast<uint64_t>(reinterpret_cast<uintptr_t>(type))},
                type->console_size,
                type->console_align ? type->console_align : 1u,
                type->host_size,
                type->host_align,
                type->name ? type->name : "structure"};
    }
    case SL_SCHEMA_TARGET_SCALAR: {
        const uint8_t size = scalar_sizes[t->scalar];
        return {{1, static_cast<uint64_t>(t->scalar) << 1 | static_cast<uint64_t>(t->order)},
                size,
                size,
                size,
                size,
                scalar_names[t->scalar]};
    }
    case SL_SCHEMA_TARGET_STRING: return {{2, 0}, 1, 1, 1, 1, "string"};
    default: return {{3, static_cast<uint64_t>(t->order)}, 4, 4, sizeof(void*), alignof(void*), "ptr"};
    }
}

bool power_of_two(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

// A console offset or count as a host index: the region is in memory, so each fits.
size_t to_index(uint64_t v) { return static_cast<size_t>(v); }

// Whether a host size fits in size_t.
bool fits(uint64_t v) {
    if constexpr (sizeof(size_t) < sizeof(uint64_t))
        return v <= SIZE_MAX;
    return true;
}

// Whether 4-byte pointers reach every byte of a region of `size` bytes: 2^32 at most.
bool addressable(uint64_t size) { return size <= uint64_t{1} << 32; }

uint64_t round_up(uint64_t v, uint64_t align) { return align <= 1 ? v : (v + align - 1) / align * align; }

// One level of a target, as sl_schema_walk can follow it.
bool valid_level(const sl_schema_target* t) {
    const int kind = static_cast<int>(t->kind);
    const int count = static_cast<int>(t->count.kind);
    const int order = static_cast<int>(t->order);
    if (kind < 0 || kind > SL_SCHEMA_TARGET_PTR || count < 0 || count > SL_SCHEMA_COUNT_CALL || order < 0 ||
        order > SL_SCHEMA_ORDER_LITTLE)
        return false;
    uint64_t size = 0;
    switch (t->kind) {
    case SL_SCHEMA_TARGET_STRUCT: {
        const sl_schema_type* type = t->type;
        if (!type || !type->from_console || type->console_size == 0 || type->console_size > UINT32_MAX ||
            type->host_size == 0 || !power_of_two(type->host_align))
            return false;
        size = type->console_size;
        break;
    }
    case SL_SCHEMA_TARGET_SCALAR: {
        const int scalar = static_cast<int>(t->scalar);
        if (scalar < 0 || scalar > SL_SCHEMA_SCALAR_F64)
            return false;
        size = scalar_sizes[scalar];
        break;
    }
    case SL_SCHEMA_TARGET_STRING: return true; // its count is its NUL
    case SL_SCHEMA_TARGET_PTR:
        if (!t->next)
            return false;
        size = 4;
        break;
    }
    if (t->count.kind == SL_SCHEMA_COUNT_UNTIL) {
        const sl_schema_until& u = t->count.until;
        const unsigned bits = u.size * 8u;
        if ((u.size != 1 && u.size != 2 && u.size != 4 && u.size != 8) || u.order > SL_SCHEMA_ORDER_LITTLE ||
            u.offset > size || u.size > size - u.offset || u.width > bits || u.shift > bits - u.width ||
            (u.width == 0 && u.shift != 0) || (u.is_pointer && (u.size != 4 || u.width != 0 || u.value != 0)))
            return false;
    }
    return t->count.kind != SL_SCHEMA_COUNT_CALL || t->count.call;
}

// A target from its first level: each level valid, a ptr's further level each time, SL_SCHEMA_MAX_LEVELS at most.
bool valid_target(const sl_schema_target* t) {
    for (int level = 0; level < SL_SCHEMA_MAX_LEVELS; ++level) {
        if (!valid_level(t))
            return false;
        if (t->kind != SL_SCHEMA_TARGET_PTR)
            return true;
        t = t->next;
    }
    return false;
}

uint64_t load(const uint8_t* p, unsigned size, bool little) {
    switch (size) {
    case 1: return p[0];
    case 2: return little ? sl_load_le16(p) : sl_load_be16(p);
    case 4: return little ? sl_load_le32(p) : sl_load_be32(p);
    default: return little ? sl_load_le64(p) : sl_load_be64(p);
    }
}

uint64_t sign_extend(uint64_t v, unsigned bits) {
    if (bits == 0 || bits >= 64)
        return v;
    const uint64_t top = uint64_t{1} << (bits - 1);
    v &= (top << 1) - 1;
    return (v ^ top) - top;
}

// A request: a target level at an offset, its count worked out (or `extent`), and the counts a visitor gave the
// levels after it. Every member a uint64_t, so the bytes are the key.
struct Request {
    uint64_t target; // the level's sl_schema_target, as an address
    uint64_t offset;
    uint64_t count;
    uint64_t level;
    uint64_t by; // 1 when the counts came from a visitor, so a `by` count is known
    uint64_t counts[SL_SCHEMA_MAX_LEVELS];
    bool operator==(const Request&) const = default;
};

const sl_schema_target* target_of(const Request& r) {
    return reinterpret_cast<const sl_schema_target*>(static_cast<uintptr_t>(r.target));
}

// Elements of one type from one offset.
struct Run {
    Shape shape;
    Request request;
    uint64_t start;
    uint64_t count;
    uint64_t cut;     // an extent's most elements; `none` when the walk has not cut it
    uint64_t next_at; // the next marked run at the same start, or `none`
    bool is_extent;
    bool done; // an extent that takes no more elements
};

// A visited structure's element, by its type and offset.
struct Element {
    uint64_t kind, which, offset;
    bool operator==(const Element&) const = default;
};

// An extent by its target and start, for the most elements it may take.
struct ExtentKey {
    uint64_t target, offset;
    bool operator==(const ExtentKey&) const = default;
};

// A pointer the copy holds: the slot that lists it, where it lies, and what it points to.
struct Patch {
    uint64_t slot;      // its console offset
    Key holder;         // the type of the element holding it
    uint64_t element;   // that element's console offset
    size_t host_offset; // its offset in that element's host bytes
    Key target;
    uint64_t value; // its console value: the target's offset
};

// A ptr field as a visitor reported it.
struct Report {
    const char* name;
    uint64_t console_offset;
    size_t host_offset;
    sl_schema_policy policy;
    sl_schema_order order;
    const sl_schema_target* target;
    uint64_t counts[SL_SCHEMA_MAX_LEVELS];
};

// One object of the copy: runs of one type merged.
struct Object {
    Shape shape;
    uint64_t start, end;
    uint64_t extent_start; // the start of the extent that ends it, or `none`
    size_t host;
};

// A run of console bytes the root does not reach, which sl_schema_walk_gaps keeps in the copy.
struct Gap {
    uint64_t start, end;
    size_t host;
};

class Walk {
  public:
    // `fill` is sl_schema_walk_gaps's byte, or NULL for sl_schema_walk, which keeps no gap.
    Walk(const sl_schema_walk_desc& desc, sl_schema_walk_out& out, const uint8_t* fill)
        : desc_(desc), out_(out), keep_gaps_(fill != nullptr), fill_(fill ? *fill : uint8_t{0}) {}
    Walk(const Walk&) = delete;
    Walk& operator=(const Walk&) = delete;
    ~Walk() {
        sl_mem_free(host_, host_bytes_, host_align_);
        sl_mem_free(slots_, slot_bytes_, alignof(size_t));
        sl_mem_free(object_list_, object_bytes_, alignof(sl_schema_walk_object));
        sl_mem_free(gap_list_, gap_bytes_, alignof(sl_schema_walk_gap));
    }

    sl_schema_walk_result run();
    // After a run that succeeded: the gaps, which the caller then owns, NULL when there are none.
    sl_schema_walk_gap* take_gaps(size_t* count) {
        sl_schema_walk_gap* list = gap_list_;
        *count = gaps_.size();
        gap_list_ = nullptr;
        return list;
    }

  private:
    // Records a failure and returns false.
    bool fail(sl_schema_walk_result result, uint64_t offset, const char* type, const char* field) {
        result_ = result;
        out_.error_offset = offset;
        out_.error_type = type;
        out_.error_field = field;
        return false;
    }
    bool out_of_memory() { return fail(SL_SCHEMA_WALK_OUT_OF_MEMORY, 0, nullptr, nullptr); }

    // A failure that only refuses a tentative extent element: -1 when it fails the walk, 0 when it refuses the
    // element.
    int refuse(bool tentative, sl_schema_walk_result result, uint64_t offset, const char* type, const char* field) {
        if (tentative)
            return 0;
        fail(result, offset, type, field);
        return -1;
    }

    // The index of the slot listing `offset`, or `none`.
    uint64_t slot_at(uint64_t offset) const {
        if (offset > UINT32_MAX || desc_.slot_count == 0)
            return none;
        const uint32_t* end = desc_.slots + desc_.slot_count;
        const uint32_t* it = std::lower_bound(desc_.slots, end, static_cast<uint32_t>(offset));
        return it != end && *it == offset ? static_cast<uint64_t>(it - desc_.slots) : none;
    }

    bool check_slots();
    void reset();
    bool discover();
    bool drain();
    bool add_run(const Shape& shape, const Request& request, bool is_extent);
    bool process(const Request& request);
    bool foreign_at(uint64_t offset, size_t run) const;
    int grow(size_t run);
    int structure(const Shape& shape, const sl_schema_type* type, uint64_t at, bool tentative);
    int pointer(const Shape& shape, const Request& request, uint64_t at, bool tentative);
    int follow(const char* field, const Shape& holder, uint64_t element, size_t host_offset, uint64_t at,
               sl_schema_policy policy, sl_schema_order order, const sl_schema_target* target, uint64_t level,
               const uint64_t* counts, uint64_t by, const sl_schema_type* holder_type, const void* holder_host,
               bool tentative);
    int resolve(const sl_schema_target* target, uint64_t level, uint64_t value, const uint64_t* counts, uint64_t by,
                uint64_t pointer_offset, const sl_schema_type* holder_type, uint64_t holder_offset,
                const void* holder_host, const char* field, bool tentative, uint64_t* count);
    bool commit();
    int overgrown();
    bool finish_extents();
    bool merge();
    bool padding(uint64_t from, uint64_t to, uint64_t align) const;
    bool slot_in(uint64_t from, uint64_t to) const;
    bool cover();
    bool find_gaps();
    bool lay_out();
    bool list_objects();
    bool list_gaps();
    size_t map(const Key& key, uint64_t value) const;

    static int collect(void* user, const sl_schema_ptr* ptr);

    const sl_schema_walk_desc& desc_;
    sl_schema_walk_out& out_;
    const bool keep_gaps_; // sl_schema_walk_gaps: bytes the root does not reach are gaps, not failures
    const uint8_t fill_;   // what the copy's gaps are filled with
    sl_schema_walk_result result_ = SL_SCHEMA_WALK_OK;

    // One pass's state, which reset() clears.
    Vector<Request> queue_;
    size_t head_ = 0;
    HashMap<Request, char> requested_;
    Vector<Run> runs_;
    Vector<size_t> extents_;               // the runs that are extents, in the order they were found
    Vector<uint8_t> marked_;               // 1 where a run of elements, or an extent, starts
    HashMap<uint64_t, uint64_t> first_at_; // the last marked run found at a start; Run.next_at chains the rest
    HashMap<Element, char> visited_;
    Vector<Patch> patches_;
    Vector<size_t> patch_of_slot_; // each slot's patch index + 1, or 0

    // Kept across passes: the most elements each cut extent may take.
    HashMap<ExtentKey, uint64_t> cuts_;
    uint64_t last_cut_ = 0;
    const char* last_cut_name_ = nullptr;

    // One element's pointers while they are checked.
    Vector<Report> reports_;
    Vector<Patch> pending_patches_;
    Vector<Request> pending_requests_;

    Vector<Object> objects_;
    Vector<Gap> gaps_; // ascending, each between two objects, before the first or after the last
    void* host_ = nullptr;
    size_t host_size_ = 0;
    size_t host_bytes_ = 0;
    size_t host_align_ = 1;
    size_t* slots_ = nullptr;
    size_t slot_bytes_ = 0;
    sl_schema_walk_object* object_list_ = nullptr;
    size_t object_bytes_ = 0;
    sl_schema_walk_gap* gap_list_ = nullptr;
    size_t gap_bytes_ = 0;
};

int Walk::collect(void* user, const sl_schema_ptr* ptr) {
    Walk& walk = *static_cast<Walk*>(user);
    Report report{ptr->name, ptr->console_offset, ptr->host_offset, ptr->policy, ptr->order, ptr->target, {}};
    if (ptr->target) {
        if (!ptr->counts) {
            walk.fail(SL_SCHEMA_WALK_INVALID_ARGUMENT, ptr->console_offset, nullptr, ptr->name);
            return 0;
        }
        std::memcpy(report.counts, ptr->counts, sizeof report.counts);
    }
    if (!walk.reports_.push_back(report)) {
        walk.out_of_memory();
        return 0;
    }
    return 1;
}

bool Walk::check_slots() {
    for (size_t i = 0; i < desc_.slot_count; ++i) {
        const uint64_t slot = desc_.slots[i];
        if ((i > 0 && slot < uint64_t{desc_.slots[i - 1]} + 4) || slot > desc_.console_size ||
            desc_.console_size - slot < 4)
            return fail(SL_SCHEMA_WALK_BAD_SLOTS, slot, nullptr, nullptr);
    }
    return true;
}

void Walk::reset() {
    queue_.clear();
    head_ = 0;
    requested_.clear();
    runs_.clear();
    extents_.clear();
    std::memset(marked_.data(), 0, marked_.size());
    first_at_.clear();
    visited_.clear();
    patches_.clear();
    if (!patch_of_slot_.empty())
        std::memset(patch_of_slot_.data(), 0, patch_of_slot_.size() * sizeof(size_t));
    result_ = SL_SCHEMA_WALK_OK;
    out_.error_offset = 0;
    out_.error_type = nullptr;
    out_.error_field = nullptr;
}

// One pass from the root: every run the visitors reach, each struct and ptr extent grown as far as it goes.
bool Walk::discover() {
    reset();
    uint64_t count = 0;
    const uint64_t zeros[SL_SCHEMA_MAX_LEVELS] = {};
    if (resolve(desc_.root_target, 0, desc_.root, zeros, 0, desc_.root, nullptr, 0, nullptr, nullptr, false, &count) <
        0)
        return false;
    const Request root{
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(desc_.root_target)), desc_.root, count, 0, 0, {}};
    if (!requested_.insert(root, 1).value || !queue_.push_back(root))
        return out_of_memory();
    if (!drain())
        return false;
    for (bool grew = true; grew;) {
        grew = false;
        for (size_t i = 0; i < extents_.size(); ++i) {
            const size_t run = extents_[i];
            if (runs_[run].done)
                continue;
            const int step = grow(run);
            if (step < 0)
                return false;
            if (step == 0) {
                runs_[run].done = true;
                continue;
            }
            grew = true;
            if (!drain())
                return false;
        }
    }
    return true;
}

bool Walk::drain() {
    while (head_ < queue_.size()) {
        const Request request = queue_[head_++];
        if (!process(request))
            return false;
    }
    return true;
}

bool Walk::add_run(const Shape& shape, const Request& request, bool is_extent) {
    // A scalar extent leads to nothing, so it is counted after the passes (finish_extents).
    const bool done = !is_extent || target_of(request)->kind == SL_SCHEMA_TARGET_SCALAR;
    Run run{shape, request, request.offset, is_extent ? 0 : request.count, none, none, is_extent, done};
    if (is_extent) {
        if (const uint64_t* cut = cuts_.find(ExtentKey{request.target, request.offset}))
            run.cut = *cut;
    }
    const size_t index = runs_.size();
    if (is_extent || run.count > 0) {
        auto first = first_at_.try_emplace(run.start, index);
        if (!first.value)
            return out_of_memory();
        if (!first.inserted) {
            run.next_at = *first.value;
            *first.value = index;
        }
        marked_[to_index(run.start)] = 1;
    }
    if (!runs_.push_back(run) || (is_extent && !extents_.push_back(index)))
        return out_of_memory();
    return true;
}

bool Walk::process(const Request& request) {
    const sl_schema_target* target = target_of(request);
    const Shape shape = shape_of(target);
    if (request.count == extent)
        return add_run(shape, request, true);
    if (!add_run(shape, request, false))
        return false;
    if (target->kind != SL_SCHEMA_TARGET_STRUCT && target->kind != SL_SCHEMA_TARGET_PTR)
        return true;
    for (uint64_t i = 0; i < request.count; ++i) {
        const uint64_t at = request.offset + i * shape.size;
        const int took = target->kind == SL_SCHEMA_TARGET_STRUCT ? structure(shape, target->type, at, false)
                                                                 : pointer(shape, request, at, false);
        if (took < 0)
            return false;
    }
    return true;
}

// Whether a run other than `run` starts at `offset` that the extent `run` may not take: one of another type, or of
// its type but not at one of its elements.
bool Walk::foreign_at(uint64_t offset, size_t run) const {
    const Run& x = runs_[run];
    const uint64_t* first = first_at_.find(offset);
    for (uint64_t i = first ? *first : none; i != none; i = runs_[to_index(i)].next_at) {
        if (i == run)
            continue;
        if (!(runs_[to_index(i)].shape.key == x.shape.key) || (offset - x.start) % x.shape.size != 0)
            return true;
    }
    return false;
}

// Grows a struct or ptr extent by one element: 1 when it did, 0 when it takes no more, -1 on a failure.
int Walk::grow(size_t run) {
    const Run x = runs_[run];
    const uint64_t size = x.shape.size;
    const uint64_t at = x.start + x.count * size;
    if (x.count >= x.cut || at > desc_.console_size || size > desc_.console_size - at)
        return 0;
    for (uint64_t b = at; b < at + size; ++b) {
        if (marked_[to_index(b)] && foreign_at(b, run))
            return 0;
    }
    const sl_schema_target* target = target_of(x.request);
    const int took = target->kind == SL_SCHEMA_TARGET_STRUCT ? structure(x.shape, target->type, at, true)
                                                             : pointer(x.shape, x.request, at, true);
    if (took > 0)
        ++runs_[run].count;
    return took;
}

// A structure's element: converted, visited and each pointer checked, then the pointers followed. 1 when it is
// taken, 0 when a tentative element is refused, -1 on a failure.
int Walk::structure(const Shape& shape, const sl_schema_type* type, uint64_t at, bool tentative) {
    const Element element{shape.key.kind, shape.key.which, at};
    if (visited_.find(element))
        return 1;
    pending_patches_.clear();
    pending_requests_.clear();
    reports_.clear();
    if (type->visit) {
        void* host = sl_mem_alloc(type->host_size, type->host_align);
        if (!host) {
            out_of_memory();
            return -1;
        }
        type->from_console(host, desc_.console + at);
        int result = 1;
        if (!type->visit(host, collect, this)) {
            if (result_ == SL_SCHEMA_WALK_OK)
                fail(SL_SCHEMA_WALK_INVALID_ARGUMENT, at, shape.name, nullptr);
            result = -1;
        }
        for (size_t i = 0; result > 0 && i < reports_.size(); ++i) {
            const Report& r = reports_[i];
            const int policy = static_cast<int>(r.policy);
            const int order = static_cast<int>(r.order);
            if (type->console_size < 4 || r.console_offset > type->console_size - 4 ||
                r.host_offset > type->host_size || type->host_size - r.host_offset < sizeof(void*) ||
                (policy != SL_SCHEMA_POLICY_OFFSET && policy != SL_SCHEMA_POLICY_NULL) || order < 0 ||
                order > SL_SCHEMA_ORDER_LITTLE || (r.target && !valid_target(r.target))) {
                fail(SL_SCHEMA_WALK_INVALID_ARGUMENT, at, shape.name, r.name);
                result = -1;
                break;
            }
            result = follow(r.name, shape, at, r.host_offset, at + r.console_offset, r.policy, r.order, r.target, 0,
                            r.counts, 1, type, host, tentative);
        }
        sl_mem_free(host, type->host_size, type->host_align);
        if (result <= 0)
            return result;
    }
    if (!visited_.insert(element, 1).value) {
        out_of_memory();
        return -1;
    }
    return commit() ? 1 : -1;
}

// An element of an array of pointers: checked, then followed. As structure() answers.
int Walk::pointer(const Shape& shape, const Request& request, uint64_t at, bool tentative) {
    pending_patches_.clear();
    pending_requests_.clear();
    const sl_schema_target* target = target_of(request);
    const int result = follow(nullptr, shape, at, 0, at, SL_SCHEMA_POLICY_OFFSET, target->order, target->next,
                              request.level + 1, request.counts, request.by, nullptr, nullptr, tentative);
    if (result <= 0)
        return result;
    return commit() ? 1 : -1;
}

// One pointer, at console offset `at` in the element at `element` of type `holder`: its value checked against the
// slots and its policy, and its target's count worked out. When it points to something it adds the patch and the
// request to the pending lists. As structure() answers.
int Walk::follow(const char* field, const Shape& holder, uint64_t element, size_t host_offset, uint64_t at,
                 sl_schema_policy policy, sl_schema_order order, const sl_schema_target* target, uint64_t level,
                 const uint64_t* counts, uint64_t by, const sl_schema_type* holder_type, const void* holder_host,
                 bool tentative) {
    const uint64_t value = load(desc_.console + at, 4, order == SL_SCHEMA_ORDER_LITTLE);
    const uint64_t slot = slot_at(at);
    if (policy == SL_SCHEMA_POLICY_NULL)
        return slot == none ? 1 : refuse(tentative, SL_SCHEMA_WALK_NULL_SLOT, at, holder.name, field);
    if (slot == none) // a 0 no slot lists is NULL; another value is no pointer of the region's
        return value == 0 ? 1 : refuse(tentative, SL_SCHEMA_WALK_UNLISTED_POINTER, at, holder.name, field);
    if (!target)
        return refuse(tentative, SL_SCHEMA_WALK_NO_TARGET, at, holder.name, field);
    const Key key = shape_of(target).key;
    if (const size_t earlier_index = patch_of_slot_[to_index(slot)]) {
        // The slot was reached before: only the same pointer, seen again from an array of pointers, may be.
        const Patch& earlier = patches_[earlier_index - 1];
        if (!(earlier.holder == holder.key) || earlier.element != element || earlier.host_offset != host_offset ||
            !(earlier.target == key))
            return refuse(tentative, SL_SCHEMA_WALK_OVERLAP, at, holder.name, field);
    }
    uint64_t count = 0;
    const int counted = resolve(target, level, value, counts, by, at, holder_type, holder_type ? element : 0,
                                holder_host, field, tentative, &count);
    if (counted <= 0)
        return counted;
    Request request{static_cast<uint64_t>(reinterpret_cast<uintptr_t>(target)), value, count, level, by, {}};
    if (by)
        std::memcpy(request.counts, counts, sizeof request.counts);
    if (!pending_patches_.push_back(Patch{at, holder.key, element, host_offset, key, value}) ||
        !pending_requests_.push_back(request)) {
        out_of_memory();
        return -1;
    }
    return 1;
}

// Adds an element's pending patches and requests: a slot keeps the first patch that reached it.
bool Walk::commit() {
    for (const Patch& patch : pending_patches_) {
        size_t& patch_index = patch_of_slot_[to_index(slot_at(patch.slot))];
        if (patch_index)
            continue;
        if (!patches_.push_back(patch))
            return out_of_memory();
        patch_index = patches_.size();
    }
    for (const Request& request : pending_requests_) {
        auto added = requested_.insert(request, 1);
        if (!added.value || (added.inserted && !queue_.push_back(request)))
            return out_of_memory();
    }
    return true;
}

// Works out a target level's count at `value`, or `extent`. As structure() answers.
int Walk::resolve(const sl_schema_target* target, uint64_t level, uint64_t value, const uint64_t* counts, uint64_t by,
                  uint64_t pointer_offset, const sl_schema_type* holder_type, uint64_t holder_offset,
                  const void* holder_host, const char* field, bool tentative, uint64_t* count) {
    const Shape shape = shape_of(target);
    const uint64_t size = desc_.console_size;
    if (value > size)
        return refuse(tentative, SL_SCHEMA_WALK_OUT_OF_RANGE, value, shape.name, field);
    if (target->kind == SL_SCHEMA_TARGET_STRING) {
        const void* nul = value < size ? std::memchr(desc_.console + value, 0, to_index(size - value)) : nullptr;
        if (!nul)
            return refuse(tentative, SL_SCHEMA_WALK_UNTERMINATED, value, shape.name, field);
        *count = static_cast<uint64_t>(static_cast<const uint8_t*>(nul) - (desc_.console + value)) + 1;
        return 1;
    }
    uint64_t n = 0;
    switch (target->count.kind) {
    case SL_SCHEMA_COUNT_CONSTANT: n = target->count.value; break;
    case SL_SCHEMA_COUNT_BY:
        if (!by) { // the root, or an array of pointers from it, has no structure to count by
            fail(SL_SCHEMA_WALK_INVALID_ARGUMENT, value, shape.name, field);
            return -1;
        }
        n = counts[level];
        break;
    case SL_SCHEMA_COUNT_UNTIL: {
        const sl_schema_until& u = target->count.until;
        for (uint64_t i = 0;; ++i) {
            const uint64_t at = value + i * shape.size;
            if (at > size || shape.size > size - at)
                return refuse(tentative, SL_SCHEMA_WALK_UNTERMINATED, value, shape.name, field);
            const uint64_t member = at + u.offset;
            uint64_t v = load(desc_.console + member, u.size, u.order == SL_SCHEMA_ORDER_LITTLE);
            bool ends = false;
            if (u.is_pointer) {
                ends = v == 0 && slot_at(member) == none;
            } else {
                if (u.width) {
                    if (u.width < 64)
                        v = (v >> u.shift) & ((uint64_t{1} << u.width) - 1);
                    if (u.is_signed)
                        v = sign_extend(v, u.width);
                } else if (u.is_signed) {
                    v = sign_extend(v, u.size * 8u);
                }
                ends = v == u.value;
            }
            if (ends) {
                n = i + 1;
                break;
            }
        }
        break;
    }
    case SL_SCHEMA_COUNT_EXTENT:
        if (keep_gaps_) { // an extent ends at the next object, and a gap before that object is none of its elements
            fail(SL_SCHEMA_WALK_GAP_EXTENT, value, shape.name, field);
            return -1;
        }
        *count = extent;
        return 1;
    case SL_SCHEMA_COUNT_CALL: {
        const sl_schema_call* call = nullptr;
        for (size_t i = 0; i < desc_.call_count && !call; ++i) {
            if (desc_.calls[i].name && desc_.calls[i].fn && std::strcmp(desc_.calls[i].name, target->count.call) == 0)
                call = &desc_.calls[i];
        }
        if (!call) {
            fail(SL_SCHEMA_WALK_NO_CALL, value, shape.name, field);
            return -1;
        }
        const sl_schema_call_query query{target->count.call, desc_.console, desc_.console_size, target,     value,
                                         pointer_offset,     holder_type,   holder_offset,      holder_host};
        if (!call->fn(call->user, &query, &n))
            return refuse(tentative, SL_SCHEMA_WALK_CALL_FAILED, value, shape.name, field);
        break;
    }
    }
    if (n > 0 && (value >= size || n > (size - value) / shape.size))
        return refuse(tentative, SL_SCHEMA_WALK_OUT_OF_RANGE, value, shape.name, field);
    *count = n;
    return 1;
}

// After a pass: each struct or ptr extent that took elements over the start of a run it may not take is cut short of
// it. 1 when one was cut, 0 when none was, -1 when memory ran out.
int Walk::overgrown() {
    int cut = 0;
    for (const size_t run : extents_) {
        const Run& x = runs_[run];
        const uint64_t end = x.start + x.count * x.shape.size;
        for (uint64_t b = x.start + 1; b < end; ++b) {
            if (!marked_[to_index(b)] || !foreign_at(b, run))
                continue;
            const uint64_t elements = (b - x.start) / x.shape.size;
            auto stored = cuts_.try_emplace(ExtentKey{x.request.target, x.start}, elements);
            if (!stored.value) {
                out_of_memory();
                return -1;
            }
            if (*stored.value > elements)
                *stored.value = elements;
            last_cut_ = x.start;
            last_cut_name_ = x.shape.name;
            cut = 1;
            break;
        }
    }
    return cut;
}

// Counts each scalar extent up to the next run it may not take, then fails an extent that took no element.
bool Walk::finish_extents() {
    for (const size_t run : extents_) {
        if (target_of(runs_[run].request)->kind != SL_SCHEMA_TARGET_SCALAR)
            continue;
        const uint64_t size = runs_[run].shape.size;
        for (;;) {
            const uint64_t at = runs_[run].start + runs_[run].count * size;
            if (at > desc_.console_size || size > desc_.console_size - at)
                break;
            bool foreign = false;
            for (uint64_t b = at; b < at + size && !foreign; ++b)
                foreign = marked_[to_index(b)] && foreign_at(b, run);
            if (foreign)
                break;
            ++runs_[run].count;
        }
    }
    for (const size_t run : extents_) {
        if (runs_[run].count == 0)
            return fail(SL_SCHEMA_WALK_BAD_EXTENT, runs_[run].start, runs_[run].shape.name, nullptr);
    }
    return true;
}

// The objects: runs with elements, sorted by start, runs of one type over each other's elements merged.
bool Walk::merge() {
    Vector<Object> runs;
    for (const Run& run : runs_) {
        if (run.count == 0)
            continue;
        const Object object{run.shape, run.start, run.start + run.count * run.shape.size,
                            run.is_extent ? run.start : none, 0};
        if (!runs.push_back(object))
            return out_of_memory();
    }
    std::sort(runs.begin(), runs.end(), [](const Object& a, const Object& b) {
        if (a.start != b.start)
            return a.start < b.start;
        if (a.end != b.end)
            return a.end > b.end;
        if (a.shape.key.kind != b.shape.key.kind)
            return a.shape.key.kind < b.shape.key.kind;
        if (a.shape.key.which != b.shape.key.which)
            return a.shape.key.which < b.shape.key.which;
        return a.extent_start < b.extent_start;
    });
    objects_.clear();
    for (const Object& object : runs) {
        if (!objects_.empty() && object.start < objects_.back().end) {
            Object& last = objects_.back();
            if (!(object.shape.key == last.shape.key) || (object.start - last.start) % last.shape.size != 0)
                return fail(SL_SCHEMA_WALK_OVERLAP, object.start, object.shape.name, nullptr);
            if (object.end > last.end) {
                last.end = object.end;
                last.extent_start = object.extent_start;
            }
            continue;
        }
        if (!objects_.push_back(object))
            return out_of_memory();
    }
    return true;
}

// Whether the bytes from `from` to `to` are zeros that pad up to an alignment: the object's own, or the region's.
bool Walk::padding(uint64_t from, uint64_t to, uint64_t align) const {
    for (uint64_t b = from; b < to; ++b) {
        if (desc_.console[b] != 0)
            return false;
    }
    return round_up(from, align) == to || (desc_.alignment > 1 && round_up(from, desc_.alignment) == to);
}

// Whether a slot lists a word that starts in the bytes from `from` to `to`.
bool Walk::slot_in(uint64_t from, uint64_t to) const {
    const uint32_t* end = desc_.slots + desc_.slot_count;
    const uint32_t* it = std::lower_bound(desc_.slots, end, from, [](uint32_t slot, uint64_t v) { return slot < v; });
    return it != end && *it < to;
}

// sl_schema_walk_gaps's coverage: every slot that lies in an object reached, and the bytes between objects that are
// not padding, or that hold a slot, listed as gaps.
bool Walk::find_gaps() {
    const Object* object = objects_.begin();
    for (size_t i = 0; i < desc_.slot_count; ++i) {
        if (patch_of_slot_[i])
            continue;
        const uint64_t slot = desc_.slots[i];
        while (object != objects_.end() && object->end <= slot)
            ++object;
        if (object != objects_.end() && object->start < slot + 4)
            return fail(SL_SCHEMA_WALK_UNREACHED_SLOT, slot, object->shape.name, nullptr);
    }
    uint64_t at = 0;
    for (const Object& next : objects_) {
        if (next.start > at && (slot_in(at, next.start) || !padding(at, next.start, next.shape.align)) &&
            !gaps_.push_back(Gap{at, next.start, 0}))
            return out_of_memory();
        at = next.end;
    }
    const uint64_t size = desc_.console_size;
    if (at < size) {
        bool zeros = !slot_in(at, size);
        for (uint64_t b = at; b < size && zeros; ++b)
            zeros = desc_.console[b] == 0;
        if ((!zeros || round_up(at, desc_.end_alignment) < size) && !gaps_.push_back(Gap{at, size, 0}))
            return out_of_memory();
    }
    return true;
}

// Every slot reached, and every byte in an object or padding.
bool Walk::cover() {
    if (keep_gaps_)
        return find_gaps();
    for (size_t i = 0; i < desc_.slot_count; ++i) {
        if (!patch_of_slot_[i])
            return fail(SL_SCHEMA_WALK_UNREACHED_SLOT, desc_.slots[i], nullptr, nullptr);
    }
    uint64_t at = 0;
    const Object* last = nullptr;
    for (const Object& object : objects_) {
        if (object.start > at && !padding(at, object.start, object.shape.align)) {
            if (last && last->extent_start != none)
                return fail(SL_SCHEMA_WALK_BAD_EXTENT, last->extent_start, last->shape.name, nullptr);
            return fail(SL_SCHEMA_WALK_UNCOVERED_BYTE, at, nullptr, nullptr);
        }
        at = object.end;
        last = &object;
    }
    const uint64_t size = desc_.console_size;
    bool zeros = true;
    for (uint64_t b = at; b < size && zeros; ++b)
        zeros = desc_.console[b] == 0;
    if (at < size && (!zeros || round_up(at, desc_.end_alignment) < size)) {
        if (last && last->extent_start != none)
            return fail(SL_SCHEMA_WALK_BAD_EXTENT, last->extent_start, last->shape.name, nullptr);
        return fail(SL_SCHEMA_WALK_UNCOVERED_BYTE, at, nullptr, nullptr);
    }
    return true;
}

// The host offset of the element of `key` at console `value`: inside an object of that type, or one past its end;
// otherwise, for a target of no elements, the same byte of the gap it lies in, or the host start of the next object,
// or the copy's end.
size_t Walk::map(const Key& key, uint64_t value) const {
    const Object* begin = objects_.begin();
    const Object* end = objects_.end();
    const Object* after =
        std::upper_bound(begin, end, value, [](uint64_t v, const Object& object) { return v < object.start; });
    if (after != begin) {
        const Object& object = after[-1];
        if (object.shape.key == key && value <= object.end && (value - object.start) % object.shape.size == 0)
            return object.host +
                   static_cast<size_t>((value - object.start) / object.shape.size) * object.shape.host_size;
    }
    const Gap* gap =
        std::upper_bound(gaps_.begin(), gaps_.end(), value, [](uint64_t v, const Gap& g) { return v < g.start; });
    if (gap != gaps_.begin() && value < gap[-1].end)
        return gap[-1].host + static_cast<size_t>(value - gap[-1].start);
    const Object* next =
        std::lower_bound(begin, end, value, [](const Object& object, uint64_t v) { return object.start < v; });
    return next != end ? next->host : host_size_;
}

// Places each object at its host alignment in the console's order, and each gap after the object before it, converts
// the objects, fills the gaps, and writes each pointer.
bool Walk::lay_out() {
    size_t at = 0;
    size_t align = 1;
    Gap* gap = gaps_.begin();
    const auto place_gaps = [&](uint64_t before) {
        for (; gap != gaps_.end() && gap->start < before; ++gap) {
            const uint64_t bytes = gap->end - gap->start;
            if (!fits(bytes) || bytes > SIZE_MAX - at)
                return false;
            gap->host = at;
            at += static_cast<size_t>(bytes);
        }
        return true;
    };
    for (Object& object : objects_) {
        if (!place_gaps(object.start))
            return out_of_memory();
        const size_t object_align = object.shape.host_align;
        if (!power_of_two(object_align))
            return fail(SL_SCHEMA_WALK_INVALID_ARGUMENT, object.start, object.shape.name, nullptr);
        const uint64_t count = (object.end - object.start) / object.shape.size;
        const uint64_t start = round_up(at, object_align);
        const uint64_t bytes = count * object.shape.host_size;
        if (!fits(start) || count > SIZE_MAX / object.shape.host_size || !fits(bytes) || bytes > SIZE_MAX - start)
            return out_of_memory();
        object.host = static_cast<size_t>(start);
        at = static_cast<size_t>(start + bytes);
        align = std::max(align, object_align);
    }
    if (!place_gaps(none))
        return out_of_memory();
    host_size_ = at;
    host_bytes_ = std::max<size_t>(at, 1);
    host_align_ = align;
    host_ = sl_mem_alloc(host_bytes_, host_align_);
    if (!host_)
        return out_of_memory();
    std::memset(host_, 0, host_bytes_);
    uint8_t* host = static_cast<uint8_t*>(host_);
    for (const Gap& kept : gaps_)
        std::memset(host + kept.host, fill_, static_cast<size_t>(kept.end - kept.start));
    for (const Object& object : objects_) {
        const uint64_t count = (object.end - object.start) / object.shape.size;
        const uint8_t* console = desc_.console + object.start;
        uint8_t* out = host + object.host;
        switch (object.shape.key.kind) {
        case SL_SCHEMA_TARGET_STRUCT: {
            const sl_schema_type* type =
                reinterpret_cast<const sl_schema_type*>(static_cast<uintptr_t>(object.shape.key.which));
            for (uint64_t i = 0; i < count; ++i)
                type->from_console(out + i * type->host_size, console + i * type->console_size);
            break;
        }
        case SL_SCHEMA_TARGET_SCALAR: {
            const unsigned size = static_cast<unsigned>(object.shape.size);
            const bool little = (object.shape.key.which & 1) != 0;
            for (uint64_t i = 0; i < count; ++i) {
                const uint64_t v = load(console + i * size, size, little);
                if (size == 1) {
                    out[i] = static_cast<uint8_t>(v);
                } else if (size == 2) {
                    const uint16_t half = static_cast<uint16_t>(v);
                    std::memcpy(out + i * 2, &half, 2);
                } else if (size == 4) {
                    const uint32_t word = static_cast<uint32_t>(v);
                    std::memcpy(out + i * 4, &word, 4);
                } else {
                    std::memcpy(out + i * 8, &v, 8);
                }
            }
            break;
        }
        case SL_SCHEMA_TARGET_STRING: std::memcpy(out, console, static_cast<size_t>(count)); break;
        default: break; // an array's pointers: NULL, or written below
        }
    }
    const size_t slot_count = patches_.size();
    if (slot_count) {
        slot_bytes_ = slot_count * sizeof(size_t);
        slots_ = static_cast<size_t*>(sl_mem_alloc(slot_bytes_, alignof(size_t)));
        if (!slots_)
            return out_of_memory();
    }
    for (size_t i = 0; i < slot_count; ++i) {
        const Patch& patch = patches_[i];
        const size_t holder = map(patch.holder, patch.element) + patch.host_offset;
        const uintptr_t target = map(patch.target, patch.value);
        std::memcpy(host + holder, &target, sizeof target);
        slots_[i] = holder;
    }
    std::sort(slots_, slots_ + slot_count);
    return true;
}

// The objects as the result lists them.
bool Walk::list_objects() {
    const size_t count = objects_.size();
    if (count == 0)
        return true;
    if (count > SIZE_MAX / sizeof(sl_schema_walk_object))
        return out_of_memory();
    object_bytes_ = count * sizeof(sl_schema_walk_object);
    object_list_ = static_cast<sl_schema_walk_object*>(sl_mem_alloc(object_bytes_, alignof(sl_schema_walk_object)));
    if (!object_list_)
        return out_of_memory();
    for (size_t i = 0; i < count; ++i) {
        const Object& object = objects_[i];
        const uint64_t elements = (object.end - object.start) / object.shape.size;
        sl_schema_walk_object& listed = object_list_[i];
        listed = sl_schema_walk_object{};
        listed.console = object.start;
        listed.console_size = object.end - object.start;
        listed.host = object.host;
        listed.host_size = static_cast<size_t>(elements) * object.shape.host_size;
        listed.kind = static_cast<sl_schema_target_kind>(object.shape.key.kind);
        switch (listed.kind) {
        case SL_SCHEMA_TARGET_STRUCT:
            listed.type = reinterpret_cast<const sl_schema_type*>(static_cast<uintptr_t>(object.shape.key.which));
            break;
        case SL_SCHEMA_TARGET_SCALAR:
            listed.scalar = static_cast<sl_schema_scalar>(object.shape.key.which >> 1);
            listed.order = static_cast<sl_schema_order>(object.shape.key.which & 1);
            break;
        case SL_SCHEMA_TARGET_PTR: listed.order = static_cast<sl_schema_order>(object.shape.key.which); break;
        default: break;
        }
    }
    return true;
}

// The gaps as the result lists them.
bool Walk::list_gaps() {
    const size_t count = gaps_.size();
    if (count == 0)
        return true;
    if (count > SIZE_MAX / sizeof(sl_schema_walk_gap))
        return out_of_memory();
    gap_bytes_ = count * sizeof(sl_schema_walk_gap);
    gap_list_ = static_cast<sl_schema_walk_gap*>(sl_mem_alloc(gap_bytes_, alignof(sl_schema_walk_gap)));
    if (!gap_list_)
        return out_of_memory();
    for (size_t i = 0; i < count; ++i)
        gap_list_[i] = sl_schema_walk_gap{gaps_[i].start, gaps_[i].end - gaps_[i].start, gaps_[i].host};
    return true;
}

sl_schema_walk_result Walk::run() {
    if ((!desc_.console && desc_.console_size) || !addressable(desc_.console_size) ||
        (!desc_.slots && desc_.slot_count) || (!desc_.calls && desc_.call_count) || !desc_.root_target ||
        !valid_target(desc_.root_target)) {
        fail(SL_SCHEMA_WALK_INVALID_ARGUMENT, desc_.root, nullptr, nullptr);
        return result_;
    }
    if (!check_slots())
        return result_;
    if (desc_.console_size == SIZE_MAX || !marked_.resize(desc_.console_size + 1) ||
        !patch_of_slot_.resize(desc_.slot_count)) {
        out_of_memory();
        return result_;
    }
    for (int restarts = 0;; ++restarts) {
        const bool found = discover();
        if (result_ == SL_SCHEMA_WALK_OUT_OF_MEMORY)
            return result_;
        const int cut = overgrown();
        if (cut < 0)
            return result_;
        if (cut == 0) {
            if (!found)
                return result_;
            break;
        }
        if (restarts == max_restarts) {
            fail(SL_SCHEMA_WALK_BAD_EXTENT, last_cut_, last_cut_name_, nullptr);
            return result_;
        }
    }
    if (!finish_extents() || !merge() || !cover() || !lay_out() || !list_objects() || !list_gaps())
        return result_;
    out_.host = host_;
    out_.host_size = host_size_;
    out_.host_align = host_align_;
    out_.slots = slots_;
    out_.slot_count = patches_.size();
    out_.root = map(shape_of(desc_.root_target).key, desc_.root);
    out_.objects = object_list_;
    out_.object_count = objects_.size();
    host_ = nullptr;
    slots_ = nullptr;
    object_list_ = nullptr;
    return SL_SCHEMA_WALK_OK;
}

// sl_schema_walk, or with `fill` sl_schema_walk_gaps, whose gaps go to `gaps` and `gap_count`.
sl_schema_walk_result walk_region(const sl_schema_walk_desc* desc, sl_schema_walk_out* out, const uint8_t* fill,
                                  sl_schema_walk_gap** gaps, size_t* gap_count) {
    if (!out)
        return SL_SCHEMA_WALK_INVALID_ARGUMENT;
    *out = sl_schema_walk_out{};
    if (!desc)
        return SL_SCHEMA_WALK_INVALID_ARGUMENT;
    sl_schema_walk_result result;
    {
        Walk walk(*desc, *out, fill);
        result = walk.run();
        if (result == SL_SCHEMA_WALK_OK && fill)
            *gaps = walk.take_gaps(gap_count);
    }
    if (result != SL_SCHEMA_WALK_OK) {
        const sl_schema_walk_out failed = *out;
        *out = sl_schema_walk_out{};
        out->error_offset = failed.error_offset;
        out->error_type = failed.error_type;
        out->error_field = failed.error_field;
    }
    return result;
}

} // namespace

extern "C" {

sl_schema_walk_result sl_schema_walk(const sl_schema_walk_desc* desc, sl_schema_walk_out* out) {
    return walk_region(desc, out, nullptr, nullptr, nullptr);
}

sl_schema_walk_result sl_schema_walk_gaps(const sl_schema_walk_desc* desc, uint8_t fill, sl_schema_walk_out* out,
                                          sl_schema_walk_gap** gaps, size_t* gap_count) {
    if (gaps)
        *gaps = nullptr;
    if (gap_count)
        *gap_count = 0;
    if (!gaps || !gap_count) {
        if (out)
            *out = sl_schema_walk_out{};
        return SL_SCHEMA_WALK_INVALID_ARGUMENT;
    }
    return walk_region(desc, out, &fill, gaps, gap_count);
}

void sl_schema_walk_gaps_free(sl_schema_walk_gap* gaps, size_t gap_count) {
    if (gaps)
        sl_mem_free(gaps, gap_count * sizeof(sl_schema_walk_gap), alignof(sl_schema_walk_gap));
}

void sl_schema_walk_free(sl_schema_walk_out* out) {
    if (!out)
        return;
    if (out->host)
        sl_mem_free(out->host, std::max<size_t>(out->host_size, 1), out->host_align);
    if (out->slots)
        sl_mem_free(out->slots, out->slot_count * sizeof(size_t), alignof(size_t));
    if (out->objects)
        sl_mem_free(out->objects, out->object_count * sizeof(sl_schema_walk_object), alignof(sl_schema_walk_object));
    *out = sl_schema_walk_out{};
}

const char* sl_schema_walk_result_string(sl_schema_walk_result result) {
    switch (result) {
    case SL_SCHEMA_WALK_OK: return "ok";
    case SL_SCHEMA_WALK_UNREACHED_SLOT: return "a slot no ptr field reached";
    case SL_SCHEMA_WALK_UNLISTED_POINTER: return "a ptr field's value no slot lists";
    case SL_SCHEMA_WALK_UNCOVERED_BYTE: return "bytes no object covers that are not zero padding";
    case SL_SCHEMA_WALK_NULL_SLOT: return "a slot listing a ptr field of policy null";
    case SL_SCHEMA_WALK_NO_TARGET: return "a slot listing a ptr field with no target";
    case SL_SCHEMA_WALK_OUT_OF_RANGE: return "an object past the region's end";
    case SL_SCHEMA_WALK_OVERLAP: return "objects of different types over the same bytes";
    case SL_SCHEMA_WALK_UNTERMINATED: return "a string or an until count that reaches the region's end";
    case SL_SCHEMA_WALK_BAD_EXTENT: return "an extent that does not end at the next object";
    case SL_SCHEMA_WALK_NO_CALL: return "a call count whose function is not registered";
    case SL_SCHEMA_WALK_CALL_FAILED: return "a call count's function failed";
    case SL_SCHEMA_WALK_BAD_SLOTS: return "slots not ascending or past the region's end";
    case SL_SCHEMA_WALK_OUT_OF_MEMORY: return "out of memory";
    case SL_SCHEMA_WALK_INVALID_ARGUMENT: return "invalid argument";
    case SL_SCHEMA_WALK_GAP_EXTENT: return "an extent in a walk that keeps gaps";
    }
    return "unknown result";
}

} // extern "C"
