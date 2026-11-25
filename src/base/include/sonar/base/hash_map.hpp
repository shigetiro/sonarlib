// SPDX-License-Identifier: GPL-3.0-or-later
// An open-addressing hash map: linear probing, and backward-shift deletion, so erasing leaves no tombstones and
// lookups never slow down with churn. Capacity is a power of two; the table doubles when an insert would take it
// above 3/4 full. Each slot keeps its key's 32-bit hash beside the entry, so probing compares hashes before keys
// and erasing never rehashes. Iteration order follows the hashes, so it is the same on every host for keys whose
// Hash is (every Hash in hash.hpp except pointers).
//
// Inserting may move entries (when the table grows) and erasing may move entries (the backward shift), so either
// invalidates pointers into the map and iterators. Fallible operations follow the failure policy in memory.hpp.
// Not thread-safe: one thread at a time per map.
#pragma once

#include <sonar/base/config.h>
#include <sonar/base/hash.hpp>
#include <sonar/base/memory.hpp>

#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>

namespace sonar {

// What iteration yields: `for (auto [key, value] : map)` or `for (auto entry : map) entry.value`.
template <class K, class V>
struct KeyValue {
    const K& key;
    V& value;
};

template <class K, class V, class Hash = sonar::Hash<K>>
class HashMap {
    struct Entry {
        template <class Key, class... Args>
        explicit Entry(Key&& k, Args&&... args) : key(std::forward<Key>(k)), value(std::forward<Args>(args)...) {}
        K key;
        V value;
    };

  public:
    // The value inserted, or the value already under the key (inserted false). value is nullptr only when the
    // table needed to grow and could not.
    struct InsertResult {
        V* value;
        bool inserted;
    };

    template <bool Const>
    class Iterator {
        using Map = std::conditional_t<Const, const HashMap, HashMap>;
        using Value = std::conditional_t<Const, const V, V>;

      public:
        Iterator(Map* map, size_t index) : map_(map), index_(index) { skip_empty(); }
        KeyValue<K, Value> operator*() const { return {map_->entries_[index_].key, map_->entries_[index_].value}; }
        Iterator& operator++() {
            ++index_;
            skip_empty();
            return *this;
        }
        bool operator==(const Iterator& other) const { return index_ == other.index_; }

      private:
        void skip_empty() {
            while (index_ < map_->capacity_ && map_->hashes_[index_] == 0)
                ++index_;
        }
        Map* map_;
        size_t index_;
    };

    HashMap() = default;
    ~HashMap() { reset(); }
    HashMap(HashMap&& other) noexcept { take(other); }
    HashMap& operator=(HashMap&& other) noexcept {
        if (this != &other) {
            reset();
            take(other);
        }
        return *this;
    }
    HashMap(const HashMap&) = delete;
    HashMap& operator=(const HashMap&) = delete;

    size_t size() const { return size_; }
    size_t capacity() const { return capacity_; }
    bool empty() const { return size_ == 0; }

    V* find(const K& key) {
        const size_t i = find_index(key, hash_of(key));
        return i == npos ? nullptr : &entries_[i].value;
    }
    const V* find(const K& key) const { return const_cast<HashMap*>(this)->find(key); }
    bool contains(const K& key) const { return find(key) != nullptr; }

    // Inserts a value built from `args` unless the key is present; never overwrites. `key` and `args` may refer
    // to entries of this map.
    template <class... Args>
    [[nodiscard]] InsertResult try_emplace(const K& key, Args&&... args) {
        return emplace_impl(key, std::forward<Args>(args)...);
    }
    template <class... Args>
    [[nodiscard]] InsertResult try_emplace(K&& key, Args&&... args) {
        return emplace_impl(std::move(key), std::forward<Args>(args)...);
    }
    [[nodiscard]] InsertResult insert(const K& key, const V& value) { return try_emplace(key, value); }
    [[nodiscard]] InsertResult insert(const K& key, V&& value) { return try_emplace(key, std::move(value)); }

    // Inserts, or assigns over the value already under the key. Returns the value, or nullptr when out of memory.
    template <class Value>
    [[nodiscard]] V* insert_or_assign(const K& key, Value&& value) {
        if (V* existing = find(key)) {
            *existing = std::forward<Value>(value);
            return existing;
        }
        return try_emplace(key, std::forward<Value>(value)).value;
    }

    // Removes the key. Returns false when it was not present.
    bool erase(const K& key) {
        size_t hole = find_index(key, hash_of(key));
        if (hole == npos)
            return false;
        entries_[hole].~Entry();
        hashes_[hole] = 0;
        // Backward shift: pull each following entry of the probe run into the hole when the hole lies between
        // that entry's home slot and where it sits now, until the run ends at an empty slot.
        for (size_t next = (hole + 1) & mask(); hashes_[next] != 0; next = (next + 1) & mask()) {
            const size_t home = hashes_[next] & mask();
            if (((next - home) & mask()) < ((next - hole) & mask()))
                continue;
            ::new (static_cast<void*>(entries_ + hole)) Entry(std::move(entries_[next]));
            entries_[next].~Entry();
            hashes_[hole] = hashes_[next];
            hashes_[next] = 0;
            hole = next;
        }
        --size_;
        return true;
    }

    // Destroys every entry and keeps the table.
    void clear() {
        for (size_t i = 0; i < capacity_; ++i) {
            if (hashes_[i] != 0) {
                entries_[i].~Entry();
                hashes_[i] = 0;
            }
        }
        size_ = 0;
    }

    // Makes room for `count` entries without growing.
    [[nodiscard]] bool reserve(size_t count) {
        const size_t capacity = capacity_for(count);
        if (capacity == 0)
            return false;
        if (capacity <= capacity_)
            return true;
        Table table;
        if (!table.allocate(capacity))
            return false;
        move_into(table);
        adopt(table);
        return true;
    }

    Iterator<false> begin() { return {this, 0}; }
    Iterator<false> end() { return {this, capacity_}; }
    Iterator<true> begin() const { return {this, 0}; }
    Iterator<true> end() const { return {this, capacity_}; }

  private:
    static constexpr size_t npos = SIZE_MAX;
    static constexpr size_t min_capacity = 8;
    // Hashes are 32 bits, so slots past 2^31 would gain nothing.
    static constexpr size_t max_capacity = size_t{1} << 31;

    // One block: the entries, then the hashes (0 marks an empty slot).
    struct Table {
        Entry* entries = nullptr;
        uint32_t* hashes = nullptr;
        size_t capacity = 0;

        static constexpr size_t align = alignof(Entry) > alignof(uint32_t) ? alignof(Entry) : alignof(uint32_t);
        static size_t hashes_offset(size_t count) {
            return (count * sizeof(Entry) + alignof(uint32_t) - 1) & ~(alignof(uint32_t) - 1);
        }
        static size_t bytes(size_t count) { return hashes_offset(count) + count * sizeof(uint32_t); }

        bool allocate(size_t count) {
            if (count > (SIZE_MAX - alignof(uint32_t)) / (sizeof(Entry) + sizeof(uint32_t)))
                return false;
            auto* block = static_cast<unsigned char*>(sl_mem_alloc(bytes(count), align));
            if (!block)
                return false;
            entries = reinterpret_cast<Entry*>(block);
            hashes = reinterpret_cast<uint32_t*>(block + hashes_offset(count));
            for (size_t i = 0; i < count; ++i)
                hashes[i] = 0;
            capacity = count;
            return true;
        }
        // The first empty slot of the probe run starting at `hash`'s home.
        size_t place(uint32_t hash) const {
            size_t i = hash & (capacity - 1);
            while (hashes[i] != 0)
                i = (i + 1) & (capacity - 1);
            return i;
        }
    };

    size_t mask() const { return capacity_ - 1; }

    // A nonzero 32-bit hash; 0 marks empty slots.
    static uint32_t hash_of(const K& key) {
        const uint64_t h = static_cast<uint64_t>(Hash{}(key));
        const auto folded = static_cast<uint32_t>(h ^ (h >> 32));
        return folded ? folded : 1;
    }

    // The smallest power-of-two capacity keeping `count` entries at most 3/4 full; 0 when too large.
    static size_t capacity_for(size_t count) {
        size_t capacity = min_capacity;
        while (capacity - capacity / 4 < count) {
            if (capacity == max_capacity)
                return 0;
            capacity *= 2;
        }
        return capacity;
    }

    size_t find_index(const K& key, uint32_t hash) const {
        if (size_ == 0)
            return npos;
        for (size_t i = hash & mask(); hashes_[i] != 0; i = (i + 1) & mask())
            if (hashes_[i] == hash && entries_[i].key == key)
                return i;
        return npos;
    }

    template <class Key, class... Args>
    InsertResult emplace_impl(Key&& key, Args&&... args) {
        const uint32_t hash = hash_of(key);
        if (const size_t i = find_index(key, hash); i != npos)
            return {&entries_[i].value, false};
        if (size_ + 1 > capacity_ - capacity_ / 4) {
            const size_t capacity = capacity_for(size_ + 1);
            Table table;
            if (capacity == 0 || !table.allocate(capacity))
                return {nullptr, false};
            // The new entry goes in first, while `key` and `args` may still point into the old table. Linear
            // probing finds every entry whatever order the table was filled in.
            const size_t i = table.place(hash);
            ::new (static_cast<void*>(table.entries + i)) Entry(std::forward<Key>(key), std::forward<Args>(args)...);
            table.hashes[i] = hash;
            move_into(table);
            adopt(table);
            ++size_;
            return {&entries_[i].value, true};
        }
        const size_t i = Table{entries_, hashes_, capacity_}.place(hash);
        ::new (static_cast<void*>(entries_ + i)) Entry(std::forward<Key>(key), std::forward<Args>(args)...);
        hashes_[i] = hash;
        ++size_;
        return {&entries_[i].value, true};
    }

    // Moves every entry into `table`, leaving this map's slots destroyed but its block still allocated.
    void move_into(Table& table) {
        for (size_t i = 0; i < capacity_; ++i) {
            if (hashes_[i] == 0)
                continue;
            const size_t j = table.place(hashes_[i]);
            ::new (static_cast<void*>(table.entries + j)) Entry(std::move(entries_[i]));
            entries_[i].~Entry();
            table.hashes[j] = hashes_[i];
        }
    }

    // Frees this map's block and takes `table`'s.
    void adopt(Table& table) {
        free_block();
        entries_ = table.entries;
        hashes_ = table.hashes;
        capacity_ = table.capacity;
    }

    void free_block() {
        if (entries_)
            sl_mem_free(entries_, Table::bytes(capacity_), Table::align);
    }

    void reset() {
        clear();
        free_block();
        entries_ = nullptr;
        hashes_ = nullptr;
        capacity_ = 0;
    }

    void take(HashMap& other) {
        entries_ = std::exchange(other.entries_, nullptr);
        hashes_ = std::exchange(other.hashes_, nullptr);
        capacity_ = std::exchange(other.capacity_, 0);
        size_ = std::exchange(other.size_, 0);
    }

    Entry* entries_ = nullptr;
    uint32_t* hashes_ = nullptr;
    size_t capacity_ = 0;
    size_t size_ = 0;
};

} // namespace sonar
