// SPDX-License-Identifier: GPL-3.0-or-later
#include "sonar/fmt/prs/prs.h"

#include <sonar/alloc.h>

#include <cstring>

namespace {

// The commands' limits, from the console's decoder.
constexpr size_t kShortMaxDistance = 256;
constexpr size_t kShortMinLength = 2;
constexpr size_t kShortMaxLength = 5;
constexpr size_t kLongMaxDistance = 8192;
constexpr size_t kLongMinLength = 3;
constexpr size_t kLongMaxLength = 9;
// An extended copy 8192 back would be the end marker's two zero bytes.
constexpr size_t kExtendedMaxDistance = kLongMaxDistance - 1;
constexpr size_t kExtendedMaxLength = 256;

// Reads a stream's control bits and bytes in the console decoder's order.
struct Reader {
    const uint8_t* data;
    size_t size;
    size_t pos = 0;
    unsigned bits = 0;
    unsigned left = 0;

    bool bit(unsigned& out) {
        if (left == 0) {
            if (pos == size)
                return false;
            bits = data[pos++];
            left = 8;
        }
        out = bits & 1u;
        bits >>= 1;
        --left;
        return true;
    }
    bool byte(unsigned& out) {
        if (pos == size)
            return false;
        out = data[pos++];
        return true;
    }
};

// Decodes the stream into `out`, or only counts its output when out is NULL.
sl_prs_result run(const uint8_t* stream, size_t size, uint8_t* out, size_t capacity, size_t& decoded, size_t& used) {
    Reader r{stream, size};
    size_t n = 0;
    for (;;) {
        unsigned b = 0;
        if (!r.bit(b))
            return SL_PRS_TRUNCATED;
        if (b) {
            unsigned literal = 0;
            if (!r.byte(literal))
                return SL_PRS_TRUNCATED;
            if (n == capacity)
                return SL_PRS_BUFFER_TOO_SMALL;
            if (out)
                out[n] = static_cast<uint8_t>(literal);
            ++n;
            continue;
        }
        size_t distance = 0;
        size_t length = 0;
        if (!r.bit(b))
            return SL_PRS_TRUNCATED;
        if (b) {
            unsigned low = 0;
            unsigned high = 0;
            if (!r.byte(low) || !r.byte(high))
                return SL_PRS_TRUNCATED;
            const unsigned word = high << 8 | low;
            if (word == 0)
                break;
            distance = kLongMaxDistance - (word >> 3);
            length = word & 7u;
            if (length != 0) {
                length += 2;
            } else {
                unsigned extended = 0;
                if (!r.byte(extended))
                    return SL_PRS_TRUNCATED;
                length = size_t{extended} + 1;
            }
        } else {
            unsigned high = 0;
            unsigned low = 0;
            unsigned back = 0;
            if (!r.bit(high) || !r.bit(low) || !r.byte(back))
                return SL_PRS_TRUNCATED;
            length = (high << 1 | low) + kShortMinLength;
            distance = kShortMaxDistance - back;
        }
        if (distance > n)
            return SL_PRS_BAD_COPY;
        if (length > capacity - n)
            return SL_PRS_BUFFER_TOO_SMALL;
        if (out) {
            uint8_t* to = out + n;
            const uint8_t* from = to - distance;
            if (distance >= length) {
                std::memcpy(to, from, length);
            } else {
                // An overlapping copy repeats the bytes it has just written.
                for (size_t i = 0; i < length; ++i)
                    to[i] = from[i];
            }
        }
        n += length;
    }
    decoded = n;
    used = r.pos;
    return SL_PRS_OK;
}

// Writes control bits and bytes so that Reader reads them back in order: a control byte is reserved where the
// decoder will want its first bit.
struct Writer {
    uint8_t* out;
    size_t capacity;
    size_t pos = 0;
    size_t control = 0;
    unsigned used = 8;
    bool full = false;

    void bit(unsigned b) {
        if (used == 8) {
            if (pos == capacity) {
                full = true;
                return;
            }
            control = pos++;
            out[control] = 0;
            used = 0;
        }
        out[control] = static_cast<uint8_t>(out[control] | b << used);
        ++used;
    }
    void byte(size_t b) {
        if (pos == capacity) {
            full = true;
            return;
        }
        out[pos++] = static_cast<uint8_t>(b);
    }

    void literal(uint8_t b) {
        bit(1);
        byte(b);
    }
    void copy(size_t length, size_t distance) {
        bit(0);
        if (length <= kShortMaxLength && distance <= kShortMaxDistance) {
            bit(0);
            bit(static_cast<unsigned>((length - kShortMinLength) >> 1));
            bit(static_cast<unsigned>((length - kShortMinLength) & 1));
            byte(kShortMaxDistance - distance);
            return;
        }
        bit(1);
        const size_t word = (kLongMaxDistance - distance) << 3 | (length <= kLongMaxLength ? length - 2 : 0);
        byte(word & 0xff);
        byte(word >> 8);
        if (length > kLongMaxLength)
            byte(length - 1);
    }
    void end() {
        bit(0);
        bit(1);
        byte(0);
        byte(0);
    }
};

// The bits a command saves over writing its bytes as literals, 9 bits each.
constexpr long kLiteralBits = 9;
constexpr long kShortBits = 12;
constexpr long kLongBits = 18;
constexpr long kExtendedBits = 26;

struct Match {
    long savings = 0;
    size_t length = 0;
    size_t distance = 0;
};

constexpr unsigned kHashBits = 15;
constexpr size_t kHashSize = size_t{1} << kHashBits;
constexpr size_t kWindowMask = kLongMaxDistance - 1;
constexpr size_t kPairSize = size_t{1} << 16;
constexpr size_t kChainLimit = 256;
constexpr size_t kNone = SIZE_MAX;

// Finds copies among earlier positions. Each position is added after it has been searched, so a search sees only the
// positions before it, and the window's ring of chain links holds every one of them within 8192 back.
class Finder {
  public:
    // The tables: the 3-byte hash's heads, its chain links for the window's positions, and each 2-byte pair's last
    // position.
    static constexpr size_t kTableCount = kHashSize + kLongMaxDistance + kPairSize;
    static constexpr size_t kBytes = kTableCount * sizeof(size_t);

    Finder(const uint8_t* data, size_t size, size_t* tables) : data_(data), size_(size), tables_(tables) {
        for (size_t i = 0; i < kTableCount; ++i)
            tables_[i] = kNone;
    }

    void add(size_t pos) {
        if (pos + 1 >= size_)
            return;
        pairs()[pair(pos)] = pos;
        if (pos + 2 >= size_)
            return;
        size_t& head = heads()[hash(pos)];
        links()[pos & kWindowMask] = head;
        head = pos;
    }

    Match find(size_t pos) const {
        Match best;
        const size_t remaining = size_ - pos;
        if (remaining < kShortMinLength)
            return best;
        const size_t limit = remaining < kExtendedMaxLength ? remaining : kExtendedMaxLength;
        const size_t nearest = pairs()[pair(pos)];
        if (nearest != kNone && pos - nearest <= kShortMaxDistance)
            consider(best, pos - nearest, length(nearest, pos, limit));
        if (remaining < kLongMinLength)
            return best;
        size_t candidate = heads()[hash(pos)];
        for (size_t step = 0; step < kChainLimit && candidate != kNone; ++step) {
            const size_t distance = pos - candidate;
            if (distance > kLongMaxDistance)
                break;
            if (data_[candidate] == data_[pos] && data_[candidate + 1] == data_[pos + 1] &&
                data_[candidate + 2] == data_[pos + 2]) {
                const size_t found = length(candidate, pos, limit);
                consider(best, distance, found);
                if (found == limit && distance <= kExtendedMaxDistance)
                    break;
            }
            const size_t next = links()[candidate & kWindowMask];
            if (next == kNone || next >= candidate)
                break;
            candidate = next;
        }
        return best;
    }

  private:
    size_t* heads() const { return tables_; }
    size_t* links() const { return tables_ + kHashSize; }
    size_t* pairs() const { return tables_ + kHashSize + kLongMaxDistance; }

    size_t pair(size_t pos) const { return size_t{data_[pos]} | size_t{data_[pos + 1]} << 8; }
    size_t hash(size_t pos) const {
        const uint32_t key = uint32_t{data_[pos]} << 16 | uint32_t{data_[pos + 1]} << 8 | data_[pos + 2];
        return (key * 2654435761u) >> (32 - kHashBits);
    }
    size_t length(size_t from, size_t pos, size_t limit) const {
        size_t n = 0;
        while (n < limit && data_[from + n] == data_[pos + n])
            ++n;
        return n;
    }

    // Offers the best command for `found` bytes `distance` back, each of the forms that can carry it.
    static void consider(Match& best, size_t distance, size_t found) {
        if (distance <= kShortMaxDistance && found >= kShortMinLength) {
            const size_t n = found < kShortMaxLength ? found : kShortMaxLength;
            offer(best, static_cast<long>(n) * kLiteralBits - kShortBits, n, distance);
        }
        if (found >= kLongMinLength) {
            size_t n = found;
            if (n > kLongMaxLength && distance > kExtendedMaxDistance)
                n = kLongMaxLength;
            offer(best, static_cast<long>(n) * kLiteralBits - (n <= kLongMaxLength ? kLongBits : kExtendedBits), n,
                  distance);
        }
    }
    static void offer(Match& best, long savings, size_t n, size_t distance) {
        if (savings > best.savings)
            best = Match{savings, n, distance};
    }

    const uint8_t* data_;
    size_t size_;
    size_t* tables_;
};

} // namespace

extern "C" {

sl_prs_result sl_prs_decoded_size(const void* stream, size_t size, size_t* decoded_size, size_t* stream_size) {
    if ((!stream && size != 0) || !decoded_size)
        return SL_PRS_INVALID_ARGUMENT;
    size_t decoded = 0;
    size_t used = 0;
    const sl_prs_result r = run(static_cast<const uint8_t*>(stream), size, nullptr, SIZE_MAX, decoded, used);
    if (r != SL_PRS_OK)
        return r;
    *decoded_size = decoded;
    if (stream_size)
        *stream_size = used;
    return SL_PRS_OK;
}

sl_prs_result sl_prs_decode(const void* stream, size_t size, void* out, size_t capacity, size_t* decoded_size) {
    if ((!stream && size != 0) || (!out && capacity != 0))
        return SL_PRS_INVALID_ARGUMENT;
    size_t decoded = 0;
    size_t used = 0;
    const sl_prs_result r =
        run(static_cast<const uint8_t*>(stream), size, static_cast<uint8_t*>(out), capacity, decoded, used);
    if (r == SL_PRS_OK && decoded_size)
        *decoded_size = decoded;
    return r;
}

size_t sl_prs_encode_bound(size_t size) {
    if (size > SIZE_MAX - 2)
        return SIZE_MAX;
    const size_t commands = size + 2;
    const size_t control = commands / 8 + (commands % 8 != 0);
    return commands > SIZE_MAX - control ? SIZE_MAX : commands + control;
}

sl_prs_result sl_prs_encode(const void* data, size_t size, void* out, size_t capacity, size_t* encoded_size) {
    if ((!data && size != 0) || (!out && capacity != 0) || !encoded_size)
        return SL_PRS_INVALID_ARGUMENT;
    const auto* in = static_cast<const uint8_t*>(data);
    Writer w{static_cast<uint8_t*>(out), capacity};
    // Too few bytes for a copy: no tables.
    if (size <= kShortMinLength) {
        for (size_t i = 0; i < size; ++i)
            w.literal(in[i]);
    } else {
        auto* tables = static_cast<size_t*>(sl_mem_alloc(Finder::kBytes, alignof(size_t)));
        if (!tables)
            return SL_PRS_OUT_OF_MEMORY;
        Finder finder(in, size, tables);
        size_t pos = 0;
        Match match = finder.find(pos);
        while (pos < size && !w.full) {
            if (match.savings <= 0) {
                w.literal(in[pos]);
                finder.add(pos++);
                if (pos < size)
                    match = finder.find(pos);
                continue;
            }
            // Look one byte ahead: a literal and then a better copy beats this copy.
            finder.add(pos);
            if (match.length < kExtendedMaxLength && pos + 1 < size) {
                const Match next = finder.find(pos + 1);
                if (next.savings > match.savings) {
                    w.literal(in[pos++]);
                    match = next;
                    continue;
                }
            }
            w.copy(match.length, match.distance);
            for (size_t i = 1; i < match.length; ++i)
                finder.add(pos + i);
            pos += match.length;
            if (pos < size)
                match = finder.find(pos);
        }
        sl_mem_free(tables, Finder::kBytes, alignof(size_t));
    }
    w.end();
    if (w.full)
        return SL_PRS_BUFFER_TOO_SMALL;
    *encoded_size = w.pos;
    return SL_PRS_OK;
}

const char* sl_prs_result_string(sl_prs_result result) {
    switch (result) {
    case SL_PRS_OK: return "ok";
    case SL_PRS_TRUNCATED: return "the stream ends before its end marker";
    case SL_PRS_BAD_COPY: return "a copy reaches back before the output's first byte";
    case SL_PRS_BUFFER_TOO_SMALL: return "the output does not fit in the buffer";
    case SL_PRS_OUT_OF_MEMORY: return "out of memory";
    case SL_PRS_INVALID_ARGUMENT: return "invalid argument";
    }
    return "unknown result";
}

} // extern "C"
