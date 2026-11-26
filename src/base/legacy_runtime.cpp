// SPDX-License-Identifier: GPL-3.0-or-later
// CodeWarrior's runtime helpers for the host (sonar/legacy/runtime.h), written from the behavior the console's
// runtime has; no code of the console's.
#include <sonar/legacy/runtime.h>

#include <cstddef>
#include <cstring>
#include <mutex>
#include <new>
#include <vector>

namespace {

using structor = void (*)(void*, int);

// A pointer the game passed as void * to the function it names: memcpy, since C++ casts between object and function
// pointers only conditionally.
structor as_structor(void* pointer) {
    structor function;
    std::memcpy(&function, &pointer, sizeof function);
    return function;
}

constexpr std::size_t header_size = 16;

void destroy(char* array, structor dtor, std::size_t size, std::size_t n) {
    for (char* object = array + size * n; n > 0; --n) {
        object -= size;
        dtor(object, -1);
    }
}

// Destroys the objects constructed so far, last first, if construction leaves its scope by an exception.
struct partial_array {
    char* array;
    std::size_t size;
    structor dtor;
    std::size_t made = 0;
    bool done = false;

    ~partial_array() {
        if (!done && dtor != nullptr) {
            destroy(array, dtor, size, made);
        }
    }
};

void construct(char* array, structor ctor, structor dtor, std::size_t size, std::size_t n) {
    partial_array guard{array, size, dtor};
    for (char* object = array; guard.made < n; ++guard.made, object += size) {
        ctor(object, 1);
    }
    guard.done = true;
}

struct registration {
    void* object;
    structor dtor;
};

std::mutex& chain_lock() {
    static std::mutex lock;
    return lock;
}

std::vector<registration>& chain() {
    static std::vector<registration> registrations;
    return registrations;
}

} // namespace

extern "C" {

void* __construct_array(void* array, void* ctor, void* dtor, uint32_t size, uint32_t n) {
    construct(static_cast<char*>(array), as_structor(ctor), as_structor(dtor), size, n);
    return array;
}

void* __construct_new_array(void* block, void* ctor, void* dtor, uint32_t size, uint32_t n) {
    if (block == nullptr) {
        return nullptr;
    }
    char* header = static_cast<char*>(block);
    std::memcpy(header, &size, sizeof size);
    std::memcpy(header + 4, &n, sizeof n);
    char* array = header + header_size;
    if (ctor != nullptr) {
        construct(array, as_structor(ctor), as_structor(dtor), size, n);
    }
    return array;
}

void __destroy_arr(void* array, void* dtor, uint32_t size, uint32_t n) {
    if (dtor != nullptr) {
        destroy(static_cast<char*>(array), as_structor(dtor), size, n);
    }
}

void __destroy_new_array(void* array, void* dtor) {
    if (array == nullptr) {
        return;
    }
    char* header = static_cast<char*>(array) - header_size;
    if (dtor != nullptr) {
        uint32_t size = 0;
        uint32_t n = 0;
        std::memcpy(&size, header, sizeof size);
        std::memcpy(&n, header + 4, sizeof n);
        destroy(static_cast<char*>(array), as_structor(dtor), size, n);
    }
    ::operator delete[](header);
}

void* __register_global_object(void* object, void* dtor, void* link) {
    static_cast<void>(link);
    const std::lock_guard<std::mutex> hold(chain_lock());
    chain().push_back({object, as_structor(dtor)});
    return object;
}

uint32_t __cvt_fp2unsigned(float value) {
    // The comparisons are false for a NaN, as the console's are: it reaches the last branch, whose conversion the
    // console saturated to 0x80000000 and offset to 0.
    const double d = value;
    if (d < 0.0) {
        return 0;
    }
    if (d >= 4294967296.0) {
        return 0xFFFFFFFFu;
    }
    if (d < 2147483648.0) {
        return static_cast<uint32_t>(static_cast<int32_t>(d));
    }
    if (d != d) {
        return 0;
    }
    return static_cast<uint32_t>(static_cast<int32_t>(d - 2147483648.0)) + 0x80000000u;
}

void* __copy(void* to, const void* from, uint32_t size) {
    if (to == nullptr) {
        return to;
    }
    // Volatile, so the compiler keeps the forward order an overlapping copy depends on, rather than a memmove.
    volatile unsigned char* d = static_cast<unsigned char*>(to);
    const volatile unsigned char* s = static_cast<const unsigned char*>(from);
    for (; size > 0; --size) {
        *d++ = *s++;
    }
    return to;
}

void sl_legacy_run_global_destructors(void) {
    for (;;) {
        registration last;
        {
            const std::lock_guard<std::mutex> hold(chain_lock());
            if (chain().empty()) {
                return;
            }
            last = chain().back();
            chain().pop_back();
        }
        last.dtor(last.object, -1);
    }
}

} // extern "C"
