// SPDX-License-Identifier: GPL-3.0-or-later
#include "dump/compare.hpp"

#include <sonar/base/endian.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sonar::dump {

HeapRecord ArenaView::heap(uint32_t index) const {
    const uint8_t* r = heaps + size_t{index} * heap_record_size;
    HeapRecord h{};
    h.offset = sl_load_le64(r);
    h.size = sl_load_le64(r + 8);
    h.used = sl_load_le64(r + 16);
    h.high_water = sl_load_le64(r + 24);
    std::memcpy(h.name, r + 32, record_name_size);
    return h;
}

const uint8_t* DumpView::image_bytes(uint64_t address, uint64_t size) const {
    for (const ImageView& image : images)
        if (address >= image.address && address - image.address <= image.size &&
            size <= image.size - (address - image.address))
            return image.bytes + (address - image.address);
    return nullptr;
}

bool read_dump(const uint8_t* data, size_t size, DumpView& out, Error& error) {
    if (size < dump_header_size || std::memcmp(data, dump_magic, sizeof dump_magic) != 0) {
        error.set("not a state dump");
        return false;
    }
    const uint32_t version = sl_load_le32(data + dump_off_version);
    if (version != dump_version) {
        error.set("state dump version %u; this tool reads version %u", version, dump_version);
        return false;
    }
    const uint64_t header_size = sl_load_le32(data + dump_off_header_size);
    const uint32_t build_id_size = data[dump_off_build_id_size];
    if (header_size < dump_header_size || header_size > size || build_id_size > max_build_id) {
        error.set("state dump header is damaged");
        return false;
    }
    out = DumpView();
    out.tick = sl_load_le64(data + dump_off_tick);
    out.load_bias = sl_load_le64(data + dump_off_load_bias);
    out.image_start = sl_load_le64(data + dump_off_image_start);
    out.image_end = sl_load_le64(data + dump_off_image_end);
    out.flags = sl_load_le32(data + dump_off_flags);
    out.pointer_size = data[dump_off_pointer_size];
    out.build_id_size = build_id_size;
    std::memcpy(out.build_id, data + dump_off_build_id, build_id_size);
    if (out.pointer_size != 4 && out.pointer_size != 8) {
        error.set("state dump states a pointer size of %u bytes", out.pointer_size);
        return false;
    }

    const uint32_t chunk_count = sl_load_le32(data + dump_off_chunk_count);
    uint64_t at = pad8(static_cast<size_t>(header_size));
    for (uint32_t i = 0; i < chunk_count; ++i) {
        if (at > size || size - at < chunk_header_size) {
            error.set("state dump is truncated at chunk %u", i);
            return false;
        }
        const uint32_t type = sl_load_le32(data + at);
        const uint64_t payload_size = sl_load_le64(data + at + 8);
        const uint8_t* payload = data + at + chunk_header_size;
        if (payload_size > size - at - chunk_header_size) {
            error.set("state dump is truncated in chunk %u", i);
            return false;
        }
        bool ok = true;
        if (type == chunk_image) {
            ok = payload_size >= image_chunk_head && sl_load_le64(payload + 8) == payload_size - image_chunk_head &&
                 out.images.push_back({sl_load_le64(payload), sl_load_le64(payload + 8), payload + image_chunk_head});
        } else if (type == chunk_arena) {
            ArenaView arena{};
            if (payload_size >= arena_chunk_head) {
                arena.base = sl_load_le64(payload);
                arena.size = sl_load_le64(payload + 8);
                arena.stored = sl_load_le64(payload + 16);
                arena.kind = sl_load_le32(payload + 24);
                arena.heap_count = sl_load_le32(payload + 28);
                arena.tail = payload[32];
                std::memcpy(arena.name, payload + 40, record_name_size);
                arena.heaps = payload + arena_chunk_head;
                arena.bytes = arena.heaps + uint64_t{arena.heap_count} * heap_record_size;
            }
            ok = payload_size >= arena_chunk_head && arena.stored <= arena.size &&
                 uint64_t{arena.heap_count} * heap_record_size + arena.stored == payload_size - arena_chunk_head &&
                 out.arenas.push_back(arena);
        } else if (type == chunk_stack) {
            StackView stack{};
            if (payload_size == stack_chunk_size) {
                stack.low = sl_load_le64(payload);
                stack.anchor = sl_load_le64(payload + 8);
                stack.id = sl_load_le32(payload + 16);
                std::memcpy(stack.name, payload + 24, record_name_size);
            }
            ok = payload_size == stack_chunk_size && stack.low < stack.anchor && out.stacks.push_back(stack);
        }
        if (!ok) {
            error.set("state dump chunk %u is damaged", i);
            return false;
        }
        at += chunk_header_size + pad8(static_cast<size_t>(payload_size));
    }
    return true;
}

bool check_symbols(const DumpView& dump, const SymbolTable& symbols, Error& error) {
    if (dump.build_id_size && symbols.build_id_size &&
        (dump.build_id_size != symbols.build_id_size ||
         std::memcmp(dump.build_id, symbols.build_id, dump.build_id_size) != 0)) {
        error.set("the dump comes from another build than its symbols: the build IDs differ");
        return false;
    }
    bool same = dump.image_start == symbols.image_start && dump.image_end == symbols.image_end &&
                dump.pointer_size == symbols.pointer_size && dump.images.size() == symbols.writable_ranges.size();
    for (size_t i = 0; same && i < dump.images.size(); ++i)
        same = dump.images[i].address == symbols.writable_ranges[i].address &&
               dump.images[i].size == symbols.writable_ranges[i].size;
    if (!same) {
        error.set("the dump comes from another build than its symbols: the image layouts differ");
        return false;
    }
    return true;
}

namespace {

constexpr uint64_t no_offset = UINT64_MAX;

struct Side {
    const DumpView& dump;
    const SymbolTable& symbols;
};

// Bytes of a variable or an arena; past `stored` every byte equals `tail`.
struct Source {
    const uint8_t* bytes;
    uint64_t stored;
    uint8_t tail;

    uint8_t at(uint64_t offset) const { return offset < stored ? bytes[offset] : tail; }
};

struct Target {
    enum class Kind : uint8_t { none, image, arena, stack } kind = Kind::none;
    const Symbol* symbol = nullptr;
    // From the symbol, or the link address when no symbol holds it; from the arena's base; below the stack's anchor.
    uint64_t offset = 0;
    uint32_t arena = 0;
    uint32_t stack = 0;
};

Target resolve(const Side& side, uint64_t value) {
    Target t;
    if (value == 0)
        return t;
    const DumpView& d = side.dump;
    if (value >= d.load_bias && value - d.load_bias >= d.image_start && value - d.load_bias < d.image_end) {
        const uint64_t link = value - d.load_bias;
        t.kind = Target::Kind::image;
        t.symbol = side.symbols.find(link);
        t.offset = t.symbol ? link - t.symbol->address : link;
        return t;
    }
    for (uint32_t i = 0; i < d.arenas.size(); ++i) {
        const ArenaView& arena = d.arenas[i];
        if (value >= arena.base && value - arena.base <= arena.size) {
            t.kind = Target::Kind::arena;
            t.arena = i;
            t.offset = value - arena.base;
            return t;
        }
    }
    for (uint32_t i = 0; i < d.stacks.size(); ++i) {
        const StackView& stack = d.stacks[i];
        if (value >= stack.low && value < stack.anchor) {
            t.kind = Target::Kind::stack;
            t.stack = i;
            t.offset = stack.anchor - value;
            return t;
        }
    }
    return t;
}

bool append_format(String& out, const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

bool append_format(String& out, const char* format, ...) {
    char text[512];
    va_list args;
    va_start(args, format);
    const int n = std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
    if (n < 0)
        return false;
    return out.append(
        std::string_view(text, static_cast<size_t>(n) < sizeof text ? static_cast<size_t>(n) : sizeof text - 1));
}

bool append_symbol(String& out, const SymbolTable& symbols, const Symbol& s) {
    const std::string_view name = symbols.display(s);
    if (!out.append(name))
        return false;
    const std::string_view file = symbols.file(s);
    return file.empty() || append_format(out, " (%.*s)", static_cast<int>(file.size()), file.data());
}

struct Bucket {
    uint64_t first = no_offset;
    uint64_t count = 0;
    void add(uint64_t offset, uint64_t bytes) {
        if (first == no_offset)
            first = offset;
        count += bytes;
    }
};

class Comparer {
  public:
    Comparer(const Side& a, const Side& b, CompareReport& report) : a_(a), b_(b), report_(report) {
        const DumpView& da = a.dump;
        const DumpView& db = b.dump;
        same_build_ = &a.symbols == &b.symbols || (da.build_id_size && da.build_id_size == db.build_id_size &&
                                                   std::memcmp(da.build_id, db.build_id, da.build_id_size) == 0);
        identical_ = same_build_ && da.load_bias == db.load_bias && da.arenas.size() == db.arenas.size();
        for (size_t i = 0; identical_ && i < da.arenas.size(); ++i)
            identical_ = da.arenas[i].base == db.arenas[i].base;
        identical_ = identical_ && da.stacks.size() == db.stacks.size();
        for (size_t i = 0; identical_ && i < da.stacks.size(); ++i)
            identical_ = da.stacks[i].low == db.stacks[i].low && da.stacks[i].anchor == db.stacks[i].anchor &&
                         da.stacks[i].id == db.stacks[i].id;
        // A process's image does not move, so dumps at two load biases come from two processes.
        two_processes_ = da.load_bias != db.load_bias;
        pointer_size_ = da.pointer_size;
        report.same_build = same_build_;
    }

    bool variables(const CompareOptions& options);
    bool arenas();
    bool ok() const { return ok_; }

  private:
    struct Pair {
        const Symbol* a;
        const Symbol* b;
    };

    bool same_symbol(const Symbol& x, const Symbol& y) const {
        if (same_build_)
            return x.address == y.address;
        return a_.symbols.name(x) == b_.symbols.name(y) && a_.symbols.file(x) == b_.symbols.file(y);
    }

    // Whether `other` holds the place t resolved to in `own` at another address: its image at another load bias, the
    // arena of the same index at another base, or the stack of the same thread with another anchor.
    static bool elsewhere(const Target& t, const Side& own, const Side& other) {
        switch (t.kind) {
        case Target::Kind::image: return own.dump.load_bias != other.dump.load_bias;
        case Target::Kind::arena:
            return t.arena < other.dump.arenas.size() &&
                   other.dump.arenas[t.arena].base != own.dump.arenas[t.arena].base;
        case Target::Kind::stack:
            for (size_t i = 0; i < other.dump.stacks.size(); ++i)
                if (other.dump.stacks[i].id == own.dump.stacks[t.stack].id)
                    return other.dump.stacks[i].anchor != own.dump.stacks[t.stack].anchor;
            return false;
        case Target::Kind::none: break;
        }
        return false;
    }

    bool same_target(const Target& x, const Target& y, uint64_t vx, uint64_t vy) const {
        // Equal bits from two processes that point into a place in one dump only, which the other dump holds at
        // another address, are data: the other process put that place elsewhere, so they are not its pointer there,
        // and they point at nothing it dumped. Data looks like an address by chance, as texture bytes do that one
        // run's image happens to lie under.
        const bool x_none = x.kind == Target::Kind::none, y_none = y.kind == Target::Kind::none;
        if (vx == vy && two_processes_ && x_none != y_none)
            return x_none ? elsewhere(y, b_, a_) : elsewhere(x, a_, b_);
        // Otherwise a word that points into a dump's image, arenas or game threads' stacks on one side only differs,
        // even with equal bits: a stale pointer into a freed or moved arena keeps its old value.
        if (x.kind != y.kind)
            return false;
        if (x.kind == Target::Kind::none)
            return vx == vy;
        if (x.kind == Target::Kind::arena)
            return x.arena == y.arena && x.offset == y.offset;
        // A frame's layout is the compiler's, so across two builds only the thread is compared.
        if (x.kind == Target::Kind::stack)
            return a_.dump.stacks[x.stack].id == b_.dump.stacks[y.stack].id && (!same_build_ || x.offset == y.offset);
        if (x.symbol && y.symbol)
            return x.offset == y.offset && same_symbol(*x.symbol, *y.symbol);
        return !x.symbol && !y.symbol && same_build_ && x.offset == y.offset;
    }

    uint64_t word(const Source& s, uint64_t offset) const {
        uint64_t value = 0;
        for (uint32_t i = 0; i < pointer_size_; ++i)
            value |= uint64_t{s.at(offset + i)} << (8 * i);
        return value;
    }

    // Calls diff(offset, bytes) for each differing byte, or pointer-sized word whose targets differ. `address` is
    // the run-time or link address of byte 0, for the words' alignment.
    template <class Diff>
    void region(const Source& x, const Source& y, uint64_t size, uint64_t address, Diff&& diff) const {
        if (identical_ && x.stored == y.stored && x.tail == y.tail &&
            std::memcmp(x.bytes, y.bytes, static_cast<size_t>(std::min(x.stored, size))) == 0)
            return;
        const uint64_t aligned = (pointer_size_ - address % pointer_size_) % pointer_size_;
        uint64_t offset = 0;
        while (offset < size) {
            if (offset >= aligned && (offset - aligned) % pointer_size_ == 0 && size - offset >= pointer_size_) {
                const uint64_t vx = word(x, offset), vy = word(y, offset);
                if (vx == vy && identical_) {
                    offset += pointer_size_;
                    continue;
                }
                const Target tx = resolve(a_, vx), ty = resolve(b_, vy);
                if (tx.kind != Target::Kind::none || ty.kind != Target::Kind::none) {
                    if (!same_target(tx, ty, vx, vy))
                        diff(offset, uint64_t{pointer_size_});
                    offset += pointer_size_;
                    continue;
                }
            }
            if (x.at(offset) != y.at(offset))
                diff(offset, 1);
            ++offset;
        }
    }

    void append_target(String& out, const Side& side, uint64_t value) {
        const Target t = resolve(side, value);
        if (t.kind == Target::Kind::image && t.symbol) {
            ok_ = ok_ && out.append("  -> ") && append_symbol(out, side.symbols, *t.symbol) &&
                  append_format(out, "+0x%llx", static_cast<unsigned long long>(t.offset));
        } else if (t.kind == Target::Kind::image) {
            ok_ = ok_ && append_format(out, "  -> image+0x%llx", static_cast<unsigned long long>(t.offset));
        } else if (t.kind == Target::Kind::arena) {
            ok_ = ok_ && append_format(out, "  -> arena '%s'+0x%llx", side.dump.arenas[t.arena].name,
                                       static_cast<unsigned long long>(t.offset));
        } else if (t.kind == Target::Kind::stack) {
            ok_ = ok_ && append_format(out, "  -> stack '%s'-0x%llx", side.dump.stacks[t.stack].name,
                                       static_cast<unsigned long long>(t.offset));
        }
    }

    // The bytes [start, start + length) in hex, then what they read as: an integer and a float for a whole small
    // variable, and the target of the pointer-sized word at pointer_at.
    void append_value(String& out, const Side& side, const Source& s, uint64_t start, uint64_t length, bool whole,
                      uint64_t pointer_at) {
        for (uint64_t i = 0; i < length; ++i)
            ok_ = ok_ && append_format(out, i ? " %02x" : "%02x", s.at(start + i));
        uint64_t raw = 0;
        for (uint64_t i = 0; i < length && i < 8; ++i)
            raw |= uint64_t{s.at(start + i)} << (8 * i);
        if (whole && length == 1)
            ok_ = ok_ && append_format(out, "  (%d)", static_cast<int8_t>(raw));
        else if (whole && length == 2)
            ok_ = ok_ && append_format(out, "  (%d)", static_cast<int16_t>(raw));
        if (whole && length == 4) {
            float f;
            const uint32_t bits = static_cast<uint32_t>(raw);
            std::memcpy(&f, &bits, 4);
            ok_ = ok_ && append_format(out, "  (%d, %gf)", static_cast<int32_t>(bits), static_cast<double>(f));
        } else if (whole && length == 8) {
            double d;
            std::memcpy(&d, &raw, 8);
            ok_ = ok_ && append_format(out, "  (%lld, %g)", static_cast<long long>(raw), d);
        }
        if (pointer_at != no_offset)
            append_target(out, side, word(s, pointer_at));
    }

    void add_difference(DifferenceKind kind, uint64_t offset, uint64_t size, uint64_t count, const Source* x,
                        const Source* y, uint64_t address, Difference*& out) {
        out = report_.differences.emplace_back();
        if (!out) {
            ok_ = false;
            return;
        }
        out->kind = kind;
        out->offset = offset;
        out->size = size;
        out->count = count;
        if (!x || !y)
            return;
        // A whole variable of up to 16 bytes, or 16 bytes from the word holding the first difference.
        uint64_t start = 0, length = size;
        if (size > 16) {
            start = offset - offset % pointer_size_;
            length = std::min<uint64_t>(16, size - start);
        }
        const bool whole = start == 0 && length == size;
        // The pointer-sized word holding the first difference, when it is shown whole, reads as a pointer too.
        uint64_t pointer_at = no_offset;
        const uint64_t word_start = offset - std::min(offset, (address + offset) % pointer_size_);
        if (word_start >= start && word_start + pointer_size_ <= start + length)
            pointer_at = word_start;
        append_value(out->value_a, a_, *x, start, length, whole, pointer_at);
        append_value(out->value_b, b_, *y, start, length, whole, pointer_at);
    }

    void compare_pair(const Pair& pair) {
        ++report_.variables;
        Difference* d = nullptr;
        const Symbol* named = pair.a ? pair.a : pair.b;
        const SymbolTable& symbols = pair.a ? a_.symbols : b_.symbols;
        if (!pair.a || !pair.b) {
            add_difference(pair.a ? DifferenceKind::only_a : DifferenceKind::only_b, 0, named->size, named->size,
                           nullptr, nullptr, 0, d);
        } else if (pair.a->size != pair.b->size) {
            add_difference(DifferenceKind::size, 0, pair.a->size, pair.a->size, nullptr, nullptr, 0, d);
            if (d)
                ok_ = ok_ && append_format(d->value_a, "%llu bytes", static_cast<unsigned long long>(pair.a->size)) &&
                      append_format(d->value_b, "%llu bytes", static_cast<unsigned long long>(pair.b->size));
        } else {
            const uint8_t* pa = a_.dump.image_bytes(pair.a->address, pair.a->size);
            const uint8_t* pb = b_.dump.image_bytes(pair.b->address, pair.b->size);
            if (!pa || !pb)
                return;
            const Source x{pa, pair.a->size, 0}, y{pb, pair.b->size, 0};
            Bucket bucket;
            region(x, y, pair.a->size, pair.a->address, [&](uint64_t offset, uint64_t n) { bucket.add(offset, n); });
            if (bucket.first == no_offset)
                return;
            add_difference(DifferenceKind::bytes, bucket.first, pair.a->size, bucket.count, &x, &y, pair.a->address, d);
        }
        ++report_.variables_differing;
        if (d) {
            ok_ = ok_ && append_symbol(d->name, symbols, *named);
            ok_ = ok_ && d->file.append(symbols.file(*named));
        }
    }

    void compare_arena(uint32_t index);

    const Side& a_;
    const Side& b_;
    CompareReport& report_;
    bool same_build_ = false;
    bool identical_ = false;
    bool two_processes_ = false;
    uint8_t pointer_size_ = 8;
    bool ok_ = true;
};

bool ignored(const SymbolTable& symbols, const Symbol& s, const CompareOptions& options) {
    for (uint32_t i = 0; i < options.ignore_count; ++i)
        if (glob_match(options.ignore[i], symbols.name(s)) || glob_match(options.ignore[i], symbols.display(s)))
            return true;
    return false;
}

bool collect(const SymbolTable& symbols, const CompareOptions& options, Vector<const Symbol*>& out) {
    for (const Symbol& s : symbols.symbols)
        if ((s.flags & symbol_compare) && !ignored(symbols, s, options) && !out.push_back(&s))
            return false;
    std::sort(out.begin(), out.end(), [&](const Symbol* x, const Symbol* y) {
        if (symbols.name(*x) != symbols.name(*y))
            return symbols.name(*x) < symbols.name(*y);
        if (symbols.file(*x) != symbols.file(*y))
            return symbols.file(*x) < symbols.file(*y);
        return x->address < y->address;
    });
    return true;
}

bool Comparer::variables(const CompareOptions& options) {
    Vector<const Symbol*> list_a, list_b;
    Vector<Pair> pairs;
    if (!collect(a_.symbols, options, list_a) || !collect(b_.symbols, options, list_b) ||
        !pairs.reserve(list_a.size() + list_b.size()))
        return false;
    // Variables pair up by name and file, the n-th of a name in one build with the n-th in the other.
    size_t i = 0, j = 0;
    while (i < list_a.size() || j < list_b.size()) {
        int order;
        if (i == list_a.size())
            order = 1;
        else if (j == list_b.size())
            order = -1;
        else {
            const Symbol& x = *list_a[i];
            const Symbol& y = *list_b[j];
            const std::string_view nx = a_.symbols.name(x), ny = b_.symbols.name(y);
            const std::string_view fx = a_.symbols.file(x), fy = b_.symbols.file(y);
            order = nx < ny ? -1 : nx > ny ? 1 : fx < fy ? -1 : fx > fy ? 1 : 0;
        }
        (void)pairs.push_back(Pair{order <= 0 ? list_a[i] : nullptr, order >= 0 ? list_b[j] : nullptr});
        if (order <= 0)
            ++i;
        if (order >= 0)
            ++j;
    }
    std::sort(pairs.begin(), pairs.end(), [](const Pair& x, const Pair& y) {
        const uint64_t ax = x.a ? x.a->address : no_offset, ay = y.a ? y.a->address : no_offset;
        if (ax != ay)
            return ax < ay;
        return (x.b ? x.b->address : no_offset) < (y.b ? y.b->address : no_offset);
    });
    for (const Pair& pair : pairs)
        compare_pair(pair);
    return ok_;
}

void Comparer::compare_arena(uint32_t index) {
    const DumpView& da = a_.dump;
    const DumpView& db = b_.dump;
    Difference* d = nullptr;
    if (index >= da.arenas.size() || index >= db.arenas.size()) {
        const ArenaView& arena = index < da.arenas.size() ? da.arenas[index] : db.arenas[index];
        add_difference(index < da.arenas.size() ? DifferenceKind::only_a : DifferenceKind::only_b, 0, arena.size,
                       arena.size, nullptr, nullptr, 0, d);
        ++report_.arenas_differing;
        if (d)
            ok_ = ok_ && append_format(d->name, "arena '%s'", arena.name);
        return;
    }
    const ArenaView& x = da.arenas[index];
    const ArenaView& y = db.arenas[index];
    ++report_.arenas;
    if (x.size != y.size || std::strcmp(x.name, y.name) != 0) {
        add_difference(DifferenceKind::size, 0, x.size, x.size, nullptr, nullptr, 0, d);
        ++report_.arenas_differing;
        if (d)
            ok_ = ok_ && append_format(d->name, "arena '%s'", x.name) &&
                  append_format(d->value_a, "'%s', %llu bytes", x.name, static_cast<unsigned long long>(x.size)) &&
                  append_format(d->value_b, "'%s', %llu bytes", y.name, static_cast<unsigned long long>(y.size));
        return;
    }
    bool same_heaps = x.heap_count == y.heap_count;
    for (uint32_t h = 0; same_heaps && h < x.heap_count; ++h)
        same_heaps = x.heap(h).offset == y.heap(h).offset && x.heap(h).size == y.heap(h).size;
    if (!same_heaps) {
        add_difference(DifferenceKind::layout, 0, x.size, 0, nullptr, nullptr, 0, d);
        if (d)
            ok_ = ok_ && append_format(d->name, "arena '%s'", x.name) &&
                  append_format(d->value_a, "%u heaps", x.heap_count) &&
                  append_format(d->value_b, "%u heaps", y.heap_count);
    }
    // One bucket per heap, and the last for bytes outside every heap.
    const uint32_t heaps = same_heaps ? x.heap_count : 0;
    Vector<Bucket> buckets;
    Vector<HeapRecord> records;
    if (!buckets.resize(size_t{heaps} + 1) || !records.reserve(heaps)) {
        ok_ = false;
        return;
    }
    for (uint32_t h = 0; h < heaps; ++h)
        (void)records.push_back(x.heap(h));
    const Source sx{x.bytes, x.stored, x.tail}, sy{y.bytes, y.stored, y.tail};
    region(sx, sy, x.size, x.base, [&](uint64_t offset, uint64_t n) {
        for (uint32_t h = 0; h < heaps; ++h)
            if (offset - records[h].offset < records[h].size && offset >= records[h].offset) {
                buckets[h].add(offset - records[h].offset, n);
                return;
            }
        buckets[heaps].add(offset, n);
    });
    bool differs = !same_heaps;
    for (uint32_t h = 0; h <= heaps; ++h) {
        if (buckets[h].first == no_offset)
            continue;
        differs = true;
        const uint64_t base = h < heaps ? records[h].offset : 0;
        const uint64_t size = h < heaps ? records[h].size : x.size;
        // Sources seen from the region's start, so offsets and alignment read from there.
        const Source rx{sx.bytes + std::min(base, sx.stored), sx.stored - std::min(base, sx.stored), sx.tail};
        const Source ry{sy.bytes + std::min(base, sy.stored), sy.stored - std::min(base, sy.stored), sy.tail};
        add_difference(DifferenceKind::bytes, buckets[h].first, size, buckets[h].count, &rx, &ry, x.base + base, d);
        if (d)
            ok_ = ok_ && (h < heaps ? append_format(d->name, "arena '%s' heap '%s'", x.name, records[h].name)
                                    : append_format(d->name, "arena '%s'", x.name));
    }
    if (differs)
        ++report_.arenas_differing;
}

bool Comparer::arenas() {
    const size_t count = std::max(a_.dump.arenas.size(), b_.dump.arenas.size());
    for (size_t i = 0; i < count && ok_; ++i)
        compare_arena(static_cast<uint32_t>(i));
    return ok_;
}

} // namespace

bool compare_dumps(const DumpView& a, const SymbolTable& symbols_a, const DumpView& b, const SymbolTable& symbols_b,
                   const CompareOptions& options, CompareReport& report, Error& error) {
    if (a.pointer_size != b.pointer_size) {
        error.set("the dumps have different pointer sizes: %u and %u bytes", a.pointer_size, b.pointer_size);
        return false;
    }
    report = CompareReport();
    report.tick_a = a.tick;
    report.tick_b = b.tick;
    const Side side_a{a, symbols_a}, side_b{b, symbols_b};
    Comparer comparer(side_a, side_b, report);
    if (!comparer.variables(options) || (options.arenas && !comparer.arenas())) {
        error.set("out of memory");
        return false;
    }
    return true;
}

bool format_report(const CompareReport& report, uint32_t max_listed, String& out) {
    out.clear();
    // UINT64_MAX: written before the runtime began a tick.
    auto tick = [&](char side, uint64_t t) {
        return t == UINT64_MAX ? append_format(out, "dump %c: no tick; ", side)
                               : append_format(out, "dump %c: tick %llu; ", side, static_cast<unsigned long long>(t));
    };
    bool ok = tick('A', report.tick_a) && tick('B', report.tick_b) &&
              append_format(out, "%s\n", report.same_build ? "same build" : "different builds");
    if (!report.differences.empty()) {
        const Difference& first = report.differences[0];
        ok = ok && append_format(out, "first difference: %.*s", static_cast<int>(first.name.size()),
                                 first.name.view().data());
        switch (first.kind) {
        case DifferenceKind::bytes:
            ok = ok && append_format(out, " at +0x%llx of %llu bytes\n", static_cast<unsigned long long>(first.offset),
                                     static_cast<unsigned long long>(first.size));
            break;
        case DifferenceKind::size: ok = ok && out.append(": the sizes differ\n"); break;
        case DifferenceKind::only_a: ok = ok && out.append(": only in dump A\n"); break;
        case DifferenceKind::only_b: ok = ok && out.append(": only in dump B\n"); break;
        case DifferenceKind::layout: ok = ok && out.append(": the heaps differ\n"); break;
        }
        if (!first.value_a.empty() || !first.value_b.empty())
            ok = ok && append_format(out, "  A: %.*s\n  B: %.*s\n", static_cast<int>(first.value_a.size()),
                                     first.value_a.view().data(), static_cast<int>(first.value_b.size()),
                                     first.value_b.view().data());
        ok = ok && out.append("differences:\n");
        uint32_t listed = 0;
        for (const Difference& d : report.differences) {
            if (listed == max_listed) {
                ok = ok && append_format(out, "  ...and %llu more\n",
                                         static_cast<unsigned long long>(report.differences.size() - listed));
                break;
            }
            ++listed;
            ok = ok && append_format(out, "  %.*s", static_cast<int>(d.name.size()), d.name.view().data());
            if (d.kind == DifferenceKind::bytes)
                ok = ok && append_format(
                               out, " +0x%llx: %llu of %llu bytes differ\n", static_cast<unsigned long long>(d.offset),
                               static_cast<unsigned long long>(d.count), static_cast<unsigned long long>(d.size));
            else if (d.kind == DifferenceKind::size)
                ok = ok && out.append(": the sizes differ\n");
            else if (d.kind == DifferenceKind::layout)
                ok = ok && out.append(": the heaps differ\n");
            else
                ok = ok && append_format(out, ": only in dump %c\n", d.kind == DifferenceKind::only_a ? 'A' : 'B');
        }
    }
    ok = ok && append_format(out, "summary: %llu of %llu variables differ; %u of %u arenas differ\n",
                             static_cast<unsigned long long>(report.variables_differing),
                             static_cast<unsigned long long>(report.variables), report.arenas_differing, report.arenas);
    return ok;
}

} // namespace sonar::dump
