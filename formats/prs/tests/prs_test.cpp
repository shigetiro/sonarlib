// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/fmt/prs/prs.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_prs_c(void);

namespace {

using Bytes = std::vector<uint8_t>;

// Builds a stream command by command, with the control bits laid out as the console's decoder reads them. It is
// checked against hand-assembled bytes, so the decoder's tests do not rest on the encoder.
class Stream {
  public:
    Stream& literal(uint8_t b) {
        bit(1);
        bytes_.push_back(b);
        return *this;
    }
    Stream& literals(const Bytes& data) {
        for (const uint8_t b : data)
            literal(b);
        return *this;
    }
    Stream& short_copy(unsigned length, unsigned distance) {
        bit(0);
        bit(0);
        bit((length - 2) >> 1);
        bit((length - 2) & 1);
        bytes_.push_back(static_cast<uint8_t>(256 - distance));
        return *this;
    }
    Stream& long_copy(unsigned length, unsigned distance) {
        bit(0);
        bit(1);
        word((8192 - distance) << 3 | (length - 2));
        return *this;
    }
    Stream& extended_copy(unsigned length, unsigned distance) {
        bit(0);
        bit(1);
        word((8192 - distance) << 3);
        bytes_.push_back(static_cast<uint8_t>(length - 1));
        return *this;
    }
    Stream& end() {
        bit(0);
        bit(1);
        word(0);
        return *this;
    }
    const Bytes& bytes() const { return bytes_; }

  private:
    void bit(unsigned b) {
        if (used_ == 8) {
            control_ = bytes_.size();
            bytes_.push_back(0);
            used_ = 0;
        }
        bytes_[control_] = static_cast<uint8_t>(bytes_[control_] | b << used_);
        ++used_;
    }
    void word(unsigned w) {
        bytes_.push_back(static_cast<uint8_t>(w & 0xff));
        bytes_.push_back(static_cast<uint8_t>(w >> 8));
    }

    Bytes bytes_;
    size_t control_ = 0;
    unsigned used_ = 8;
};

// What a copy appends, the slow way.
void copy_into(Bytes& out, size_t length, size_t distance) {
    for (size_t i = 0; i < length; ++i)
        out.push_back(out[out.size() - distance]);
}

Bytes bytes_of(const std::string& s) { return Bytes(s.begin(), s.end()); }

Bytes random_bytes(size_t size, uint32_t seed) {
    Bytes out(size);
    for (uint8_t& b : out) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        b = static_cast<uint8_t>(seed >> 24);
    }
    return out;
}

// Decodes a stream both ways, which must agree, and returns its output.
Bytes decoded(const Bytes& stream) {
    size_t size = 0;
    size_t used = 0;
    REQUIRE_EQ(sl_prs_decoded_size(stream.data(), stream.size(), &size, &used), SL_PRS_OK);
    CHECK_EQ(used, stream.size());
    Bytes out(size);
    size_t written = 0;
    REQUIRE_EQ(sl_prs_decode(stream.data(), stream.size(), out.data(), out.size(), &written), SL_PRS_OK);
    CHECK_EQ(written, size);
    return out;
}

// The result of decoding a stream that fails, the same both ways, and leaving the out-parameters alone.
sl_prs_result failure(const Bytes& stream) {
    size_t size = 77;
    size_t used = 77;
    const sl_prs_result counted = sl_prs_decoded_size(stream.data(), stream.size(), &size, &used);
    CHECK(counted != SL_PRS_OK);
    CHECK_EQ(size, size_t{77});
    CHECK_EQ(used, size_t{77});
    Bytes out(1 << 16);
    size_t written = 77;
    CHECK_EQ(sl_prs_decode(stream.data(), stream.size(), out.data(), out.size(), &written), counted);
    CHECK_EQ(written, size_t{77});
    return counted;
}

Bytes encoded(const Bytes& data) {
    Bytes out(sl_prs_encode_bound(data.size()));
    size_t size = 0;
    REQUIRE_EQ(sl_prs_encode(data.data(), data.size(), out.data(), out.size(), &size), SL_PRS_OK);
    out.resize(size);
    return out;
}

// Encodes data, checks that it decodes back, and returns the stream.
Bytes round_trip(const Bytes& data) {
    const Bytes stream = encoded(data);
    CHECK(stream.size() <= sl_prs_encode_bound(data.size()));
    CHECK(decoded(stream) == data);
    return stream;
}

} // namespace

TEST_CASE("hand-assembled streams pin the layout") {
    // An end marker alone: control bits 0 1, then two zero bytes.
    const Bytes empty{0x02, 0x00, 0x00};
    CHECK(decoded(empty).empty());
    CHECK(Stream().end().bytes() == empty);

    // Two literals: bits 1 1, then the end's 0 1, all in one control byte read before the literals.
    const Bytes two{0x0b, 'A', 'B', 0x00, 0x00};
    CHECK(decoded(two) == bytes_of("AB"));
    CHECK(Stream().literal('A').literal('B').end().bytes() == two);

    // A short copy of 5 from 2 back: bits 0 0 1 1, then 256 - 2.
    const Bytes short_copy{0xb3, 'a', 'b', 0xfe, 0x00, 0x00};
    CHECK(decoded(short_copy) == bytes_of("abababa"));
    CHECK(Stream().literal('a').literal('b').short_copy(5, 2).end().bytes() == short_copy);

    // A long copy of 3 from 3 back: bits 0 1, then (8192 - 3) << 3 | (3 - 2), low byte first.
    const Bytes long_copy{0x57, 'x', 'y', 'z', 0xe9, 0xff, 0x00, 0x00};
    CHECK(decoded(long_copy) == bytes_of("xyzxyz"));
    CHECK(Stream().literals(bytes_of("xyz")).long_copy(3, 3).end().bytes() == long_copy);

    // An extended copy of 12 from 1 back: a long copy's word with a size of 0, then 12 - 1.
    const Bytes extended{0x15, 'q', 0xf8, 0xff, 0x0b, 0x00, 0x00};
    CHECK(decoded(extended) == Bytes(13, 'q'));
    CHECK(Stream().literal('q').extended_copy(12, 1).end().bytes() == extended);

    // A ninth control bit is read from a second control byte, placed where the decoder first wants it.
    const Bytes nine{0xff, 1, 2, 3, 4, 5, 6, 7, 8, 0x05, 9, 0x00, 0x00};
    CHECK(decoded(nine) == (Bytes{1, 2, 3, 4, 5, 6, 7, 8, 9}));
    CHECK(Stream().literals({1, 2, 3, 4, 5, 6, 7, 8, 9}).end().bytes() == nine);
}

TEST_CASE("every copy form reaches its lengths and distances") {
    struct Case {
        char form;
        unsigned length;
        unsigned distance;
    };
    const Case cases[] = {
        {'s', 2, 1},    {'s', 5, 1},      {'s', 2, 256},   {'s', 5, 256},    {'l', 3, 1},  {'l', 9, 1},
        {'l', 3, 8192}, {'l', 9, 8192},   {'l', 6, 4096},  {'e', 1, 1},      {'e', 10, 1}, {'e', 256, 1},
        {'e', 1, 8191}, {'e', 256, 8191}, {'e', 100, 300}, {'e', 255, 8000},
    };
    const Bytes prefix = random_bytes(8192, 0x1234567u);
    for (const Case& c : cases) {
        Stream stream;
        stream.literals(prefix);
        if (c.form == 's')
            stream.short_copy(c.length, c.distance);
        else if (c.form == 'l')
            stream.long_copy(c.length, c.distance);
        else
            stream.extended_copy(c.length, c.distance);
        stream.end();
        Bytes expected = prefix;
        copy_into(expected, c.length, c.distance);
        CHECK(decoded(stream.bytes()) == expected);
    }
}

TEST_CASE("an overlapping copy repeats the bytes it writes") {
    Stream stream;
    stream.literals(bytes_of("ab")).long_copy(9, 2).short_copy(4, 1).extended_copy(200, 3).end();
    Bytes expected = bytes_of("ab");
    copy_into(expected, 9, 2);
    CHECK(expected == bytes_of("abababababa"));
    copy_into(expected, 4, 1);
    copy_into(expected, 200, 3);
    CHECK(decoded(stream.bytes()) == expected);
    // A copy may read from the output's first byte.
    CHECK(decoded(Stream().literal('z').short_copy(3, 1).end().bytes()) == bytes_of("zzzz"));
}

TEST_CASE("a stream ends at its marker, before any padding") {
    Bytes stream = Stream().literals(bytes_of("pad")).end().bytes();
    const size_t length = stream.size();
    stream.insert(stream.end(), {0xaa, 0xbb, 0x00, 0x00, 0xff});
    size_t size = 0;
    size_t used = 0;
    REQUIRE_EQ(sl_prs_decoded_size(stream.data(), stream.size(), &size, &used), SL_PRS_OK);
    CHECK_EQ(size, size_t{3});
    CHECK_EQ(used, length);
    CHECK_EQ(sl_prs_decoded_size(stream.data(), stream.size(), &size, nullptr), SL_PRS_OK);
    char out[3] = {};
    CHECK_EQ(sl_prs_decode(stream.data(), stream.size(), out, sizeof out, nullptr), SL_PRS_OK);
    CHECK(std::memcmp(out, "pad", 3) == 0);
}

TEST_CASE("a stream cut short is truncated wherever it is cut") {
    Stream stream;
    stream.literals(bytes_of("cut here")).short_copy(3, 4).long_copy(7, 8).extended_copy(40, 5).literal('!').end();
    const Bytes whole = stream.bytes();
    REQUIRE(!decoded(whole).empty());
    for (size_t size = 0; size < whole.size(); ++size)
        CHECK_EQ(failure(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(size))), SL_PRS_TRUNCATED);
    size_t decoded_size = 0;
    CHECK_EQ(sl_prs_decoded_size(nullptr, 0, &decoded_size, nullptr), SL_PRS_TRUNCATED);
}

TEST_CASE("a copy from before the output's start is refused") {
    CHECK_EQ(failure(Stream().short_copy(2, 1).end().bytes()), SL_PRS_BAD_COPY);
    CHECK_EQ(failure(Stream().literals(bytes_of("ab")).long_copy(3, 3).end().bytes()), SL_PRS_BAD_COPY);
    // The farthest forms, each reaching one byte before the output's start.
    CHECK_EQ(failure(Stream().literals(random_bytes(8191, 9)).long_copy(3, 8192).end().bytes()), SL_PRS_BAD_COPY);
    CHECK_EQ(failure(Stream().literals(random_bytes(8190, 9)).extended_copy(10, 8191).end().bytes()), SL_PRS_BAD_COPY);
    CHECK_EQ(decoded(Stream().literals(bytes_of("ab")).long_copy(3, 2).end().bytes()), bytes_of("ababa"));
}

TEST_CASE("an output too large for the buffer stops before the command that overflows") {
    const Bytes stream = Stream().literals(bytes_of("abc")).long_copy(6, 3).literal('d').end().bytes();
    REQUIRE_EQ(decoded(stream), bytes_of("abcabcabcd"));
    for (size_t capacity = 0; capacity < 10; ++capacity) {
        Bytes out(10, 0xcc);
        size_t written = 77;
        CHECK_EQ(sl_prs_decode(stream.data(), stream.size(), out.data(), capacity, &written), SL_PRS_BUFFER_TOO_SMALL);
        CHECK_EQ(written, size_t{77});
        // The commands that fit wrote their bytes, and nothing else changed.
        const size_t fitted = capacity < 3 ? capacity : capacity < 9 ? 3 : 9;
        Bytes expected = bytes_of("abcabcabcd");
        expected.resize(fitted);
        expected.resize(10, 0xcc);
        CHECK(out == expected);
    }
    size_t written = 0;
    CHECK_EQ(sl_prs_decode(stream.data(), stream.size(), nullptr, 0, &written), SL_PRS_BUFFER_TOO_SMALL);
    const Bytes empty = Stream().end().bytes();
    CHECK_EQ(sl_prs_decode(empty.data(), empty.size(), nullptr, 0, &written), SL_PRS_OK);
    CHECK_EQ(written, size_t{0});
}

TEST_CASE("PRS calls refuse NULL buffers with sizes and missing out-parameters") {
    const Bytes stream = Stream().literal('x').end().bytes();
    uint8_t out[4] = {};
    size_t size = 77;
    CHECK_EQ(sl_prs_decoded_size(nullptr, 1, &size, nullptr), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(sl_prs_decoded_size(stream.data(), stream.size(), nullptr, &size), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(sl_prs_decode(nullptr, 1, out, sizeof out, &size), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(sl_prs_decode(stream.data(), stream.size(), nullptr, 1, &size), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(sl_prs_encode(nullptr, 1, out, sizeof out, &size), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(sl_prs_encode(out, 1, nullptr, 1, &size), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(sl_prs_encode(out, 1, out, sizeof out, nullptr), SL_PRS_INVALID_ARGUMENT);
    CHECK_EQ(size, size_t{77});
}

TEST_CASE("the encode bound is a stream of literals") {
    CHECK_EQ(sl_prs_encode_bound(0), size_t{3});
    CHECK_EQ(sl_prs_encode_bound(1), size_t{4});
    CHECK_EQ(sl_prs_encode_bound(6), size_t{9});
    CHECK_EQ(sl_prs_encode_bound(7), size_t{11});
    CHECK_EQ(sl_prs_encode_bound(SIZE_MAX - 2), SIZE_MAX);
    CHECK_EQ(sl_prs_encode_bound(SIZE_MAX), SIZE_MAX);
    // Bytes with no pair repeated leave nothing to copy, and fill the bound exactly.
    Bytes distinct(256);
    for (size_t i = 0; i < distinct.size(); ++i)
        distinct[i] = static_cast<uint8_t>(i);
    CHECK_EQ(round_trip(distinct).size(), sl_prs_encode_bound(distinct.size()));
    CHECK_EQ(round_trip({}), Stream().end().bytes());
}

TEST_CASE("encoding round-trips and compresses") {
    // The encoder's choice for a small input, which the console reads as a hand-assembled stream above.
    CHECK_EQ(encoded(bytes_of("abababa")), (Bytes{0xb3, 'a', 'b', 0xfe, 0x00, 0x00}));

    CHECK(round_trip({7}).size() == sl_prs_encode_bound(1));
    round_trip({7, 7});
    round_trip(bytes_of("aaa"));
    round_trip(bytes_of("abcab"));

    const Bytes zeros(100000, 0);
    CHECK(round_trip(zeros).size() < 1700);

    std::string prose;
    for (int i = 0; i < 400; ++i)
        prose += "Line " + std::to_string(i * 37 % 101) + ": the ship's log repeats itself, more or less.\n";
    const Bytes text = bytes_of(prose);
    CHECK(round_trip(text).size() < text.size() / 4);

    const Bytes noise = random_bytes(70000, 0xdeadbeefu);
    round_trip(noise);

    // Repeats exactly 8192 back reach only through long copies of up to 9; one byte further, nothing reaches.
    const Bytes block = random_bytes(8192, 42);
    Bytes far = block;
    far.insert(far.end(), block.begin(), block.end());
    far.insert(far.end(), block.begin(), block.end());
    CHECK(round_trip(far).size() < far.size() * 3 / 4);
    Bytes beyond = random_bytes(8193, 43);
    const Bytes again = beyond;
    beyond.insert(beyond.end(), again.begin(), again.end());
    CHECK(round_trip(beyond).size() > beyond.size());

    Bytes saw(300000);
    for (size_t i = 0; i < saw.size(); ++i)
        saw[i] = static_cast<uint8_t>(i);
    // 256 literals, then 1,171 extended copies 256 back and the end: 3,771 bytes and 2,600 control bits.
    CHECK_EQ(round_trip(saw).size(), size_t{4096});

    // A large mix of noise, runs and copies from near and far.
    Bytes mix;
    uint32_t seed = 99;
    while (mix.size() < 1536 * 1024) {
        seed = seed * 1103515245u + 12345u;
        const size_t length = 1 + (seed >> 16) % 600;
        switch ((seed >> 8) % 4) {
        case 0: {
            const Bytes chunk = random_bytes(length, seed);
            mix.insert(mix.end(), chunk.begin(), chunk.end());
            break;
        }
        case 1: mix.insert(mix.end(), length, static_cast<uint8_t>(seed)); break;
        default:
            if (!mix.empty())
                copy_into(mix, length, 1 + (seed >> 3) % (mix.size() < 9000 ? mix.size() : 9000));
            break;
        }
    }
    const Bytes stream = round_trip(mix);
    CHECK(stream.size() < mix.size() * 2 / 3);
    CHECK(encoded(mix) == stream);
}

TEST_CASE("encoding into too small a buffer is refused") {
    const Bytes data = bytes_of("refuse refuse refuse");
    const Bytes stream = encoded(data);
    Bytes out(stream.size());
    size_t size = 77;
    CHECK_EQ(sl_prs_encode(data.data(), data.size(), out.data(), out.size() - 1, &size), SL_PRS_BUFFER_TOO_SMALL);
    CHECK_EQ(size, size_t{77});
    CHECK_EQ(sl_prs_encode(data.data(), data.size(), nullptr, 0, &size), SL_PRS_BUFFER_TOO_SMALL);
    CHECK_EQ(sl_prs_encode(nullptr, 0, nullptr, 0, &size), SL_PRS_BUFFER_TOO_SMALL);
    CHECK_EQ(sl_prs_encode(data.data(), data.size(), out.data(), out.size(), &size), SL_PRS_OK);
    CHECK_EQ(size, stream.size());
    CHECK(out == stream);
}

TEST_CASE("decoding allocates nothing, and encoding frees its tables") {
    const Bytes data = random_bytes(5000, 5);
    const Bytes stream = encoded(data);
    Bytes out(data.size());
    const uint64_t live = sl_mem_stats().bytes_live;
    sl_mem_thread_reset();
    size_t size = 0;
    REQUIRE_EQ(sl_prs_decoded_size(stream.data(), stream.size(), &size, nullptr), SL_PRS_OK);
    REQUIRE_EQ(sl_prs_decode(stream.data(), stream.size(), out.data(), out.size(), &size), SL_PRS_OK);
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{0});
    Bytes again(stream.size());
    REQUIRE_EQ(sl_prs_encode(data.data(), data.size(), again.data(), again.size(), &size), SL_PRS_OK);
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{1});
    REQUIRE_EQ(sl_prs_encode(data.data(), 2, again.data(), again.size(), &size), SL_PRS_OK);
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{1});
    CHECK_EQ(sl_mem_stats().bytes_live, live);
}

TEST_CASE("PRS results have descriptions") {
    for (int r = SL_PRS_OK; r <= SL_PRS_INVALID_ARGUMENT; ++r)
        CHECK(std::strcmp(sl_prs_result_string(static_cast<sl_prs_result>(r)), "unknown result") != 0);
    CHECK(std::strcmp(sl_prs_result_string(static_cast<sl_prs_result>(SL_PRS_INVALID_ARGUMENT + 1)),
                      "unknown result") == 0);
}

TEST_CASE("prs.h compiles as C") { CHECK_EQ(sl_test_prs_c(), 0); }
