// SPDX-License-Identifier: GPL-3.0-or-later
/* The layer's ARAM: its allocator, which hands sample memory out from the base up and stream buffers from the top
   down, its zero buffer, and its transfers.

   Adapted from pso-decomp (https://github.com/zeroz41/pso-decomp, commit af26353e60, MIT, copyright 2026 zeroz41
   and all pso-decomp contributors): src/musyx/runtime/hw_aramdma.c. Its notice is in internal.h.

   The SDK's ARGetBaseAddress is the kit's base (sl_mx_aram_base) and ARGetSize its ARAM's size. A transfer copies
   at once, and its callback is delivered as the SDK kit's ARQ delivers its own: in interrupt context, from an os
   interrupt the kit raises, or before aramUploadData returns without os. So the layer's queues of sixteen never
   fill and aramSyncTransferQueue never waits: every copy is done when it is posted. No MusyX call passes a
   callback. A sample's last 32-byte block is copied from the sample's bytes and zeroed past them, where the
   console's DMA read the bytes after the sample; a transfer outside the ARAM is not copied, is counted
   (transfer_errors) and logged once, and still has its callback delivered.

   The original's upload callback, which no MusyX call sets (aramUploadCallback stays 0), is left out with its
   chunked path. The original's bugs the kit keeps, in docs/kits-and-formats.md, "MusyX": aramAllocateStreamBuffer
   unlinks a free buffer larger than asked through the wrong entry, and its room test wraps for a buffer larger
   than the room below the stream buffers; aramFreeStreamBuffer's sweep of the free list loses free entries;
   aramStoreData never checks the room left. */
#include "internal.h"

#include <sonar/fs.h>
#include <sonar/os.h>

#include <stdint.h>
#include <string.h>

static const char* const log_module = "musyx";

typedef struct ARAMStreamBuffer {
    struct ARAMStreamBuffer* next;
    u32 aram;
    u32 length;
    u32 allocLength;
} ARAMStreamBuffer;

static ARAMStreamBuffer aramStreamBuffers[64];

static u32 aramTop;
static u32 aramWrite;
static u32 aramStream;
static ARAMStreamBuffer* aramUsedStreamBuffers;
static ARAMStreamBuffer* aramFreeStreamBuffers;
static ARAMStreamBuffer* aramIdleStreamBuffers;

/* The callbacks waiting for their interrupt, high priority's first, each queue in order. */
#define SL_MX_TRANSFER_QUEUE 16u
typedef struct sl_mx_transfer_job {
    ARAMTransferCallback callback;
    u32 user;
} sl_mx_transfer_job;
typedef struct sl_mx_transfer_queue {
    sl_mx_transfer_job queue[SL_MX_TRANSFER_QUEUE];
    u32 read;
    u32 valid;
} sl_mx_transfer_queue;
static sl_mx_transfer_queue aramQueueLo;
static sl_mx_transfer_queue aramQueueHi;
static sl_os_irq transfer_irq;
static int outside_logged;
static int full_logged;

static u32 ARGetBaseAddress(void) { return sl_mx_aram_base; }
static u32 ARGetSize(void) { return sl_mx_aram_size; }

/* Copies `len` bytes of `src` to ARAM at `dst`, and `pad` zeroed bytes after them. */
static void transfer(const u8* src, u32 dst, u32 len, u32 pad) {
    const int has_cb = sl_mx_aram == NULL && sl_mx_aram_write_cb != NULL;
    if ((!has_cb && sl_mx_aram == NULL) || dst > sl_mx_aram_size || len > sl_mx_aram_size - dst ||
        pad > sl_mx_aram_size - dst - len) {
        ++sl_mx_stats.transfer_errors;
        if (!outside_logged) {
            outside_logged = 1;
            SL_ERROR(log_module, "an ARAM transfer of 0x%x bytes at 0x%x is outside the ARAM's 0x%x; not copied",
                     (unsigned)(len + pad), (unsigned)dst, (unsigned)sl_mx_aram_size);
        }
        return;
    }
    if (has_cb) {
        if (len != 0)
            sl_mx_aram_write_cb(sl_mx_aram_user, dst, src, len);
        if (pad != 0) {
            if (sl_mx_aram_zero_cb != NULL) {
                sl_mx_aram_zero_cb(sl_mx_aram_user, dst + len, pad);
            } else {
                static const u8 z[32] = {0};
                u32 rem = pad;
                u32 off = dst + len;
                while (rem > 0) {
                    const u32 n = rem < 32u ? rem : 32u;
                    sl_mx_aram_write_cb(sl_mx_aram_user, off, z, n);
                    off += n;
                    rem -= n;
                }
            }
        }
        return;
    }
    if (len != 0)
        memcpy(sl_mx_aram + dst, src, len);
    if (pad != 0)
        memset(sl_mx_aram + dst + len, 0, pad);
}

static int pop_job(sl_mx_transfer_job* job) {
    sl_mx_transfer_queue* q = aramQueueHi.valid != 0 ? &aramQueueHi : &aramQueueLo;
    if (q->valid == 0)
        return 0;
    *job = q->queue[q->read];
    q->read = (q->read + 1u) % SL_MX_TRANSFER_QUEUE;
    --q->valid;
    return 1;
}

void sl_mx_aram_deliver(void) {
    for (;;) {
        sl_mx_transfer_job job;
        const int disabled = sl_os_irq_disable();
        const int popped = pop_job(&job);
        sl_os_irq_restore(disabled);
        if (!popped)
            return;
        job.callback(job.user);
    }
}

static void transfer_done(void* user) {
    (void)user;
    sl_mx_aram_deliver();
}

static void raise_transfer_done(void) {
    if (!sl_os_is_started()) {
        sl_mx_aram_deliver();
        return;
    }
    if (transfer_irq.id == 0 || sl_os_irq_raise(transfer_irq) != SL_OK) {
        sl_os_irq_desc desc = {SL_SIZE(sl_os_irq_desc)};
        desc.fn = transfer_done;
        desc.user = NULL;
        desc.name = "MusyX ARAM";
        transfer_irq = sl_os_irq_create(&desc);
        if (sl_os_irq_raise(transfer_irq) != SL_OK) {
            sl_mx_aram_deliver();
            return;
        }
    }
    /* Deterministic mode delivers where the transfer was posted, as the SDK kit does. */
    if (sl_os_is_deterministic() && !sl_os_is_irq_active() && sl_os_thread_current().id != 0)
        (void)sl_os_irq_dispatch();
}

/* The transfer and its callback; `pad` zeroed bytes follow the copy. */
static void upload(u8* src, u32 dst, u32 len, u32 pad, s32 dir, ARAMTransferCallback callback, u32 user) {
    sl_mx_transfer_queue* q = (u32)dir != 0 ? &aramQueueHi : &aramQueueLo;
    int disabled;
    transfer(src, dst, len, pad);
    if (callback == NULL)
        return;
    disabled = sl_os_irq_disable();
    if (q->valid == SL_MX_TRANSFER_QUEUE) {
        /* Sixteen callbacks waiting, which the console's queue waited out: delivered now. */
        sl_os_irq_restore(disabled);
        if (!full_logged) {
            full_logged = 1;
            SL_WARN(log_module, "sixteen ARAM transfer callbacks were waiting; delivered before the next");
        }
        sl_mx_aram_deliver();
        disabled = sl_os_irq_disable();
    }
    q->queue[(q->read + q->valid) % SL_MX_TRANSFER_QUEUE].callback = callback;
    q->queue[(q->read + q->valid) % SL_MX_TRANSFER_QUEUE].user = user;
    ++q->valid;
    sl_os_irq_restore(disabled);
    raise_transfer_done();
}

/* void aramUploadData(u8* src, u32 dst, u32 len, s32 dir, ARAMTransferCallback callback, u32 user) */
void aramUploadData(u8* src, u32 dst, u32 len, s32 dir, ARAMTransferCallback callback, u32 user) {
    upload(src, dst, len, 0, dir, callback, user);
}

/* void aramSyncTransferQueue(void): the copies are done when posted. */
void aramSyncTransferQueue(void) {}

static void InitStreamBuffers(void) {
    u32 i;
    aramUsedStreamBuffers = 0;
    aramFreeStreamBuffers = 0;
    aramIdleStreamBuffers = aramStreamBuffers;
    for (i = 1; i < 64; ++i) {
        aramStreamBuffers[i - 1].next = &aramStreamBuffers[i];
    }
    aramStreamBuffers[i - 1].next = 0;
    aramStream = aramTop;
}

/* void aramInit(u32 length): the zero buffer at the base, zeroed through a buffer of the game's as the original
   did, and the allocator over `length` bytes from the base. */
void aramInit(u32 length) {
    s16* tmpMem;
    u32 i;
    u32 aramBase;

    aramBase = ARGetBaseAddress();

    tmpMem = (s16*)salMalloc((s32)(sizeof(s16) * 640));

    if (tmpMem != NULL) {
        for (i = 0; i < 640; ++i) {
            tmpMem[i] = 0;
        }
        aramUploadData((u8*)tmpMem, aramBase, sizeof(s16) * 640, 0, 0, 0);
        salFree(tmpMem);
    } else {
        upload(NULL, aramBase, 0, sizeof(s16) * 640, 0, 0, 0);
    }
    aramTop = aramBase + length;
    if (aramTop > ARGetSize()) {
        aramTop = ARGetSize();
    }

    aramWrite = aramBase + sizeof(s16) * 640;
    InitStreamBuffers();
}

/* u32 aramGetZeroBuffer(void) */
u32 aramGetZeroBuffer(void) { return ARGetBaseAddress(); }

/* s32 aramStoreData(u8* src, u32 size): `size` bytes of the sample, the rest of its last 32 zeroed. */
s32 aramStoreData(u8* src, u32 size) {
    s32 start;
    u32 len;
    len = (size + 0x1F) & ~0x1Fu;
    start = (s32)aramWrite;
    if (sl_mx_samp_vfs_path != NULL && (uintptr_t)src >= SL_MX_SAMP_VFS_BASE &&
        (uintptr_t)src - SL_MX_SAMP_VFS_BASE <= (uintptr_t)sl_mx_samp_vfs_size) {
        const u32 rel = (u32)((uintptr_t)src - SL_MX_SAMP_VFS_BASE);
        const uint64_t foff = sl_mx_samp_vfs_offset + rel;
        /* Samples fitting in dedicated AICA SPU RAM stream straight into SPU RAM once (zero disc seeks during SFX
           playback); samples past SPU RAM map directly to the VFS package (zero Main RAM). */
        if (sl_mx_aram_spu_size != 0 && aramWrite + len <= sl_mx_aram_spu_size && sl_mx_aram_write_cb != NULL) {
            sl_file f = sl_mx_samp_vfs_file;
            int opened_here = 0;
            if (f.id == 0 && sl_fs_open(sl_mx_samp_vfs_path, 0, &f) == SL_OK)
                opened_here = 1;
            if (f.id != 0) {
                u8 buf[8192];
                u32 done = 0;
                while (done < size) {
                    const u32 want = size - done < (u32)sizeof(buf) ? size - done : (u32)sizeof(buf);
                    size_t got = 0;
                    if (sl_fs_read(f, foff + done, buf, want, &got) != SL_OK || got == 0)
                        break;
                    sl_mx_aram_write_cb(sl_mx_aram_user, aramWrite + done, buf, (u32)got);
                    done += (u32)got;
                }
                if (opened_here)
                    (void)sl_fs_close(f);
            }
            if (len > size && sl_mx_aram_zero_cb != NULL)
                sl_mx_aram_zero_cb(sl_mx_aram_user, aramWrite + size, len - size);
        } else if (sl_mx_aram_map_cb != NULL) {
            (void)sl_mx_aram_map_cb(sl_mx_aram_user, aramWrite, size, sl_mx_samp_vfs_path, foff);
            if (len > size && sl_mx_aram_zero_cb != NULL)
                sl_mx_aram_zero_cb(sl_mx_aram_user, aramWrite + size, len - size);
        }
        aramWrite += len;
        return start;
    }
    upload(src, aramWrite, size, len - size, 0, 0, 0);
    aramWrite += len;
    return start;
}

/* void aramRemoveData(s32 addr, s32 size): the last sample stored, as MusyX removes them, last first. */
void aramRemoveData(s32 addr, s32 size) {
    const u32 aligned = ((u32)size + 0x1F) & 0xFFFFFFE0u;
    const u32 base = ARGetBaseAddress();
    (void)addr;
    if (aramWrite < base || aligned > aramWrite - base)
        return;
    aramWrite -= aligned;
    if (sl_mx_aram_unmap_cb != NULL && aligned != 0)
        sl_mx_aram_unmap_cb(sl_mx_aram_user, aramWrite, aligned);
}

/* u8 aramAllocateStreamBuffer(u32 len) */
u8 aramAllocateStreamBuffer(u32 len) {
    ARAMStreamBuffer* p;
    ARAMStreamBuffer* found;
    ARAMStreamBuffer* prev;
    u32 best;
    u32 size;
    p = aramFreeStreamBuffers;
    size = (len + 0x1F) & ~0x1Fu;
    found = NULL;
    prev = NULL;
    best = 0xFFFFFFFFu;
    while (p != NULL) {
        if (p->allocLength == size) {
            found = p;
            break;
        }
        if (p->allocLength > size && best > p->allocLength) {
            found = p;
            best = p->allocLength;
        }
        prev = p;
        p = p->next;
    }
    if (found == NULL) {
        p = aramIdleStreamBuffers;
        if (p != NULL && aramStream - size >= aramWrite) {
            found = p;
            aramIdleStreamBuffers = p->next;
            p->allocLength = size;
            p->length = size;
            aramStream -= size;
            p->aram = aramStream;
            p->next = aramUsedStreamBuffers;
            aramUsedStreamBuffers = p;
        }
    } else {
        /* The original's unlink: `prev` is the entry before the exact fit, but with no exact fit it is the free
           list's last entry, whatever the best fit is. Then the best fit, when it is that last entry, stays on the
           free list with the used list behind it; otherwise the last entry is pointed at the best fit's next one
           and the free list loops. */
        if (prev != NULL) {
            prev->next = found->next;
        } else {
            aramFreeStreamBuffers = found->next;
        }
        found->length = size;
        found->next = aramUsedStreamBuffers;
        aramUsedStreamBuffers = found;
    }
    if (found == NULL) {
        return 0xFF;
    }
    return (u8)(found - aramStreamBuffers);
}

/* u32 aramGetStreamBufferAddress(u8 i, u32* out) */
u32 aramGetStreamBufferAddress(u8 i, u32* out) {
    if (out != 0) {
        *out = aramStreamBuffers[i].length;
    }
    return aramStreamBuffers[i].aram;
}

/* void aramFreeStreamBuffer(u8 id) */
void aramFreeStreamBuffer(u8 id) {
    ARAMStreamBuffer* fSb;
    ARAMStreamBuffer* sb;
    ARAMStreamBuffer* lastSb;
    ARAMStreamBuffer* nextSb;
    u32 minAddr;

    fSb = &aramStreamBuffers[id];
    lastSb = 0;
    sb = aramUsedStreamBuffers;

    while (sb != 0) {
        if (sb == fSb) {
            if (lastSb != 0) {
                lastSb->next = fSb->next;
            } else {
                aramUsedStreamBuffers = fSb->next;
            }
            break;
        } else {
            lastSb = sb;
            sb = sb->next;
        }
    }

    if (fSb->aram == aramStream) {
        fSb->next = aramIdleStreamBuffers;
        aramIdleStreamBuffers = fSb;
        minAddr = 0xFFFFFFFFu;
        sb = aramUsedStreamBuffers;
        while (sb != 0) {
            if (sb->aram <= minAddr) {
                minAddr = sb->aram;
            }
            sb = sb->next;
        }

        /* The original's sweep: lastSb never moves past an entry it keeps, so taking one out after a kept one
           drops the kept ones before it from the free list. */
        lastSb = 0;
        sb = aramFreeStreamBuffers;
        while (sb != 0) {
            nextSb = sb->next;
            if (sb->aram < minAddr) {
                if (lastSb != 0) {
                    lastSb->next = sb->next;
                } else {
                    aramFreeStreamBuffers = sb->next;
                }

                sb->next = aramIdleStreamBuffers;
                aramIdleStreamBuffers = sb;
            }
            sb = nextSb;
        }

        aramStream = minAddr != 0xFFFFFFFFu ? minAddr : aramTop;
        return;
    }
    fSb->next = aramFreeStreamBuffers;
    aramFreeStreamBuffers = fSb;
}

int sl_mx_aram_is_stream(u32 addr) {
    u32 i;
    /* By the entries, not the lists, which the original's bugs can leave looped. An entry keeps its address from
       its first allocation; none is at 0, below the base. */
    for (i = 0; i < 64; ++i) {
        if (aramStreamBuffers[i].aram != 0 && aramStreamBuffers[i].aram == addr)
            return 1;
    }
    return 0;
}

void sl_mx_aram_shutdown(void) {
    if (transfer_irq.id != 0 && sl_os_is_started())
        sl_os_irq_destroy(transfer_irq);
    transfer_irq.id = 0;
    memset(&aramQueueLo, 0, sizeof aramQueueLo);
    memset(&aramQueueHi, 0, sizeof aramQueueHi);
    memset(aramStreamBuffers, 0, sizeof aramStreamBuffers);
    aramTop = aramWrite = aramStream = 0;
    aramUsedStreamBuffers = aramFreeStreamBuffers = aramIdleStreamBuffers = NULL;
    outside_logged = 0;
    full_logged = 0;
}
