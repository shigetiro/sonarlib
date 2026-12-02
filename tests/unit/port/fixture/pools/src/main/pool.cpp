#include "game/pool.h"

#define POOL_MAKE() new PoolObject
/* Two allocations at one use of a macro, the second of the record its use names. */
#define POOL_PAIR(first, second, T) first = new PoolObject; second = new T(4)

void *PoolObject::operator new(size_t size)
{
    return pool_heap->heap_alloc(size);
}

void *PoolPlain::operator new(size_t size)
{
    return pool_heap->heap_alloc(size);
}

void *PoolArray::operator new[](size_t size)
{
    return pool_heap->heap_alloc(size);
}

/* Gives its own size, through a cast, to the pool: a pool's allocator too. */
void *pool_alloc_from(size_t size)
{
    return pool_heap->heap_alloc((size_t)size);
}

/* What each allocation counts in the pool: the console's bytes, where the pass says them. */
u32 pool_run(void)
{
    PoolObject *object = new PoolObject;
    PoolChild *child = new PoolChild(3);
    PoolPlain *plain = new PoolPlain;
    PoolRequest *request = (PoolRequest *)pool_alloc_from(sizeof(PoolRequest));
    PoolObject *spelled = POOL_MAKE();
    PoolGlobal *global = new PoolGlobal;
    PoolObject *global_object = ::new PoolObject;
    PoolObject *array = new PoolObject[2];
    /* Sizes that are not one record's: the pool counts the host's bytes. */
    PoolRequest *pair = (PoolRequest *)pool_alloc_from(2 * sizeof(PoolRequest));
    void *bytes = pool_heap->heap_alloc(0x40);
    PoolArray *values = new PoolArray[3];
    PoolObject *first;
    PoolChild *second;
    POOL_PAIR(first, second, PoolChild);
    PoolObject *apart = POOL_NEW(PoolObject);
    PoolChild *apart_child = POOL_NEW(PoolChild, 5);
    PoolChild *spaced = POOL_CHILD(7);
    PoolRequest *requested = POOL_REQUEST();
    PoolChild *either = POOL_EITHER(new PoolChild(6), 1);
    PoolChild *overridden = pool_overridden();
    u32 made = object != 0 && child->hp == 3 && plain != 0 && request != 0 && spelled != 0 && global != 0 &&
               global_object != 0 && array != 0 && pair != 0 && bytes != 0 && values != 0 && first != 0 &&
               second->hp == 4 && apart != 0 && apart_child->hp == 5 && spaced->hp == 7 && requested != 0 &&
               either->hp == 6 && overridden->hp == 8;
    return made ? pool_heap->used : 0;
}

/* The port's override of it allocates another. */
PoolChild *pool_overridden(void)
{
    return new PoolChild(9);
}
