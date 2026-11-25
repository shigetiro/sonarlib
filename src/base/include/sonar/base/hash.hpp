// SPDX-License-Identifier: GPL-3.0-or-later
// C++ hashing for container keys: sonar::Hash<K>, the default hasher of sonar::HashMap, and hash_combine for
// composite keys. Results are 64-bit and the same on every host and build, except for pointer keys.
#pragma once

#include <sonar/base/hash.h>

#include <cstdint>
#include <string_view>
#include <type_traits>

namespace sonar {

// The splitmix64 finalizer: every input bit affects every output bit, so integer keys that differ only in high
// bits, or step by a power of two, still spread over a table indexed by low bits.
constexpr uint64_t hash_mix(uint64_t x) {
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

// Folds `value` (already a hash) into `seed`. Order matters: combine(combine(s, a), b) != combine(combine(s, b), a).
constexpr uint64_t hash_combine(uint64_t seed, uint64_t value) {
    return hash_mix(seed ^ (value + 0x9e3779b97f4a7c15ull + (seed << 6) + (seed >> 2)));
}

// XXH3 of a byte range. Any thread.
inline uint64_t hash_bytes(const void* data, size_t size, uint64_t seed = 0) { return sl_hash64(data, size, seed); }

template <class K>
concept HashableInteger = std::is_integral_v<K> || std::is_enum_v<K> || std::is_pointer_v<K>;

// Plain structs whose equal values have equal bytes (no padding, no floats) hash their bytes.
template <class K>
concept HashableBytes =
    !HashableInteger<K> && std::is_trivially_copyable_v<K> && std::has_unique_object_representations_v<K>;

// Specialize Hash for other key types; a hasher is a stateless callable returning uint64_t.
template <class K>
struct Hash;

template <HashableInteger K>
struct Hash<K> {
    uint64_t operator()(K key) const {
        if constexpr (std::is_pointer_v<K>)
            return hash_mix(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(key)));
        else if constexpr (std::is_enum_v<K>)
            return hash_mix(static_cast<uint64_t>(static_cast<std::underlying_type_t<K>>(key)));
        else
            return hash_mix(static_cast<uint64_t>(key));
    }
};

template <HashableBytes K>
struct Hash<K> {
    uint64_t operator()(const K& key) const { return hash_bytes(&key, sizeof key); }
};

template <>
struct Hash<std::string_view> {
    uint64_t operator()(std::string_view key) const { return hash_bytes(key.data(), key.size()); }
};

} // namespace sonar
