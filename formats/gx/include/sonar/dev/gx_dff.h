// SPDX-License-Identifier: GPL-3.0-or-later
/* GX FIFO logs: reading the .dff files Dolphin's FIFO recorder writes.

   A log holds the GPU state a recording started from (the BP, CP and XF registers, XF memory and texture memory)
   and, for each frame, the bytes the game wrote to the GPU's FIFO, with the main-memory writes the FIFO's
   commands depend on: textures, vertex arrays, and the XF data indexed loads read. A frame's FIFO bytes are GX
   commands, as a display list's are, with the display lists they call already inlined; sl_gx_dl_decode() reads
   them. Each memory update applies before the FIFO byte at its position; sl_gx_dff_play() plays a frame that way,
   into main memory the caller holds.

   The reader works on a log already in memory and copies nothing: every pointer it returns points into the
   log's bytes. Dolphin writes the header, the records and the register banks in its host's byte order, little-
   endian on every host it runs on, so they are read as little-endian; FIFO bytes and memory are the console's,
   big-endian. A log reads when its minimum reader version is 6 or less, as Dolphin's own reader decides. Every range
   the log names is checked against its size.

   No function allocates. Each is thread-safe, and writes only what it is given to: the memory functions and
   sl_gx_dff_play() write main memory, and play changes the vertex state. */
#ifndef SONAR_DEV_GX_DFF_H
#define SONAR_DEV_GX_DFF_H

#include <sonar/config.h>
#include <sonar/fmt/gx/display_list.h>
#include <sonar/fmt/gx/material.h>

SL_EXTERN_C_BEGIN

/* sl_gx_dff.flags */
#define SL_GX_DFF_WII 0x1u

/* The register banks a log starts from, and how many 32-bit values each holds. */
typedef enum sl_gx_dff_bank {
    SL_GX_DFF_BP = 0,      /* 256 registers, by BP address */
    SL_GX_DFF_CP = 1,      /* 256 registers, by CP address */
    SL_GX_DFF_XF = 2,      /* 4096 words of XF memory: matrices and lights */
    SL_GX_DFF_XF_REGS = 3, /* 88 XF registers, from XF address 0x1000 */
    SL_GX_DFF_BANK_COUNT = 4
} sl_gx_dff_bank;

/* What a memory update holds, as Dolphin numbers it. */
typedef enum sl_gx_dff_update_type {
    SL_GX_DFF_TEXTURE = 0x1,
    SL_GX_DFF_XF_DATA = 0x2,
    SL_GX_DFF_VERTICES = 0x4,
    SL_GX_DFF_TMEM = 0x8
} sl_gx_dff_update_type;

typedef enum sl_gx_dff_result {
    SL_GX_DFF_OK = 0,
    SL_GX_DFF_NOT_A_LOG = 1,   /* too short for a header, or the wrong magic number */
    SL_GX_DFF_UNSUPPORTED = 2, /* its minimum reader version is newer than 6 */
    SL_GX_DFF_TRUNCATED = 3,   /* a range it names runs past its end */
    SL_GX_DFF_BAD_UPDATE = 4,  /* a memory update positioned past its frame's FIFO bytes */
    SL_GX_DFF_INVALID_ARGUMENT = 5
} sl_gx_dff_result;

/* An opened log. The fields after game_id are the reader's. */
typedef struct sl_gx_dff {
    uint32_t version;
    uint32_t flags; /* SL_GX_DFF_* */
    uint32_t frame_count;
    uint32_t mem1_size; /* main memory's sizes; the retail ones before version 5 */
    uint32_t mem2_size;
    char game_id[9]; /* NUL-terminated; empty before version 6 */
    /* Texture memory, 1 MiB, or NULL before version 4. */
    const void* tmem;
    size_t tmem_size;

    const unsigned char* data;
    size_t size;
    uint64_t frame_list;
    uint64_t bank_offset[SL_GX_DFF_BANK_COUNT];
    uint32_t bank_count[SL_GX_DFF_BANK_COUNT];
} sl_gx_dff;

typedef struct sl_gx_dff_frame {
    const void* fifo; /* the FIFO bytes; NULL when fifo_size is 0 */
    uint32_t fifo_size;
    uint32_t fifo_start, fifo_end; /* the FIFO's GameCube addresses when recorded */
    uint32_t update_count;
    uint64_t updates; /* the reader's */
} sl_gx_dff_frame;

typedef struct sl_gx_dff_update {
    uint32_t fifo_position; /* the update applies before this byte of the frame's FIFO */
    uint32_t address;       /* physical: MEM1, or MEM2 when bit 28 is set */
    uint32_t type;          /* an sl_gx_dff_update_type, or another value a newer Dolphin writes */
    const void* data;       /* NULL when size is 0 */
    uint32_t size;
} sl_gx_dff_update;

/* Opens the log in size bytes at data, which must outlive dff. */
SL_DEV_API sl_gx_dff_result sl_gx_dff_open(const void* data, size_t size, sl_gx_dff* dff);

/* Register index of a bank, as the recording started; 0 past what the log holds. */
SL_DEV_API uint32_t sl_gx_dff_register(const sl_gx_dff* dff, sl_gx_dff_bank bank, uint32_t index);

/* The vertex state the recording started from, from its CP registers. */
SL_DEV_API void sl_gx_dff_vertex_state(const sl_gx_dff* dff, sl_gx_vertex_state* state);

/* The register state the recording started from, loaded as Dolphin's FIFO player loads it: the BP bank written in
   address order, masks included, except the registers that start GPU work (draw done, the PE tokens, the EFB copy,
   TLUT and TMEM preloads and a performance counter), then the XF registers, except the addresses XF does not use. */
SL_DEV_API void sl_gx_dff_register_state(const sl_gx_dff* dff, sl_gx_register_state* state);

SL_DEV_API sl_gx_dff_result sl_gx_dff_frame_get(const sl_gx_dff* dff, uint32_t index, sl_gx_dff_frame* frame);

/* A frame's memory update. Updates come in FIFO order. */
SL_DEV_API sl_gx_dff_result sl_gx_dff_update_get(const sl_gx_dff* dff, const sl_gx_dff_frame* frame, uint32_t index,
                                                 sl_gx_dff_update* update);

/* Main memory as a replay holds it: MEM1, and MEM2 for a Wii log. Each size is a power of two, and addresses wrap
   within it as Dolphin wraps them; sl_gx_dff_memory_size() gives the size for a log's mem1_size or mem2_size. */
typedef struct sl_gx_dff_memory {
    void* mem1;
    size_t mem1_size;
    void* mem2; /* NULL, with mem2_size 0, for a GameCube log */
    size_t mem2_size;
} sl_gx_dff_memory;

/* The smallest power of two holding size bytes. */
SL_DEV_API size_t sl_gx_dff_memory_size(uint32_t size);

/* size bytes at a physical address, in MEM2 when bit 28 is set, or NULL when they run past the memory's end. It
   serves sl_gx_dl_callbacks.memory, given the memory as user. */
SL_DEV_API const void* sl_gx_dff_memory_read(void* memory, uint32_t address, size_t size);

/* Writes an update's bytes to memory: SL_GX_DFF_BAD_UPDATE when they run past its end. */
SL_DEV_API sl_gx_dff_result sl_gx_dff_memory_write(sl_gx_dff_memory* memory, const sl_gx_dff_update* update);

/* Plays a frame as Dolphin's FIFO player does: its FIFO bytes decode with sl_gx_dl_decode, and each memory update
   writes to memory before the byte it names. A command an update's position splits decodes after the update, once
   all its bytes are there. Arrays read through callbacks->memory, which sl_gx_dff_memory_read can serve. An update
   that is damaged or that memory cannot hold fails with SL_GX_DL_BAD_ADDRESS. error_offset gets the frame offset
   of the command, or the position of the update, that failed. */
SL_DEV_API sl_gx_dl_result sl_gx_dff_play(const sl_gx_dff* dff, const sl_gx_dff_frame* frame, sl_gx_dff_memory* memory,
                                          sl_gx_vertex_state* state, const sl_gx_dl_callbacks* callbacks,
                                          sl_gx_vertex* scratch, uint32_t scratch_count, size_t* error_offset);

SL_EXTERN_C_END

#endif
