// SPDX-License-Identifier: GPL-3.0-or-later
#include <sonar/alloc.h>
#include <sonar/base/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/handle_pool.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/ring_buffer.hpp>
#include <sonar/base/vector.hpp>

#include "sl_test.hpp"

#include <cstdint>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

// Fails the case if the scope allocated through sl_mem without freeing all of it.
struct LeakCheck {
    sl_alloc_stats before = sl_mem_stats();
    ~LeakCheck() {
        const sl_alloc_stats after = sl_mem_stats();
        CHECK_EQ(after.bytes_live, before.bytes_live);
        CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
    }
};

// While alive, every sl_mem_alloc fails; frees still reach the system allocator.
struct OutOfMemory {
    static void* fail(void*, size_t, size_t) { return nullptr; }
    static void release(void*, void* ptr, size_t size, size_t align) {
        sl_allocator_system()->free(nullptr, ptr, size, align);
    }
    const sl_allocator allocator{fail, release, nullptr};
    OutOfMemory() { sl_mem_set_allocator(&allocator); }
    ~OutOfMemory() { sl_mem_set_allocator(nullptr); }
};

int constructed = 0;
int destroyed = 0;
int live() { return constructed - destroyed; }

// Counts constructions and destructions, and is not trivially copyable, so containers take their slow paths.
struct Tracked {
    int value;
    Tracked(int v = 0) : value(v) { ++constructed; }
    Tracked(const Tracked& other) : value(other.value) { ++constructed; }
    Tracked(Tracked&& other) noexcept : value(other.value) {
        other.value = -1;
        ++constructed;
    }
    Tracked& operator=(const Tracked&) = default;
    Tracked& operator=(Tracked&& other) noexcept {
        value = other.value;
        other.value = -1;
        return *this;
    }
    ~Tracked() { ++destroyed; }
    bool operator==(const Tracked& other) const { return value == other.value; }
};

struct MoveOnly {
    int* owned = nullptr;
    explicit MoveOnly(int v) : owned(new int(v)) {}
    MoveOnly(MoveOnly&& other) noexcept : owned(std::exchange(other.owned, nullptr)) {}
    MoveOnly& operator=(MoveOnly&& other) noexcept {
        delete owned;
        owned = std::exchange(other.owned, nullptr);
        return *this;
    }
    ~MoveOnly() { delete owned; }
};

uint64_t next_random(uint64_t& state) {
    state += 0x9e3779b97f4a7c15ull;
    return sonar::hash_mix(state);
}

typedef struct {
    uint32_t id;
} sl_test_mesh;

} // namespace

// ---- Vector

TEST_CASE("Vector grows, indexes and pops") {
    LeakCheck leaks;
    sonar::Vector<int> v;
    CHECK(v.empty());
    CHECK_EQ(v.capacity(), size_t{0});
    for (int i = 0; i < 1000; ++i)
        REQUIRE(v.push_back(i));
    CHECK_EQ(v.size(), size_t{1000});
    int sum = 0;
    for (int x : v)
        sum += x;
    CHECK_EQ(sum, 999 * 1000 / 2);
    CHECK_EQ(v.front(), 0);
    CHECK_EQ(v.back(), 999);
    v.pop_back();
    CHECK_EQ(v.back(), 998);
    const size_t capacity = v.capacity();
    v.clear();
    CHECK(v.empty());
    CHECK_EQ(v.capacity(), capacity);
    v.reset();
    CHECK_EQ(v.capacity(), size_t{0});
}

TEST_CASE("Vector constructs and destroys non-trivial elements exactly once") {
    LeakCheck leaks;
    constructed = destroyed = 0;
    {
        sonar::Vector<Tracked> v;
        for (int i = 0; i < 100; ++i)
            REQUIRE(v.emplace_back(i) != nullptr);
        CHECK_EQ(live(), 100);
        REQUIRE(v.resize(150));
        CHECK_EQ(live(), 150);
        CHECK_EQ(v[149].value, 0);
        REQUIRE(v.resize(10));
        CHECK_EQ(live(), 10);
        REQUIRE(v.resize(20, Tracked(7)));
        CHECK_EQ(live(), 20);
        CHECK_EQ(v[19].value, 7);

        v.erase(0);
        CHECK_EQ(v.size(), size_t{19});
        CHECK_EQ(v[0].value, 1);
        CHECK_EQ(v[8].value, 9);
        v.swap_remove(0);
        CHECK_EQ(v[0].value, 7);
        CHECK_EQ(v.size(), size_t{18});
        CHECK_EQ(live(), 18);

        sonar::Vector<Tracked> moved = std::move(v);
        CHECK(v.empty());
        CHECK_EQ(moved.size(), size_t{18});
        CHECK_EQ(live(), 18);
        v = std::move(moved);
        CHECK_EQ(v.size(), size_t{18});
        moved.clear();
    }
    CHECK_EQ(live(), 0);
}

TEST_CASE("Vector accepts arguments that alias its own elements while growing") {
    LeakCheck leaks;
    constructed = destroyed = 0;
    {
        sonar::Vector<Tracked> v;
        REQUIRE(v.push_back(Tracked(41)));
        for (int i = 0; i < 64; ++i) {
            REQUIRE(v.push_back(v[0]));
            CHECK_EQ(v.back().value, 41);
        }
        REQUIRE(v.resize(1000, v[3]));
        CHECK_EQ(v[999].value, 41);
        REQUIRE(v.assign(v.data() + 10, 5));
        CHECK_EQ(v.size(), size_t{5});
        CHECK_EQ(v[4].value, 41);
    }
    CHECK_EQ(live(), 0);
}

TEST_CASE("Vector holds move-only elements") {
    LeakCheck leaks;
    sonar::Vector<MoveOnly> v;
    for (int i = 0; i < 50; ++i)
        REQUIRE(v.emplace_back(i) != nullptr);
    CHECK_EQ(*v[49].owned, 49);
    v.swap_remove(0);
    CHECK_EQ(*v[0].owned, 49);
    v.erase(1);
    CHECK_EQ(*v[1].owned, 2);
}

TEST_CASE("Vector out of memory fails and leaves the vector unchanged") {
    LeakCheck leaks;
    sonar::Vector<int> v;
    REQUIRE(v.push_back(1));
    while (v.size() < v.capacity())
        REQUIRE(v.push_back(2));
    const size_t capacity = v.capacity();
    const int* data = v.data();
    {
        OutOfMemory oom;
        CHECK(!v.push_back(3));
        CHECK(v.emplace_back(3) == nullptr);
        CHECK(!v.reserve(capacity + 1));
        CHECK(!v.resize(capacity + 1));
        CHECK(!v.assign(v.data(), 1));
    }
    CHECK_EQ(v.size(), capacity);
    CHECK_EQ(v.capacity(), capacity);
    CHECK(v.data() == data);
    CHECK_EQ(v[0], 1);
    CHECK(!v.reserve(SIZE_MAX));
}

// ---- HandlePool

TEST_CASE("HandlePool ids are nonzero, and stale ids are detected") {
    LeakCheck leaks;
    sonar::HandlePool<int> pool;
    CHECK(pool.get(0) == nullptr);
    CHECK(!pool.destroy(0));
    const uint32_t a = pool.create(10);
    const uint32_t b = pool.create(20);
    REQUIRE(a != 0);
    REQUIRE(b != 0);
    CHECK_EQ(sonar::handle_generation(a), uint32_t{1});
    CHECK_EQ(*pool.get(a), 10);
    CHECK_EQ(*pool.get(b), 20);
    CHECK_EQ(pool.size(), uint32_t{2});

    CHECK(pool.destroy(a));
    CHECK(pool.get(a) == nullptr);
    CHECK(!pool.destroy(a));
    CHECK(!pool.valid(a));
    const uint32_t c = pool.create(30);
    CHECK_EQ(sonar::handle_index(c), sonar::handle_index(a));
    CHECK(c != a);
    CHECK(pool.get(a) == nullptr);
    CHECK_EQ(*pool.get(c), 30);

    // Ids for slots never handed out, and ids with the wrong generation.
    CHECK(pool.get(sonar::handle_make_id(500, 1)) == nullptr);
    CHECK(pool.get(sonar::handle_make_id(sonar::handle_index(b), 2)) == nullptr);
}

TEST_CASE("HandlePool reuses freed slots first in, first out") {
    sonar::HandlePool<int> pool;
    uint32_t ids[4];
    for (uint32_t& id : ids)
        id = pool.create(0);
    CHECK(pool.destroy(ids[2]));
    CHECK(pool.destroy(ids[0]));
    CHECK_EQ(sonar::handle_index(pool.create(0)), uint32_t{2});
    CHECK_EQ(sonar::handle_index(pool.create(0)), uint32_t{0});
    CHECK_EQ(sonar::handle_index(pool.create(0)), uint32_t{4});
    CHECK_EQ(pool.slot_count(), uint32_t{5});
}

TEST_CASE("HandlePool generations wrap from 4095 to 1, never 0") {
    sonar::HandlePool<int> pool(1);
    const uint32_t first = pool.create(0);
    REQUIRE(first != 0);
    uint32_t id = first;
    for (uint32_t generation = 1; generation < sonar::handle_max_generation; ++generation) {
        REQUIRE(pool.destroy(id));
        id = pool.create(0);
        REQUIRE(id != 0);
        CHECK_EQ(sonar::handle_generation(id), generation + 1);
        CHECK(pool.get(first) == nullptr);
    }
    CHECK_EQ(sonar::handle_generation(id), sonar::handle_max_generation);
    REQUIRE(pool.destroy(id));
    const uint32_t wrapped = pool.create(0);
    // The documented limit: after 4095 reuses of one slot, its first id names the current object again.
    CHECK_EQ(sonar::handle_generation(wrapped), uint32_t{1});
    CHECK_EQ(wrapped, first);
    CHECK(pool.get(first) != nullptr);
}

TEST_CASE("HandlePool stops at its slot limit, up to 2^20") {
    LeakCheck leaks;
    {
        sonar::HandlePool<int> small(3);
        for (int i = 0; i < 3; ++i)
            CHECK(small.create(i) != 0);
        CHECK_EQ(small.create(3), uint32_t{0});
        CHECK_EQ(small.size(), uint32_t{3});
    }
    {
        sonar::HandlePool<uint8_t, 4096> pool;
        CHECK_EQ(pool.max_slots(), sonar::handle_max_slots);
        uint32_t last = 0;
        for (uint32_t i = 0; i < sonar::handle_max_slots; ++i) {
            last = pool.create(static_cast<uint8_t>(i));
            if (last == 0)
                break;
        }
        REQUIRE(last != 0);
        CHECK_EQ(sonar::handle_index(last), sonar::handle_index_mask);
        CHECK_EQ(pool.create(uint8_t{0}), uint32_t{0});
        CHECK(pool.destroy(last));
        CHECK(pool.create(uint8_t{0}) != 0);
    }
    CHECK_EQ(sonar::HandlePool<int>(sonar::handle_max_slots + 5).max_slots(), sonar::handle_max_slots);
}

TEST_CASE("HandlePool objects never move, and are destroyed exactly once") {
    LeakCheck leaks;
    constructed = destroyed = 0;
    {
        sonar::HandlePool<Tracked, 4> pool;
        const uint32_t first = pool.create(1);
        const Tracked* address = pool.get(first);
        std::vector<uint32_t> ids;
        for (int i = 0; i < 100; ++i)
            ids.push_back(pool.create(i));
        CHECK(pool.get(first) == address);
        CHECK_EQ(live(), 101);
        for (size_t i = 0; i < ids.size(); i += 2)
            CHECK(pool.destroy(ids[i]));
        CHECK_EQ(live(), 51);
        int visited = 0;
        pool.for_each([&](uint32_t id, Tracked& t) {
            CHECK(pool.get(id) == &t);
            ++visited;
        });
        CHECK_EQ(visited, 51);
        pool.clear();
        CHECK_EQ(live(), 0);
        CHECK(pool.get(first) == nullptr);
        CHECK(pool.get(ids[1]) == nullptr);
        CHECK(pool.empty());
        for (int i = 0; i < 10; ++i)
            CHECK(pool.create(i) != 0);
        sonar::HandlePool<Tracked, 4> moved = std::move(pool);
        CHECK_EQ(moved.size(), uint32_t{10});
        CHECK_EQ(live(), 10);
    }
    CHECK_EQ(live(), 0);
}

TEST_CASE("HandlePool ids wrap into C handle structs") {
    sonar::HandlePool<float> pool;
    const sl_test_mesh none{};
    CHECK(pool.get(none) == nullptr);
    const auto mesh = sonar::to_handle<sl_test_mesh>(pool.create(2.5f));
    REQUIRE(mesh.id != 0);
    CHECK_EQ(sonar::handle_id(mesh), mesh.id);
    CHECK_EQ(*pool.get(mesh), 2.5f);
    CHECK(pool.valid(mesh));
    CHECK(pool.destroy(mesh));
    CHECK(!pool.valid(mesh));
    static_assert(sonar::CHandle<sl_test_mesh>);
    static_assert(!sonar::CHandle<uint64_t>);
}

TEST_CASE("HandlePool out of memory returns 0 and changes nothing") {
    LeakCheck leaks;
    sonar::HandlePool<int, 2> pool;
    const uint32_t a = pool.create(1);
    const uint32_t b = pool.create(2);
    {
        OutOfMemory oom;
        CHECK_EQ(pool.create(3), uint32_t{0});
    }
    CHECK_EQ(pool.size(), uint32_t{2});
    CHECK_EQ(pool.slot_count(), uint32_t{2});
    CHECK_EQ(*pool.get(a) + *pool.get(b), 3);
    CHECK(pool.create(3) != 0);
}

// ---- RingBuffer and SpscRing

TEST_CASE("RingBuffer is a bounded FIFO that wraps") {
    LeakCheck leaks;
    constructed = destroyed = 0;
    {
        sonar::RingBuffer<Tracked> ring;
        CHECK(!ring.push(Tracked(0)));
        REQUIRE(ring.init(3));
        CHECK_EQ(ring.capacity(), size_t{3});
        int next_in = 0, next_out = 0;
        for (int round = 0; round < 50; ++round) {
            while (!ring.full())
                REQUIRE(ring.push(Tracked(next_in++)));
            CHECK(!ring.push(Tracked(-5)));
            CHECK(ring.emplace(-5) == nullptr);
            CHECK_EQ(ring[2].value, next_out + 2);
            CHECK_EQ(ring.back().value, next_in - 1);
            const int pops = round % 3 + 1;
            for (int i = 0; i < pops; ++i) {
                Tracked out;
                REQUIRE(ring.pop(out));
                CHECK_EQ(out.value, next_out++);
            }
        }
        CHECK_EQ(live(), static_cast<int>(ring.size()));
        ring.clear();
        CHECK(ring.empty());
        Tracked out;
        CHECK(!ring.pop(out));
        REQUIRE(ring.push(Tracked(5)));
        sonar::RingBuffer<Tracked> moved = std::move(ring);
        CHECK_EQ(moved.front().value, 5);
    }
    CHECK_EQ(live(), 0);
}

TEST_CASE("SpscRing rounds capacity up and destroys what is left") {
    LeakCheck leaks;
    constructed = destroyed = 0;
    {
        sonar::SpscRing<Tracked> ring;
        CHECK_EQ(ring.capacity(), size_t{0});
        CHECK(!ring.try_push(Tracked(1)));
        REQUIRE(ring.init(5));
        CHECK(!ring.init(5));
        CHECK_EQ(ring.capacity(), size_t{8});
        for (int i = 0; i < 8; ++i)
            REQUIRE(ring.try_emplace(i));
        CHECK(!ring.try_push(Tracked(8)));
        CHECK_EQ(ring.size_approx(), size_t{8});
        Tracked out;
        REQUIRE(ring.try_pop(out));
        CHECK_EQ(out.value, 0);
        REQUIRE(ring.front() != nullptr);
        CHECK_EQ(ring.front()->value, 1);
        ring.pop();
        CHECK_EQ(live(), 7);
    }
    CHECK_EQ(live(), 0);
}

TEST_CASE("SpscRing passes a million items between two threads in order") {
    LeakCheck leaks;
    constexpr uint64_t count = 1'000'000;
    sonar::SpscRing<uint64_t> ring;
    REQUIRE(ring.init(256));
    std::thread producer([&] {
        for (uint64_t i = 0; i < count; ++i)
            while (!ring.try_push(i * 3 + 1))
                std::this_thread::yield();
    });
    uint64_t expected = 0;
    uint64_t mismatches = 0;
    while (expected < count) {
        uint64_t value;
        if (!ring.try_pop(value)) {
            std::this_thread::yield();
            continue;
        }
        mismatches += value != expected * 3 + 1;
        ++expected;
    }
    producer.join();
    CHECK_EQ(mismatches, uint64_t{0});
    CHECK_EQ(ring.size_approx(), size_t{0});
}

// ---- HashMap

TEST_CASE("HashMap inserts, finds, assigns and erases") {
    LeakCheck leaks;
    sonar::HashMap<uint32_t, int> map;
    CHECK(map.find(1) == nullptr);
    CHECK(!map.erase(1));
    auto result = map.insert(1, 10);
    REQUIRE(result.value != nullptr);
    CHECK(result.inserted);
    result = map.insert(1, 11);
    CHECK(!result.inserted);
    CHECK_EQ(*result.value, 10);
    CHECK_EQ(*map.insert_or_assign(1, 12), 12);
    CHECK_EQ(*map.find(1), 12);
    CHECK_EQ(*map.try_emplace(2).value, 0);
    CHECK_EQ(map.size(), size_t{2});
    CHECK(map.contains(2));
    CHECK(map.erase(1));
    CHECK(!map.contains(1));
    CHECK_EQ(map.size(), size_t{1});
    const size_t capacity = map.capacity();
    map.clear();
    CHECK(map.empty());
    CHECK_EQ(map.capacity(), capacity);
}

TEST_CASE("HashMap iteration visits every entry once") {
    LeakCheck leaks;
    sonar::HashMap<uint32_t, uint32_t> map;
    for (uint32_t i = 0; i < 1000; ++i)
        REQUIRE(map.insert(i, i * 2).value);
    uint64_t keys = 0, values = 0;
    size_t visited = 0;
    for (auto [key, value] : map) {
        keys += key;
        values += value;
        value += 1;
        ++visited;
    }
    CHECK_EQ(visited, size_t{1000});
    CHECK_EQ(keys, uint64_t{999 * 1000 / 2});
    CHECK_EQ(values, uint64_t{999 * 1000});
    const auto& constant = map;
    uint64_t updated = 0;
    for (auto entry : constant)
        updated += entry.value;
    CHECK_EQ(updated, uint64_t{999 * 1000 + 1000});
}

TEST_CASE("HashMap reserve makes later inserts allocation-free") {
    LeakCheck leaks;
    sonar::HashMap<uint64_t, uint64_t> map;
    REQUIRE(map.reserve(3000));
    const size_t capacity = map.capacity();
    sl_mem_thread_reset();
    for (uint64_t i = 0; i < 3000; ++i)
        REQUIRE(map.insert(i << 32, i).value);
    CHECK_EQ(sl_mem_thread_allocations(), uint64_t{0});
    CHECK_EQ(map.capacity(), capacity);
    CHECK(map.size() * 4 <= map.capacity() * 3);
}

namespace {

// A deliberately bad hash: long probe runs, wrap-around at the table end, and many backward shifts.
struct Clustered {
    uint64_t operator()(uint32_t key) const { return key % 5 + (key % 2 ? 0xFFFFFFF0u : 0u); }
};

template <class Map>
void churn_against_std(Map& map, uint32_t key_range, int operations, uint64_t seed) {
    std::unordered_map<uint32_t, uint64_t> reference;
    for (int op = 0; op < operations; ++op) {
        const uint64_t r = next_random(seed);
        const auto key = static_cast<uint32_t>(r % key_range);
        switch ((r >> 32) % 4) {
        case 0:
        case 1: {
            const auto result = map.insert(key, r);
            REQUIRE(result.value != nullptr);
            const bool inserted = reference.emplace(key, r).second;
            CHECK_EQ(result.inserted, inserted);
            CHECK_EQ(*result.value, reference[key]);
            break;
        }
        case 2: CHECK_EQ(map.erase(key), reference.erase(key) == 1); break;
        default:
            REQUIRE(map.insert_or_assign(key, r) != nullptr);
            reference[key] = r;
            break;
        }
        if (op % 997 == 0 || op == operations - 1) {
            REQUIRE_EQ(map.size(), reference.size());
            for (const auto& [k, v] : reference) {
                const uint64_t* found = map.find(k);
                REQUIRE(found != nullptr);
                CHECK_EQ(*found, v);
            }
            size_t visited = 0;
            for (auto entry : map) {
                const auto it = reference.find(entry.key);
                REQUIRE(it != reference.end());
                CHECK_EQ(entry.value, it->second);
                ++visited;
            }
            CHECK_EQ(visited, reference.size());
        }
        if (op == operations / 2) {
            map.clear();
            reference.clear();
        }
    }
}

} // namespace

TEST_CASE("HashMap matches std::unordered_map over many insert and erase cycles") {
    LeakCheck leaks;
    sonar::HashMap<uint32_t, uint64_t> map;
    churn_against_std(map, 3000, 300'000, 1);
    sonar::HashMap<uint32_t, uint64_t> sparse;
    churn_against_std(sparse, 0xFFFFFFFFu, 50'000, 2);
}

TEST_CASE("HashMap stays correct under heavy collisions and wrap-around") {
    LeakCheck leaks;
    sonar::HashMap<uint32_t, uint64_t, Clustered> map;
    churn_against_std(map, 200, 100'000, 3);
}

TEST_CASE("HashMap destroys non-trivial values and accepts aliased arguments") {
    LeakCheck leaks;
    constructed = destroyed = 0;
    {
        sonar::HashMap<uint32_t, Tracked> map;
        REQUIRE(map.insert(0, Tracked(100)).value);
        // Each insert copies a value from inside the table, through several growths.
        for (uint32_t i = 1; i < 500; ++i)
            REQUIRE(map.insert(i, *map.find(i - 1)).value);
        CHECK_EQ(map.find(499)->value, 100);
        CHECK_EQ(live(), 500);
        for (uint32_t i = 0; i < 500; i += 2)
            CHECK(map.erase(i));
        CHECK_EQ(live(), 250);
        sonar::HashMap<uint32_t, Tracked> moved = std::move(map);
        CHECK_EQ(moved.size(), size_t{250});
        CHECK_EQ(live(), 250);
    }
    CHECK_EQ(live(), 0);
}

TEST_CASE("HashMap with string keys") {
    LeakCheck leaks;
    sonar::HashMap<std::string_view, int> map;
    REQUIRE(map.insert("render", 1).value);
    REQUIRE(map.insert("audio", 2).value);
    CHECK_EQ(*map.find("render"), 1);
    CHECK(map.find("input") == nullptr);
}

TEST_CASE("HashMap out of memory fails and leaves the map unchanged") {
    LeakCheck leaks;
    sonar::HashMap<uint32_t, int> map;
    uint32_t key = 0;
    REQUIRE(map.insert(key++, 0).value);
    const size_t capacity = map.capacity();
    while ((map.size() + 1) * 4 <= capacity * 3)
        REQUIRE(map.insert(key++, 0).value);
    {
        OutOfMemory oom;
        const auto result = map.insert(key, 0);
        CHECK(result.value == nullptr);
        CHECK(!result.inserted);
        CHECK(map.insert_or_assign(key, 0) == nullptr);
        CHECK(!map.reserve(capacity * 2));
        // Present keys still work: nothing needs to grow.
        CHECK_EQ(*map.insert_or_assign(0, 9), 9);
    }
    CHECK_EQ(map.capacity(), capacity);
    CHECK_EQ(map.size(), size_t{key});
    CHECK(map.find(key) == nullptr);
    CHECK(map.insert(key, 0).value != nullptr);
}

TEST_CASE("ByteBuffer grows aligned, zero-fills and moves") {
    sonar::ByteBuffer bytes;
    CHECK(bytes.empty());
    REQUIRE(bytes.assign("abc", 3));
    REQUIRE(bytes.resize(1000));
    CHECK_EQ(reinterpret_cast<uintptr_t>(bytes.data()) % sonar::ByteBuffer::alignment, uintptr_t{0});
    CHECK_EQ(bytes.data()[2], uint8_t{'c'});
    CHECK_EQ(bytes.data()[3], uint8_t{0});
    CHECK_EQ(bytes.data()[999], uint8_t{0});
    REQUIRE(bytes.resize(2));
    REQUIRE(bytes.append("z", 1));
    CHECK_EQ(bytes.size(), size_t{3});
    CHECK_EQ(bytes.data()[2], uint8_t{'z'});
    sonar::ByteBuffer moved(std::move(bytes));
    CHECK(bytes.empty()); // NOLINT(bugprone-use-after-move)
    CHECK_EQ(moved.size(), size_t{3});
    moved.reset();
    CHECK(moved.empty());
}

TEST_CASE("mem_new and mem_delete construct and destroy one object") {
    struct Counted {
        int* live;
        explicit Counted(int* counter) : live(counter) { ++*live; }
        ~Counted() { --*live; }
    };
    int live = 0;
    Counted* object = sonar::mem_new<Counted>(&live);
    REQUIRE(object != nullptr);
    CHECK_EQ(live, 1);
    sonar::mem_delete(object);
    CHECK_EQ(live, 0);
    sonar::mem_delete<Counted>(nullptr);
}
