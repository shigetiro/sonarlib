// SPDX-License-Identifier: GPL-3.0-or-later
// VK_LAYER_SONAR_gpu_timestamps: a Vulkan layer that stamps the GPU's clock at the begin and the end of every primary
// command buffer a program records, for gpu_timestamps.py. With GPU_TIMESTAMPS_OUT
// naming a file, it writes one row a command buffer there:
//
//     seq cpu_begin gpu_start gpu_end cpu_record_ns thread
//
// seq counts the program's command buffers from 1; cpu_begin is CLOCK_MONOTONIC's nanoseconds when it was begun;
// gpu_start and gpu_end are the device's timestamps in nanoseconds, exact integers; cpu_record_ns is the time from its
// begin to its end on the CPU; thread is the recording thread's name. Rows are written as their timestamps are read,
// so not in seq's order: each begin reads the slots begun read_soon and read_late command buffers before it, without
// waiting; each wait for the GPU that returns VK_SUCCESS (vkWaitForFences, vkQueueWaitIdle, vkDeviceWaitIdle) reads,
// without waiting, every slot still unread of the last read_late, then flushes the file; and a slot not yet read is
// read when it is reused and when its device is destroyed. The file is also flushed every flush_rows rows or flush_ns
// of the CPU's time. So a program that ends without destroying its device (one that ends with _Exit) loses only what
// it ran after its last wait. A command buffer that was begun and never ran writes no row.
// Without GPU_TIMESTAMPS_OUT the layer passes every call through and stamps nothing. Linux only; never installed.
#define _GNU_SOURCE
#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define EXPORT __attribute__((visibility("default")))

enum {
    max_instances = 8,
    max_devices = 8,
    max_families = 16,
    slots = 16384,    // command buffers a device's pool times before a slot is reused
    tracked = 16384,  // command buffers allocated at once, over every device
    name_size = 16,   // pthread_getname_np's limit, its terminator included
    read_soon = 64,   // command buffers after a begin that its slot is first read
    read_late = 1024, // and read again, if it had not run
    flush_rows = 256,
};
#define flush_ns UINT64_C(250000000)
#define no_slot UINT32_MAX

typedef struct Instance {
    void* key; // the loader's dispatch table: an instance and its physical devices share it
    VkInstance instance;
    PFN_vkGetInstanceProcAddr next_gipa;
    PFN_vkDestroyInstance destroy;
    PFN_vkGetPhysicalDeviceProperties properties;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties families;
} Instance;

typedef struct Slot {
    uint64_t seq; // 0: free
    uint64_t cpu_begin;
    uint64_t cpu_end;
    uint64_t stale[2]; // the slot's previous timestamps, which a read before this use ran gives back
    uint64_t mask;     // the timestamp's valid bits on the command buffer's queue family
    char thread[name_size];
} Slot;

typedef struct Device {
    void* key; // the loader's dispatch table: a device and its command buffers share it
    VkDevice device;
    PFN_vkGetDeviceProcAddr next_gdpa;
    PFN_vkDestroyDevice destroy;
    PFN_vkAllocateCommandBuffers allocate;
    PFN_vkFreeCommandBuffers free_buffers;
    PFN_vkCreateCommandPool create_pool;
    PFN_vkDestroyCommandPool destroy_pool;
    PFN_vkBeginCommandBuffer begin;
    PFN_vkEndCommandBuffer end;
    PFN_vkCmdWriteTimestamp write_timestamp;
    PFN_vkCmdResetQueryPool reset_queries;
    PFN_vkGetQueryPoolResults results;
    PFN_vkCreateQueryPool create_queries;
    PFN_vkDestroyQueryPool destroy_queries;
    PFN_vkWaitForFences wait_fences;
    PFN_vkQueueWaitIdle queue_wait_idle;
    PFN_vkDeviceWaitIdle device_wait_idle;
    VkQueryPool queries; // VK_NULL_HANDLE: nothing stamped on this device
    double period;       // nanoseconds a tick
    uint32_t valid_bits[max_families];
    Slot* slot;
    uint64_t lost;   // begun and never ran, or read too late
    uint64_t unread; // no slot of this device begun before this seq is still unread
} Device;

// A command buffer the program allocated: its device and family, and its slot while it records.
typedef struct Buffer {
    VkCommandBuffer handle; // VK_NULL_HANDLE: free
    VkCommandPool pool;
    uint32_t device;
    uint32_t family;
    uint32_t slot;
    int secondary;
} Buffer;

typedef struct Pool {
    VkCommandPool handle;
    uint32_t family;
} Pool;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Instance instances[max_instances];
static Device devices[max_devices];
static Buffer buffers[tracked];
static Pool pools[tracked];
static FILE* out;
static uint64_t seq_next;
static uint64_t rows;
static uint64_t rows_flushed;
static uint64_t flushed_at; // CLOCK_MONOTONIC's nanoseconds

static void* key_of(const void* dispatchable) { return *(void* const*)dispatchable; }

static uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static Instance* find_instance(void* key) {
    for (uint32_t i = 0; i < max_instances; ++i)
        if (instances[i].key == key && instances[i].instance != VK_NULL_HANDLE)
            return &instances[i];
    return NULL;
}

static Device* find_device(void* key) {
    for (uint32_t i = 0; i < max_devices; ++i)
        if (devices[i].key == key && devices[i].device != VK_NULL_HANDLE)
            return &devices[i];
    return NULL;
}

// Open addressing with linear probing, and deletion by moving later entries of the run back.
static uint32_t home(uint64_t handle) { return (uint32_t)((handle >> 4) * 0x9E3779B97F4A7C15u >> 40) % tracked; }

static Buffer* find_buffer(VkCommandBuffer handle) {
    for (uint32_t i = home((uint64_t)(uintptr_t)handle), n = 0; n < tracked; ++n, i = (i + 1) % tracked) {
        if (buffers[i].handle == handle)
            return &buffers[i];
        if (buffers[i].handle == VK_NULL_HANDLE)
            return NULL;
    }
    return NULL;
}

static Buffer* add_buffer(VkCommandBuffer handle) {
    for (uint32_t i = home((uint64_t)(uintptr_t)handle), n = 0; n < tracked; ++n, i = (i + 1) % tracked)
        if (buffers[i].handle == handle || buffers[i].handle == VK_NULL_HANDLE) {
            buffers[i].handle = handle;
            return &buffers[i];
        }
    return NULL;
}

static void remove_buffer(Buffer* entry) {
    uint32_t hole = (uint32_t)(entry - buffers);
    buffers[hole].handle = VK_NULL_HANDLE;
    for (uint32_t i = (hole + 1) % tracked; buffers[i].handle != VK_NULL_HANDLE; i = (i + 1) % tracked) {
        const uint32_t want = home((uint64_t)(uintptr_t)buffers[i].handle);
        // The entry stays if its home lies cyclically in (hole, i].
        const int stays = hole <= i ? (hole < want && want <= i) : (hole < want || want <= i);
        if (!stays) {
            buffers[hole] = buffers[i];
            buffers[i].handle = VK_NULL_HANDLE;
            hole = i;
        }
    }
}

static Pool* find_pool(VkCommandPool handle) {
    for (uint32_t i = 0; i < tracked; ++i)
        if (pools[i].handle == handle)
            return &pools[i];
    return NULL;
}

static uint64_t ticks_to_ns(const Device* d, uint64_t ticks) {
    if (d->period == 1.0)
        return ticks;
    return (uint64_t)((long double)ticks * (long double)d->period + 0.5L);
}

// Reads a slot's two timestamps and writes its row. With `last` set the slot is freed even when they are not
// available, and counted lost.
static void read_slot(Device* d, uint32_t s, int last) {
    Slot* slot = &d->slot[s];
    if (slot->seq == 0)
        return;
    uint64_t r[4] = {0, 0, 0, 0}; // value, availability, value, availability
    const VkResult got = d->results(d->device, d->queries, 2 * s, 2, sizeof r, r, 2 * sizeof(uint64_t),
                                    VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
    const int ready = (got == VK_SUCCESS || got == VK_NOT_READY) && r[1] != 0 && r[3] != 0 &&
                      !(r[0] == slot->stale[0] && r[2] == slot->stale[1]);
    if (!ready && !last)
        return;
    if (ready) {
        const uint64_t start = ticks_to_ns(d, r[0] & slot->mask);
        const uint64_t span = ticks_to_ns(d, (r[2] - r[0]) & slot->mask);
        if (out != NULL) {
            fprintf(out, "%llu %llu %llu %llu %llu %s\n", (unsigned long long)slot->seq,
                    (unsigned long long)slot->cpu_begin, (unsigned long long)start, (unsigned long long)(start + span),
                    (unsigned long long)(slot->cpu_end - slot->cpu_begin), slot->thread);
            ++rows;
        }
        slot->stale[0] = r[0];
        slot->stale[1] = r[2];
    } else {
        ++d->lost;
    }
    slot->seq = 0;
}

static void flush_rows_now(uint64_t now) {
    fflush(out);
    rows_flushed = rows;
    flushed_at = now;
}

// After a wait for the GPU returned: reads, without waiting, every slot of this device still unread among the last
// read_late command buffers begun, from the oldest it had not read, and flushes what it wrote. Under the lock.
static void read_ran(Device* d) {
    if (d->queries == VK_NULL_HANDLE)
        return;
    const uint64_t oldest = seq_next > read_late ? seq_next - read_late + 1 : 1;
    const uint64_t before = rows;
    uint64_t unread = 0;
    for (uint64_t q = d->unread > oldest ? d->unread : oldest; q <= seq_next; ++q) {
        const uint32_t s = (uint32_t)(q % slots);
        if (d->slot[s].seq != q)
            continue; // read, or another device's
        read_slot(d, s, 0);
        if (unread == 0 && d->slot[s].seq == q)
            unread = q; // not run yet, or still recording
    }
    d->unread = unread != 0 ? unread : seq_next + 1;
    if (out != NULL && rows != before)
        flush_rows_now(now_ns());
}

static VKAPI_ATTR VkResult VKAPI_CALL l_wait_fences(VkDevice device, uint32_t count, const VkFence* fences,
                                                    VkBool32 all, uint64_t timeout) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = d->wait_fences(device, count, fences, all, timeout);
    if (result == VK_SUCCESS) {
        pthread_mutex_lock(&lock);
        read_ran(d);
        pthread_mutex_unlock(&lock);
    }
    return result;
}

// A queue shares its device's dispatch table, so its key finds the device.
static VKAPI_ATTR VkResult VKAPI_CALL l_queue_wait_idle(VkQueue queue) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(queue));
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = d->queue_wait_idle(queue);
    if (result == VK_SUCCESS) {
        pthread_mutex_lock(&lock);
        read_ran(d);
        pthread_mutex_unlock(&lock);
    }
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL l_device_wait_idle(VkDevice device) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = d->device_wait_idle(device);
    if (result == VK_SUCCESS) {
        pthread_mutex_lock(&lock);
        read_ran(d);
        pthread_mutex_unlock(&lock);
    }
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL l_begin(VkCommandBuffer cb, const VkCommandBufferBeginInfo* info) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(cb));
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = d->begin(cb, info);
    if (result != VK_SUCCESS || d->queries == VK_NULL_HANDLE)
        return result;
    pthread_mutex_lock(&lock);
    Buffer* buffer = find_buffer(cb);
    if (buffer == NULL || buffer->secondary || d->valid_bits[buffer->family] == 0) {
        pthread_mutex_unlock(&lock);
        return result;
    }
    const uint64_t seq = ++seq_next;
    const uint32_t s = (uint32_t)(seq % slots);
    read_slot(d, s, 1);
    if (seq > read_soon)
        read_slot(d, (uint32_t)((seq - read_soon) % slots), 0);
    if (seq > read_late)
        read_slot(d, (uint32_t)((seq - read_late) % slots), 0);
    Slot* slot = &d->slot[s];
    slot->seq = seq;
    slot->cpu_begin = now_ns();
    if (out != NULL && rows != rows_flushed &&
        (rows - rows_flushed >= flush_rows || slot->cpu_begin - flushed_at >= flush_ns))
        flush_rows_now(slot->cpu_begin);
    slot->cpu_end = slot->cpu_begin;
    const uint32_t bits = d->valid_bits[buffer->family];
    slot->mask = bits >= 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    if (pthread_getname_np(pthread_self(), slot->thread, sizeof slot->thread) != 0 || slot->thread[0] == '\0')
        strcpy(slot->thread, "?");
    for (char* c = slot->thread; *c != '\0'; ++c)
        if (*c == ' ' || *c == '\t' || *c == '\n')
            *c = '_';
    buffer->slot = s;
    pthread_mutex_unlock(&lock);
    d->reset_queries(cb, d->queries, 2 * s, 2);
    d->write_timestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, d->queries, 2 * s);
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL l_end(VkCommandBuffer cb) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(cb));
    Buffer* buffer = d != NULL ? find_buffer(cb) : NULL;
    uint32_t s = no_slot;
    if (buffer != NULL && buffer->slot != no_slot) {
        s = buffer->slot;
        buffer->slot = no_slot;
        d->slot[s].cpu_end = now_ns();
    }
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (s != no_slot)
        d->write_timestamp(cb, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, d->queries, 2 * s + 1);
    return d->end(cb);
}

static VKAPI_ATTR VkResult VKAPI_CALL l_create_pool(VkDevice device, const VkCommandPoolCreateInfo* info,
                                                    const VkAllocationCallbacks* allocator, VkCommandPool* pool) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = d->create_pool(device, info, allocator, pool);
    if (result == VK_SUCCESS) {
        pthread_mutex_lock(&lock);
        Pool* entry = find_pool(VK_NULL_HANDLE);
        if (entry != NULL) {
            entry->handle = *pool;
            entry->family = info->queueFamilyIndex < max_families ? info->queueFamilyIndex : 0;
        }
        pthread_mutex_unlock(&lock);
    }
    return result;
}

static VKAPI_ATTR void VKAPI_CALL l_destroy_pool(VkDevice device, VkCommandPool pool,
                                                 const VkAllocationCallbacks* allocator) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    if (pool != VK_NULL_HANDLE) {
        Pool* entry = find_pool(pool);
        if (entry != NULL)
            entry->handle = VK_NULL_HANDLE;
        // The pool frees its command buffers. Removing an entry can move a later one into its place, so look again.
        for (uint32_t i = 0; i < tracked;) {
            if (buffers[i].handle != VK_NULL_HANDLE && buffers[i].pool == pool)
                remove_buffer(&buffers[i]);
            else
                ++i;
        }
    }
    pthread_mutex_unlock(&lock);
    if (d != NULL)
        d->destroy_pool(device, pool, allocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL l_allocate(VkDevice device, const VkCommandBufferAllocateInfo* info,
                                                 VkCommandBuffer* out_buffers) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    pthread_mutex_unlock(&lock);
    if (d == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = d->allocate(device, info, out_buffers);
    if (result != VK_SUCCESS)
        return result;
    pthread_mutex_lock(&lock);
    const Pool* pool = find_pool(info->commandPool);
    for (uint32_t i = 0; i < info->commandBufferCount; ++i) {
        Buffer* entry = add_buffer(out_buffers[i]);
        if (entry == NULL)
            break; // more at once than the table holds: those are not stamped
        entry->pool = info->commandPool;
        entry->device = (uint32_t)(d - devices);
        entry->family = pool != NULL ? pool->family : 0;
        entry->slot = no_slot;
        entry->secondary = info->level == VK_COMMAND_BUFFER_LEVEL_SECONDARY;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static VKAPI_ATTR void VKAPI_CALL l_free(VkDevice device, VkCommandPool pool, uint32_t count,
                                         const VkCommandBuffer* handles) {
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    for (uint32_t i = 0; i < count; ++i) {
        Buffer* entry = handles[i] != VK_NULL_HANDLE ? find_buffer(handles[i]) : NULL;
        if (entry != NULL)
            remove_buffer(entry);
    }
    pthread_mutex_unlock(&lock);
    if (d != NULL)
        d->free_buffers(device, pool, count, handles);
}

static VKAPI_ATTR void VKAPI_CALL l_destroy_device(VkDevice device, const VkAllocationCallbacks* allocator) {
    if (device == VK_NULL_HANDLE)
        return;
    pthread_mutex_lock(&lock);
    Device* d = find_device(key_of(device));
    if (d == NULL) {
        pthread_mutex_unlock(&lock);
        return;
    }
    const PFN_vkDestroyDevice destroy = d->destroy;
    if (d->queries != VK_NULL_HANDLE) {
        // Every command buffer the program submitted has run: vkDestroyDevice requires it.
        for (uint32_t s = 0; s < slots; ++s)
            read_slot(d, s, 1);
        if (out != NULL)
            fflush(out);
        fprintf(stderr, "gpu_timestamps: %llu rows written, %llu command buffers begun and not timed\n",
                (unsigned long long)rows, (unsigned long long)d->lost);
        d->destroy_queries(device, d->queries, NULL);
    }
    const uint32_t index = (uint32_t)(d - devices);
    for (uint32_t i = 0; i < tracked;) {
        if (buffers[i].handle != VK_NULL_HANDLE && buffers[i].device == index)
            remove_buffer(&buffers[i]);
        else
            ++i;
    }
    free(d->slot);
    memset(d, 0, sizeof *d);
    pthread_mutex_unlock(&lock);
    destroy(device, allocator);
}

static VKAPI_ATTR VkResult VKAPI_CALL l_create_device(VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                                                      const VkAllocationCallbacks* allocator, VkDevice* device) {
    VkLayerDeviceCreateInfo* link = (VkLayerDeviceCreateInfo*)info->pNext;
    while (link != NULL &&
           !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO))
        link = (VkLayerDeviceCreateInfo*)link->pNext;
    pthread_mutex_lock(&lock);
    const Instance* inst = find_instance(key_of(physical));
    const Instance instance = inst != NULL ? *inst : (Instance){0};
    pthread_mutex_unlock(&lock);
    if (link == NULL || instance.instance == VK_NULL_HANDLE)
        return VK_ERROR_INITIALIZATION_FAILED;
    const PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const PFN_vkCreateDevice create = (PFN_vkCreateDevice)gipa(instance.instance, "vkCreateDevice");
    if (create == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = create(physical, info, allocator, device);
    if (result != VK_SUCCESS)
        return result;

    Device d;
    memset(&d, 0, sizeof d);
    d.key = key_of(*device);
    d.device = *device;
    d.next_gdpa = gdpa;
#define LOAD(field, type, name) d.field = (type)gdpa(*device, name)
    LOAD(destroy, PFN_vkDestroyDevice, "vkDestroyDevice");
    LOAD(allocate, PFN_vkAllocateCommandBuffers, "vkAllocateCommandBuffers");
    LOAD(free_buffers, PFN_vkFreeCommandBuffers, "vkFreeCommandBuffers");
    LOAD(create_pool, PFN_vkCreateCommandPool, "vkCreateCommandPool");
    LOAD(destroy_pool, PFN_vkDestroyCommandPool, "vkDestroyCommandPool");
    LOAD(begin, PFN_vkBeginCommandBuffer, "vkBeginCommandBuffer");
    LOAD(end, PFN_vkEndCommandBuffer, "vkEndCommandBuffer");
    LOAD(write_timestamp, PFN_vkCmdWriteTimestamp, "vkCmdWriteTimestamp");
    LOAD(reset_queries, PFN_vkCmdResetQueryPool, "vkCmdResetQueryPool");
    LOAD(results, PFN_vkGetQueryPoolResults, "vkGetQueryPoolResults");
    LOAD(create_queries, PFN_vkCreateQueryPool, "vkCreateQueryPool");
    LOAD(destroy_queries, PFN_vkDestroyQueryPool, "vkDestroyQueryPool");
    LOAD(wait_fences, PFN_vkWaitForFences, "vkWaitForFences");
    LOAD(queue_wait_idle, PFN_vkQueueWaitIdle, "vkQueueWaitIdle");
    LOAD(device_wait_idle, PFN_vkDeviceWaitIdle, "vkDeviceWaitIdle");
#undef LOAD

    VkPhysicalDeviceProperties properties;
    instance.properties(physical, &properties);
    d.period = (double)properties.limits.timestampPeriod;
    VkQueueFamilyProperties families[max_families];
    uint32_t family_count = max_families;
    instance.families(physical, &family_count, families);
    for (uint32_t i = 0; i < family_count && i < max_families; ++i)
        d.valid_bits[i] = families[i].timestampValidBits;

    const char* path = getenv("GPU_TIMESTAMPS_OUT");
    if (path != NULL && path[0] != '\0') {
        d.slot = (Slot*)calloc(slots, sizeof(Slot));
        const VkQueryPoolCreateInfo pool_info = {
            VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 2 * slots, 0};
        if (d.slot == NULL || d.create_queries(*device, &pool_info, NULL, &d.queries) != VK_SUCCESS) {
            free(d.slot);
            d.slot = NULL;
            d.queries = VK_NULL_HANDLE;
            fprintf(stderr, "gpu_timestamps: no query pool on %s, nothing timed\n", properties.deviceName);
        }
    }
    pthread_mutex_lock(&lock);
    Device* free_device = NULL;
    for (uint32_t i = 0; free_device == NULL && i < max_devices; ++i)
        if (devices[i].device == VK_NULL_HANDLE)
            free_device = &devices[i];
    if (free_device == NULL) {
        pthread_mutex_unlock(&lock);
        if (d.queries != VK_NULL_HANDLE)
            d.destroy_queries(*device, d.queries, NULL);
        free(d.slot);
        d.destroy(*device, allocator);
        *device = VK_NULL_HANDLE;
        return VK_ERROR_TOO_MANY_OBJECTS;
    }
    if (d.queries != VK_NULL_HANDLE && out == NULL) {
        out = fopen(path, "w");
        if (out == NULL)
            fprintf(stderr, "gpu_timestamps: cannot write %s\n", path);
    }
    *free_device = d;
    pthread_mutex_unlock(&lock);
    if (d.queries != VK_NULL_HANDLE)
        fprintf(stderr, "gpu_timestamps: %s, %.3f ns a tick, writing %s\n", properties.deviceName, d.period, path);
    return result;
}

static VKAPI_ATTR VkResult VKAPI_CALL l_create_instance(const VkInstanceCreateInfo* info,
                                                        const VkAllocationCallbacks* allocator, VkInstance* out_inst) {
    VkLayerInstanceCreateInfo* link = (VkLayerInstanceCreateInfo*)info->pNext;
    while (link != NULL &&
           !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO))
        link = (VkLayerInstanceCreateInfo*)link->pNext;
    if (link == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(VK_NULL_HANDLE, "vkCreateInstance");
    if (create == NULL)
        return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = create(info, allocator, out_inst);
    if (result != VK_SUCCESS)
        return result;
    Instance record = {
        key_of(*out_inst),
        *out_inst,
        gipa,
        (PFN_vkDestroyInstance)gipa(*out_inst, "vkDestroyInstance"),
        (PFN_vkGetPhysicalDeviceProperties)gipa(*out_inst, "vkGetPhysicalDeviceProperties"),
        (PFN_vkGetPhysicalDeviceQueueFamilyProperties)gipa(*out_inst, "vkGetPhysicalDeviceQueueFamilyProperties")};
    pthread_mutex_lock(&lock);
    for (uint32_t i = 0; i < max_instances; ++i)
        if (instances[i].instance == VK_NULL_HANDLE) {
            instances[i] = record;
            pthread_mutex_unlock(&lock);
            return result;
        }
    pthread_mutex_unlock(&lock);
    record.destroy(*out_inst, allocator);
    *out_inst = VK_NULL_HANDLE;
    return VK_ERROR_TOO_MANY_OBJECTS;
}

static VKAPI_ATTR void VKAPI_CALL l_destroy_instance(VkInstance instance, const VkAllocationCallbacks* allocator) {
    if (instance == VK_NULL_HANDLE)
        return;
    pthread_mutex_lock(&lock);
    Instance* record = find_instance(key_of(instance));
    const PFN_vkDestroyInstance destroy = record != NULL ? record->destroy : NULL;
    if (record != NULL)
        memset(record, 0, sizeof *record);
    pthread_mutex_unlock(&lock);
    if (destroy != NULL)
        destroy(instance, allocator);
}

// The device's commands this layer takes; NULL for every other name.
static PFN_vkVoidFunction device_hook(const char* name);

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL l_gdpa(VkDevice device, const char* name) {
    const PFN_vkVoidFunction hook = device_hook(name);
    if (hook != NULL)
        return hook;
    pthread_mutex_lock(&lock);
    const Device* d = device != VK_NULL_HANDLE ? find_device(key_of(device)) : NULL;
    const PFN_vkGetDeviceProcAddr next = d != NULL ? d->next_gdpa : NULL;
    pthread_mutex_unlock(&lock);
    return next != NULL ? next(device, name) : NULL;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL l_gipa(VkInstance instance, const char* name) {
    if (strcmp(name, "vkGetInstanceProcAddr") == 0)
        return (PFN_vkVoidFunction)l_gipa;
    if (strcmp(name, "vkCreateInstance") == 0)
        return (PFN_vkVoidFunction)l_create_instance;
    if (strcmp(name, "vkDestroyInstance") == 0)
        return (PFN_vkVoidFunction)l_destroy_instance;
    if (strcmp(name, "vkCreateDevice") == 0)
        return (PFN_vkVoidFunction)l_create_device;
    const PFN_vkVoidFunction hook = device_hook(name);
    if (hook != NULL)
        return hook;
    if (instance == VK_NULL_HANDLE)
        return NULL;
    pthread_mutex_lock(&lock);
    const Instance* record = find_instance(key_of(instance));
    const PFN_vkGetInstanceProcAddr next = record != NULL ? record->next_gipa : NULL;
    pthread_mutex_unlock(&lock);
    return next != NULL ? next(instance, name) : NULL;
}

static PFN_vkVoidFunction device_hook(const char* name) {
    static const struct {
        const char* name;
        PFN_vkVoidFunction function;
    } hooks[] = {
        {"vkGetDeviceProcAddr", (PFN_vkVoidFunction)l_gdpa},
        {"vkDestroyDevice", (PFN_vkVoidFunction)l_destroy_device},
        {"vkCreateCommandPool", (PFN_vkVoidFunction)l_create_pool},
        {"vkDestroyCommandPool", (PFN_vkVoidFunction)l_destroy_pool},
        {"vkAllocateCommandBuffers", (PFN_vkVoidFunction)l_allocate},
        {"vkFreeCommandBuffers", (PFN_vkVoidFunction)l_free},
        {"vkBeginCommandBuffer", (PFN_vkVoidFunction)l_begin},
        {"vkEndCommandBuffer", (PFN_vkVoidFunction)l_end},
        {"vkWaitForFences", (PFN_vkVoidFunction)l_wait_fences},
        {"vkQueueWaitIdle", (PFN_vkVoidFunction)l_queue_wait_idle},
        {"vkDeviceWaitIdle", (PFN_vkVoidFunction)l_device_wait_idle},
    };
    for (size_t i = 0; i < sizeof hooks / sizeof hooks[0]; ++i)
        if (strcmp(name, hooks[i].name) == 0)
            return hooks[i].function;
    return NULL;
}

// The loader's entry point. The layer exports nothing else: its own vkGetInstanceProcAddr would be interposed by the
// program's libvulkan.
EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* version) {
    if (version == NULL || version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT ||
        version->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;
    version->loaderLayerInterfaceVersion = 2;
    version->pfnGetInstanceProcAddr = l_gipa;
    version->pfnGetDeviceProcAddr = l_gdpa;
    version->pfnGetPhysicalDeviceProcAddr = NULL;
    return VK_SUCCESS;
}

// Rows already formatted reach the file even when the program exits without destroying its device.
__attribute__((destructor)) static void flush_at_exit(void) {
    if (out != NULL)
        fflush(out);
}
