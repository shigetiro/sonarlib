#ifndef GAME_POOL_H
#define GAME_POOL_H

typedef unsigned int u32;
typedef __SIZE_TYPE__ size_t;

/* A pool of the console's bytes: the port's allocator, which [rewrite.layout] pools names. */
struct PoolHeap {
    u32 used;
    void *heap_alloc(size_t size);
};

extern PoolHeap *pool_heap;

/* 8 bytes on the console, 16 on a host of 64 bits, from the pool by its own operator new. */
struct PoolObject {
    PoolObject *next;
    u32 id;
    static void *operator new(size_t size);
    PoolObject() : next(0), id(0) {}
};

/* 12 bytes on the console, 16 on a host of 64 bits, its member in its base's tail, by its base's operator new. */
struct PoolChild : PoolObject {
    u32 hp;
    PoolChild(u32 h) : hp(h) {}
};

/* 8 bytes on both: no size to say. */
struct PoolPlain {
    u32 a;
    u32 b;
    static void *operator new(size_t size);
};

/* 8 bytes on the console, 16 on a host of 64 bits, from the pool by sizeof. */
struct PoolRequest {
    PoolRequest *next;
    void *buffer;
};

/* By the global operator new: no pool's. */
struct PoolGlobal {
    PoolGlobal *next;
};

/* An array of them from the pool by their own operator new[]: a size that is not one record's. */
struct PoolArray {
    u32 value;
    static void *operator new[](size_t size);
};

void *pool_alloc_from(size_t size);
u32 pool_run(void);
PoolChild *pool_overridden(void);

/* A macro's body in a header: its uses allocate records of two console sizes, which no one size said fits. */
#define POOL_NEW(T, ...) new T(__VA_ARGS__)
/* One record over a backslashed newline, a comment in its arguments. */
#define POOL_CHILD(h) \
    new PoolChild(/* its hp, (h) */ h)
/* By sizeof, from a function that gives its own size to the pool. */
#define POOL_REQUEST() (PoolRequest *)pool_alloc_from(sizeof(PoolRequest))
/* A use's argument, a second one after it. */
#define POOL_EITHER(p, n) ((n) ? (p) : 0)

#endif
