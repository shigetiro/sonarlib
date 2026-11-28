// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/fmt/afs/afs.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

extern "C" int sl_test_afs_c(void);

namespace {

using Bytes = std::vector<uint8_t>;

void put32(Bytes& b, size_t at, uint32_t v) {
    for (size_t i = 0; i < 4; ++i)
        b[at + i] = static_cast<uint8_t>(v >> (8 * i));
}

void put16(Bytes& b, size_t at, uint16_t v) {
    b[at] = static_cast<uint8_t>(v);
    b[at + 1] = static_cast<uint8_t>(v >> 8);
}

Bytes bytes_of(const std::string& s) { return Bytes(s.begin(), s.end()); }

// An archive laid out by hand as the disc's tools lay them out, so the reader's tests do not rest on the writer: the
// members packed from data_start, then, with names, the name table at the next sector, each record's time
// {1985, 7, 21, 18, 32, i} and its size, and its offset and size where `where` says.
Bytes by_hand(const std::vector<Bytes>& members, uint32_t data_start, const std::vector<std::string>* names = nullptr,
              sl_afs_names where = SL_AFS_NAMES_AFTER_TABLE) {
    std::vector<uint32_t> offsets;
    uint32_t at = data_start;
    for (const Bytes& m : members) {
        offsets.push_back(at);
        at = (at + static_cast<uint32_t>(m.size()) + 0x7FF) & ~0x7FFu;
    }
    const uint32_t names_at = at;
    if (names)
        at += 0x30 * static_cast<uint32_t>(members.size());
    Bytes b((at + 0x7FF) & ~0x7FFu, 0);
    std::memcpy(b.data(), "AFS", 4);
    put32(b, 4, static_cast<uint32_t>(members.size()));
    for (size_t i = 0; i < members.size(); ++i) {
        put32(b, 8 + 8 * i, offsets[i]);
        put32(b, 12 + 8 * i, static_cast<uint32_t>(members[i].size()));
        std::memcpy(b.data() + offsets[i], members[i].data(), members[i].size());
    }
    if (names) {
        const size_t pair = where == SL_AFS_NAMES_BEFORE_MEMBERS ? data_start - 8 : 8 + 8 * members.size();
        put32(b, pair, names_at);
        put32(b, pair + 4, 0x30 * static_cast<uint32_t>(members.size()));
        for (size_t i = 0; i < members.size(); ++i) {
            const size_t r = names_at + 0x30 * i;
            std::memcpy(b.data() + r, (*names)[i].data(), (*names)[i].size());
            const uint16_t time[6] = {1985, 7, 21, 18, 32, static_cast<uint16_t>(i)};
            for (size_t t = 0; t < 6; ++t)
                put16(b, r + 32 + 2 * t, time[t]);
            put32(b, r + 44, static_cast<uint32_t>(members[i].size()));
        }
    }
    return b;
}

sl_afs_archive read_ok(const Bytes& b) {
    sl_afs_archive a{};
    REQUIRE_EQ(sl_afs_read(b.data(), b.size(), &a), SL_AFS_OK);
    return a;
}

Bytes member_of(const Bytes& b, const sl_afs_archive& a, uint32_t i) {
    sl_afs_member m{};
    REQUIRE_EQ(sl_afs_get_member(b.data(), &a, i, &m), SL_AFS_OK);
    return Bytes(b.begin() + m.offset, b.begin() + m.offset + m.size);
}

// Writes the archive sl_afs_read found in b again from its members, names, their place and first member's offset.
Bytes written_again(const Bytes& b) {
    const sl_afs_archive a = read_ok(b);
    std::vector<Bytes> members;
    std::vector<sl_afs_name> names(a.count);
    std::vector<sl_afs_entry> entries;
    for (uint32_t i = 0; i < a.count; ++i)
        members.push_back(member_of(b, a, i));
    const bool named = a.names != SL_AFS_NAMES_NONE;
    for (uint32_t i = 0; i < a.count; ++i) {
        if (named)
            REQUIRE_EQ(sl_afs_get_name(b.data(), &a, i, &names[i]), SL_AFS_OK);
        entries.push_back({members[i].data(), members[i].size(), named ? &names[i] : nullptr});
    }
    sl_afs_layout layout{};
    layout.data_start = a.data_start;
    layout.names = a.names;
    size_t size = 0;
    REQUIRE_EQ(sl_afs_write_size(&layout, entries.data(), a.count, &size), SL_AFS_OK);
    Bytes out(size, 0xEE);
    size_t written = 0;
    REQUIRE_EQ(sl_afs_write(&layout, entries.data(), a.count, out.data(), out.size(), &written), SL_AFS_OK);
    CHECK_EQ(written, size);
    return out;
}

} // namespace

TEST_CASE("an archive without names reads its members, packed from its first") {
    const std::vector<Bytes> members = {bytes_of("first"), Bytes(0x801, 0x5A), bytes_of("third")};
    const Bytes b = by_hand(members, 0x80000);
    const sl_afs_archive a = read_ok(b);
    CHECK_EQ(a.count, 3u);
    CHECK_EQ(a.data_start, 0x80000u);
    CHECK_EQ(a.names_offset, 0u);
    CHECK_EQ(a.names_size, 0u);
    CHECK_EQ(a.names, uint32_t{SL_AFS_NAMES_NONE});
    CHECK_EQ(a.packed, 1u);
    for (uint32_t i = 0; i < 3; ++i)
        CHECK(member_of(b, a, i) == members[i]);
    sl_afs_member m{};
    REQUIRE_EQ(sl_afs_get_member(b.data(), &a, 2, &m), SL_AFS_OK);
    CHECK_EQ(m.offset, 0x80000u + 0x1800u);
    CHECK_EQ(sl_afs_get_member(b.data(), &a, 3, &m), SL_AFS_INVALID_ARGUMENT);
    sl_afs_name n{};
    CHECK_EQ(sl_afs_get_name(b.data(), &a, 0, &n), SL_AFS_NO_NAMES);
}

TEST_CASE("a name table's records read back, a 32-byte name with no NUL among them") {
    const std::vector<Bytes> members = {bytes_of("sabre"), bytes_of("brand")};
    const std::vector<std::string> names = {"038sabre.prs", std::string(32, 'n')};
    const Bytes b = by_hand(members, 0x1000, &names);
    const sl_afs_archive a = read_ok(b);
    CHECK_EQ(a.names_offset, 0x1800u + 0x800u);
    CHECK_EQ(a.names_size, 0x60u);
    CHECK_EQ(a.names, uint32_t{SL_AFS_NAMES_AFTER_TABLE});
    for (uint32_t i = 0; i < 2; ++i) {
        sl_afs_name n{};
        REQUIRE_EQ(sl_afs_get_name(b.data(), &a, i, &n), SL_AFS_OK);
        CHECK_EQ(std::string(n.name), names[i]);
        CHECK_EQ(n.time[0], 1985);
        CHECK_EQ(n.time[5], i);
        CHECK_EQ(n.size, members[i].size());
    }
}

TEST_CASE("a name table's offset and size before the first member read, as Phantasy Star Online's sound.bin's") {
    const std::vector<Bytes> members = {bytes_of("bgm"), Bytes(0x900, 3)};
    const std::vector<std::string> names = {"title.adx", "forest.adx"};
    const Bytes b = by_hand(members, 0x80000, &names, SL_AFS_NAMES_BEFORE_MEMBERS);
    const sl_afs_archive a = read_ok(b);
    CHECK_EQ(a.names, uint32_t{SL_AFS_NAMES_BEFORE_MEMBERS});
    CHECK_EQ(a.names_offset, 0x80000u + 0x1800u);
    CHECK_EQ(a.names_size, 0x60u);
    sl_afs_name n{};
    REQUIRE_EQ(sl_afs_get_name(b.data(), &a, 1, &n), SL_AFS_OK);
    CHECK_EQ(std::string(n.name), names[1]);
    CHECK_EQ(n.size, 0x900u);
}

TEST_CASE("an archive written from what it reads is the same bytes") {
    const std::vector<Bytes> members = {bytes_of("one"), Bytes(0x1000, 1), Bytes(), bytes_of("four")};
    const std::vector<std::string> names = {"a", "b", "c", "d"};
    for (const Bytes& b : {by_hand(members, 0x80000), by_hand(members, 0x1000, &names),
                           by_hand(members, 0x80000, &names, SL_AFS_NAMES_BEFORE_MEMBERS), by_hand({}, 0x800)})
        CHECK(written_again(b) == b);
    // 254 members' table and the name table's pair fill the first sector, so the pair's two places are one.
    const std::vector<Bytes> many(254, bytes_of("x"));
    const std::vector<std::string> many_names(254, "x");
    const Bytes full = by_hand(many, 0x800, &many_names, SL_AFS_NAMES_BEFORE_MEMBERS);
    CHECK_EQ(read_ok(full).names, uint32_t{SL_AFS_NAMES_AFTER_TABLE});
    CHECK(full == by_hand(many, 0x800, &many_names));
    CHECK(written_again(full) == full);
}

TEST_CASE("a written archive packs its members from the first sector after its table") {
    const Bytes one = bytes_of("one");
    const Bytes two(0x900, 2);
    const sl_afs_entry entries[] = {{one.data(), one.size(), nullptr}, {two.data(), two.size(), nullptr}};
    const sl_afs_layout layout{};
    size_t size = 0;
    REQUIRE_EQ(sl_afs_write_size(&layout, entries, 2, &size), SL_AFS_OK);
    CHECK_EQ(size, size_t{0x800 * 4});
    Bytes out(size);
    size_t written = 0;
    REQUIRE_EQ(sl_afs_write(&layout, entries, 2, out.data(), out.size(), &written), SL_AFS_OK);
    const sl_afs_archive a = read_ok(out);
    CHECK_EQ(a.data_start, 0x800u);
    CHECK_EQ(a.packed, 1u);
    CHECK(member_of(out, a, 1) == two);
    CHECK(out == by_hand({one, two}, 0x800));
    CHECK_EQ(sl_afs_write(&layout, entries, 2, out.data(), out.size() - 1, &written), SL_AFS_BUFFER_TOO_SMALL);
}

TEST_CASE("an archive whose members are not packed reads, and says so") {
    Bytes b = by_hand({bytes_of("one"), bytes_of("two")}, 0x800);
    b.resize(b.size() + 0x800, 0);
    put32(b, 16, 0x1800);
    std::memcpy(b.data() + 0x1800, "two", 3);
    CHECK_EQ(read_ok(b).packed, 0u);
    Bytes off = by_hand({bytes_of("one")}, 0x800);
    put32(off, 8, 0x810);
    CHECK_EQ(read_ok(off).packed, 0u);
}

TEST_CASE("the reader refuses what it cannot read") {
    sl_afs_archive a{};
    const Bytes good = by_hand({bytes_of("one"), bytes_of("two")}, 0x800);
    CHECK_EQ(sl_afs_read(good.data(), 3, &a), SL_AFS_NOT_AFS);
    Bytes other = good;
    other[3] = 'X';
    CHECK_EQ(sl_afs_read(other.data(), other.size(), &a), SL_AFS_NOT_AFS);
    CHECK_EQ(sl_afs_read(good.data(), 6, &a), SL_AFS_TRUNCATED);
    CHECK_EQ(sl_afs_read(good.data(), 20, &a), SL_AFS_TRUNCATED);
    CHECK_EQ(sl_afs_read(good.data(), 0x1000, &a), SL_AFS_TRUNCATED);
    Bytes count = good;
    put32(count, 4, 0x40000000);
    CHECK_EQ(sl_afs_read(count.data(), count.size(), &a), SL_AFS_TRUNCATED);
    Bytes inside = good;
    put32(inside, 8, 16);
    CHECK_EQ(sl_afs_read(inside.data(), inside.size(), &a), SL_AFS_BAD_TABLE);
    Bytes pair = good;
    put32(pair, 24, 0x1800);
    put32(pair, 28, 0x30);
    CHECK_EQ(sl_afs_read(pair.data(), pair.size(), &a), SL_AFS_BAD_TABLE);
    put32(pair, 28, 0x60);
    CHECK_EQ(sl_afs_read(pair.data(), pair.size(), &a), SL_AFS_TRUNCATED);
    // The same, in the last 8 bytes before the first member, and a name table that starts before the first member.
    Bytes before = good;
    put32(before, 0x7F8, 0x1800);
    put32(before, 0x7FC, 0x30);
    CHECK_EQ(sl_afs_read(before.data(), before.size(), &a), SL_AFS_BAD_TABLE);
    put32(before, 0x7FC, 0x60);
    CHECK_EQ(sl_afs_read(before.data(), before.size(), &a), SL_AFS_TRUNCATED);
    put32(before, 0x7F8, 0x7F0);
    CHECK_EQ(sl_afs_read(before.data(), before.size(), &a), SL_AFS_BAD_TABLE);
    CHECK_EQ(sl_afs_read(nullptr, 8, &a), SL_AFS_INVALID_ARGUMENT);
    CHECK_EQ(sl_afs_read(good.data(), good.size(), nullptr), SL_AFS_INVALID_ARGUMENT);
    sl_afs_archive unknown{};
    unknown.struct_size = 4;
    CHECK_EQ(sl_afs_read(good.data(), good.size(), &unknown), SL_AFS_INVALID_ARGUMENT);
}

TEST_CASE("the writer refuses a layout it cannot write") {
    const Bytes one = bytes_of("one");
    const sl_afs_entry entry{one.data(), one.size(), nullptr};
    sl_afs_layout layout{};
    size_t size = 0;
    layout.data_start = 0x400;
    CHECK_EQ(sl_afs_write_size(&layout, &entry, 1, &size), SL_AFS_INVALID_ARGUMENT);
    layout.data_start = 0x800;
    layout.names = SL_AFS_NAMES_AFTER_TABLE;
    CHECK_EQ(sl_afs_write_size(&layout, &entry, 1, &size), SL_AFS_INVALID_ARGUMENT);
    layout.names = SL_AFS_NAMES_BEFORE_MEMBERS + 1;
    CHECK_EQ(sl_afs_write_size(&layout, nullptr, 0, &size), SL_AFS_INVALID_ARGUMENT);
    layout.names = SL_AFS_NAMES_BEFORE_MEMBERS;
    CHECK_EQ(sl_afs_write_size(&layout, nullptr, 0, &size), SL_AFS_INVALID_ARGUMENT);
    layout.names = SL_AFS_NAMES_NONE;
    const sl_afs_entry no_data{nullptr, 1, nullptr};
    CHECK_EQ(sl_afs_write_size(&layout, &no_data, 1, &size), SL_AFS_INVALID_ARGUMENT);
    CHECK_EQ(sl_afs_write_size(&layout, nullptr, 1, &size), SL_AFS_INVALID_ARGUMENT);
    CHECK_EQ(sl_afs_write_size(nullptr, &entry, 1, &size), SL_AFS_INVALID_ARGUMENT);
    // The last member may end at 4 GiB less a sector, its sector's end; one byte more passes 32 bits.
    layout.data_start = 0xFFFFE800;
    const sl_afs_entry last{one.data(), 0x800, nullptr};
    CHECK_EQ(sl_afs_write_size(&layout, &last, 1, &size), SL_AFS_OK);
    CHECK_EQ(size, size_t{0xFFFFF000});
    layout.data_start = 0xFFFFF800;
    CHECK_EQ(sl_afs_write_size(&layout, &last, 1, &size), SL_AFS_TOO_LARGE);
    // A table that fills its first sector leaves no room for the members there.
    std::vector<sl_afs_entry> many(255, entry);
    layout.data_start = 0x800;
    CHECK_EQ(sl_afs_write_size(&layout, many.data(), 255, &size), SL_AFS_OK);
    sl_afs_name name{};
    for (sl_afs_entry& e : many)
        e.name = &name;
    for (const sl_afs_names where : {SL_AFS_NAMES_AFTER_TABLE, SL_AFS_NAMES_BEFORE_MEMBERS}) {
        layout.names = where;
        CHECK_EQ(sl_afs_write_size(&layout, many.data(), 255, &size), SL_AFS_INVALID_ARGUMENT);
    }
}

TEST_CASE("nothing allocates") {
    const Bytes b = by_hand({bytes_of("one")}, 0x800);
    Bytes out(b.size());
    sl_mem_thread_reset();
    sl_afs_archive a{};
    REQUIRE_EQ(sl_afs_read(b.data(), b.size(), &a), SL_AFS_OK);
    sl_afs_member m{};
    REQUIRE_EQ(sl_afs_get_member(b.data(), &a, 0, &m), SL_AFS_OK);
    const sl_afs_entry entry{b.data() + m.offset, m.size, nullptr};
    const sl_afs_layout layout{};
    size_t written = 0;
    REQUIRE_EQ(sl_afs_write(&layout, &entry, 1, out.data(), out.size(), &written), SL_AFS_OK);
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{0});
    CHECK(out == b);
}

TEST_CASE("AFS results have descriptions") {
    // One past the last result too, a value the enum's range does not hold as a constant.
    for (int r = SL_AFS_OK; r <= SL_AFS_INVALID_ARGUMENT + 1; ++r) {
        const bool unknown = std::strcmp(sl_afs_result_string(static_cast<sl_afs_result>(r)), "unknown result") == 0;
        CHECK_EQ(unknown, r > SL_AFS_INVALID_ARGUMENT);
    }
}

TEST_CASE("afs.h compiles as C") { CHECK_EQ(sl_test_afs_c(), 0); }
