// SPDX-License-Identifier: GPL-3.0-or-later
/* A MusyX group in the host's order: sl_musyx_group_to_host and sl_musyx_group_release.

   The formats are those MusyX 2.0's runtime reads; no code is adapted. The places cited are in pso-decomp
   (https://github.com/zeroz41/pso-decomp, commit af26353e60), src/musyx/runtime/:

   - the project's groups, SynthGroupData (s_data.c:4), walked by sndPushGroup (s_data.c:212-237) to the group it
     names, whose ID lists ScanIDList reads (s_data.c:149-163), whose effects table, SynthFXData (s_data.c:31) of
     FX_TAB (musyx_internal.h:52), dataInsertFX takes (s_data.c:211, synthdata.c:463), and whose song pages and
     MIDI set-ups, SynthSeqPage and SynthMidiSetup (musyx_internal.h:305, :321), seqPlaySong and seqStartPlay read
     (s_data.c:306-323, seq.c:386-388, :408, :549-555);
   - the pool, SynthPoolData and SynthPoolMemData (musyx_internal.h:282, :267), whose chains GetPoolAddr walks
     (s_data.c:51-60): macros of SynthMacroStep (musyx_internal.h:63), read a step at a time (synthmacros.c:1437);
     curves, read as SynthADSRInfo (musyx_internal.h:352) by mcmdSetADSR and mcmdSetPitchADSR (synthmacros.c:318,
     :368) and as a volume table by TranslateVolume (synthmacros.c:448, :476); keymaps of SynthKeymap
     (musyx_internal.h:259), read by StartKeymap (synth.c:239); and layers of SynthLayer (musyx_internal.h:248),
     read by StartLayer (synth.c:143) with the count dataInsertLayer keeps (s_data.c:118, synthdata.c:138);
   - the sample directory, SynthSDirData (musyx_internal.h:296), which dataInsertSDir counts (synthdata.c:289),
     dataGetSample searches and reads (synthdata.c:661), and whose extraData names an SNDADPCMinfo or a
     DSPADPCMplusInfo (hw_dspctrl.h:299, :24) that the layer reads (hw_dspctrl.c:537; the kit's dspctrl.c). */
#include <sonar/alloc.h>
#include <sonar/endian.h>
#include <sonar/kit/musyx/layouts.h>
#include <sonar/kit/musyx/musyx.h>

#include <stdint.h>
#include <string.h>

/* The console's sizes of the runtime's records. */
#define CONSOLE_SDIR_BYTES 32u  /* SynthSDirData */
#define FX_TAB_BYTES 10u        /* FX_TAB */
#define PAGE_BYTES 6u           /* SynthSeqPage */
#define MIDI_SETUP_BYTES 84u    /* SynthMidiSetup: songId, reserved and 16 channels of 5 bytes */
#define ADPCM_INFO_BYTES 40u    /* SNDADPCMinfo, and DSPADPCMplusInfo before its blocks */
#define ADPCM_BLOCK_BYTES 6u    /* DSPADPCMblock */
#define KEYMAP_READ_BYTES 2044u /* SynthKeymap 0 to 127 whole, and to 255's panning: an effect's key has bit 7 set */
#define POOL_HEADER_BYTES 16u   /* SynthPoolData */

/* SynthGroupData's fields. */
#define GROUP_ID 4u    /* id, after nextOff */
#define GROUP_TYPE 6u  /* type: 1 an effects group, 0 a song group */
#define GROUP_LISTS 8u /* macroOff, sampleOff, curveOff, keymapOff, layerOff */
#define GROUP_DATA 28u /* fx.tableOff; or song.normpageOff, drumpageOff, midiSetupOff */

/* The group's ID lists, in its header's order. */
enum { LIST_MACRO, LIST_SAMPLE, LIST_CURVE, LIST_KEYMAP, LIST_LAYER, LIST_COUNT };
/* The pool's chains, in its header's order. */
enum { POOL_MACRO, POOL_CURVE, POOL_KEYMAP, POOL_LAYER, POOL_KINDS };
/* What the runtime reads a curve as, from the pool's macros that name it. */
enum { VIEW_NONE, VIEW_LINEAR, VIEW_DLS, VIEW_TABLE, VIEW_MIXED };

/* The pool chain each of the group's lists names entries of, or POOL_KINDS for the samples. */
static const unsigned list_pool_kind[LIST_COUNT] = {POOL_MACRO, POOL_KINDS, POOL_CURVE, POOL_KEYMAP, POOL_LAYER};

/* The code a claim map holds for byte `index` of a field `width` bytes wide; 0 is a byte not claimed. */
#define CLAIM(width, index) ((uint8_t)((width) << 4 | (index)))

/* The console's bytes and their copy, which has each claimed field in the host's order at `dst` + its offset. */
typedef struct conv {
    const uint8_t* src; /* the console's bytes */
    size_t size;        /* their count */
    uint8_t* dst;       /* the copy, indexed by the console's offsets */
    uint8_t* claims;    /* a CLAIM code for each of the console's bytes */
} conv;

/* The memory one call hands out: the group, then its copies. */
typedef struct group_block {
    sl_musyx_group group; /* first, so the group's address is the block's */
    size_t bytes;         /* the block's size, for sl_mem_free */
} group_block;

#define BLOCK_ALIGN 8u

static size_t round_up(size_t n, size_t to) { return (n + (to - 1)) / to * to; }

/* *total += n; 0 when the sum would wrap. */
static int add_size(size_t* total, size_t n) {
    if (n > SIZE_MAX - *total)
        return 0;
    *total += n;
    return 1;
}

static void host16_at(uint8_t* p, size_t off) {
    const uint16_t v = sl_load_be16(p + off);
    memcpy(p + off, &v, 2);
}

static void host32_at(uint8_t* p, size_t off) {
    const uint32_t v = sl_load_be32(p + off);
    memcpy(p + off, &v, 4);
}

/* Claims the field `width` bytes wide (1, 2 or 4) at `off` and writes it to the copy in the host's order, read from
   the console's bytes; a byte stays as it is. A field claimed before as the same field is left as it is, and
   *again is set when `again` is given. Returns SL_OK; SL_ERROR_INVALID_ARGUMENT for a field past the bytes' end
   or over another field's bytes; SL_ERROR_UNSUPPORTED for one off its width's alignment, which the host cannot
   read where the runtime reads it. */
static sl_result claim(const conv* c, size_t off, size_t width, int* again) {
    size_t same = 0;
    size_t i;
    if (off > c->size || width > c->size - off)
        return SL_ERROR_INVALID_ARGUMENT;
    if (off % width != 0)
        return SL_ERROR_UNSUPPORTED;
    for (i = 0; i < width; ++i) {
        const uint8_t have = c->claims[off + i];
        if (have == CLAIM(width, i))
            ++same;
        else if (have != 0)
            return SL_ERROR_INVALID_ARGUMENT;
    }
    if (same == width) {
        if (again)
            *again = 1;
        return SL_OK;
    }
    if (same != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    for (i = 0; i < width; ++i)
        c->claims[off + i] = CLAIM(width, i);
    if (width == 2) {
        const uint16_t v = sl_load_be16(c->src + off);
        memcpy(c->dst + off, &v, 2);
    } else if (width == 4) {
        const uint32_t v = sl_load_be32(c->src + off);
        memcpy(c->dst + off, &v, 4);
    }
    return SL_OK;
}

/* Claims `count` bytes from `off`, each a field of its own. */
static sl_result claim_bytes(const conv* c, size_t off, size_t count) {
    size_t i;
    for (i = 0; i < count; ++i) {
        const sl_result r = claim(c, off + i, 1, NULL);
        if (r != SL_OK)
            return r;
    }
    return SL_OK;
}

/* ---- The project --------------------------------------------------------------------------------------------- */

/* An ID list at `off`, to its 0xFFFF: single IDs, and ranges of a first ID with bit 15 set and a last ID
   (s_data.c:153-161). Sets *names when it names an ID. */
static sl_result convert_list(const conv* c, size_t off, int* names) {
    for (;;) {
        sl_result r = claim(c, off, 2, NULL);
        uint16_t v;
        if (r != SL_OK)
            return r;
        v = sl_load_be16(c->src + off);
        if (v == 0xFFFFu)
            return SL_OK;
        if (v & 0x8000u) {
            uint16_t last;
            if ((r = claim(c, off + 2, 2, NULL)) != SL_OK)
                return r;
            last = sl_load_be16(c->src + off + 2);
            /* The range's u16 counter is never past 0xFFFF, so the console's loop never ends (s_data.c:155). */
            if (last == 0xFFFFu)
                return SL_ERROR_INVALID_ARGUMENT;
            if ((v & 0x3FFFu) <= last)
                *names = 1;
            off += 4;
        } else {
            *names = 1;
            off += 2;
        }
    }
}

/* An effects table at `off`: num, reserved and num FX_TABs (s_data.c:211). */
static sl_result convert_fx(const conv* c, size_t off) {
    sl_result r;
    uint32_t num;
    uint32_t i;
    if ((r = claim(c, off, 2, NULL)) != SL_OK || (r = claim(c, off + 2, 2, NULL)) != SL_OK)
        return r;
    num = sl_load_be16(c->src + off);
    for (i = 0; i < num; ++i) {
        const size_t e = off + 4 + (size_t)i * FX_TAB_BYTES;
        /* id and macro, then maxVoices, priority, volume, panning, key and vGroup. */
        if ((r = claim(c, e, 2, NULL)) != SL_OK || (r = claim(c, e + 2, 2, NULL)) != SL_OK ||
            (r = claim_bytes(c, e + 4, FX_TAB_BYTES - 4)) != SL_OK)
            return r;
    }
    return SL_OK;
}

/* Song pages at `off`, to the one whose index is 0xFF, of which BuildTransTab reads only the index (seq.c:408). */
static sl_result convert_pages(const conv* c, size_t off) {
    for (;;) {
        sl_result r;
        if (off > c->size)
            return SL_ERROR_INVALID_ARGUMENT;
        if ((r = claim(c, off + 4, 1, NULL)) != SL_OK)
            return r;
        if (c->src[off + 4] == 0xFFu)
            return SL_OK;
        /* macro, then prio, maxVoices, index and reserved. */
        if ((r = claim(c, off, 2, NULL)) != SL_OK || (r = claim_bytes(c, off + 2, PAGE_BYTES - 2)) != SL_OK)
            return r;
        off += PAGE_BYTES;
    }
}

/* MIDI set-ups at `off`, to songId 0xFFFF (s_data.c:311). */
static sl_result convert_midi_setups(const conv* c, size_t off) {
    for (;;) {
        sl_result r;
        if ((r = claim(c, off, 2, NULL)) != SL_OK)
            return r;
        if (sl_load_be16(c->src + off) == 0xFFFFu)
            return SL_OK;
        /* reserved, then each channel's program, volume, panning, reverb and chorus. */
        if ((r = claim(c, off + 2, 2, NULL)) != SL_OK || (r = claim_bytes(c, off + 4, MIDI_SETUP_BYTES - 4)) != SL_OK)
            return r;
        off += MIDI_SETUP_BYTES;
    }
}

/* The project: the chain to the group, the group's header, lists and tables. Sets names[kind] when one of the
   group's lists names an entry of the pool's chain `kind`. */
static sl_result convert_project(const conv* c, uint16_t group, int names[POOL_KINDS]) {
    size_t g = 0;
    uint16_t type;
    uint32_t i;
    sl_result r;
    for (;;) {
        int again = 0;
        uint32_t next;
        if ((r = claim(c, g, 4, &again)) != SL_OK)
            return r;
        /* A group met twice: the console's walk never ends (s_data.c:216). */
        if (again)
            return SL_ERROR_INVALID_ARGUMENT;
        next = sl_load_be32(c->src + g);
        if (next == 0xFFFFFFFFu)
            return SL_ERROR_NOT_FOUND;
        if ((r = claim(c, g + GROUP_ID, 2, NULL)) != SL_OK)
            return r;
        if (sl_load_be16(c->src + g + GROUP_ID) == group)
            break;
        g = next;
    }

    if ((r = claim(c, g + GROUP_TYPE, 2, NULL)) != SL_OK)
        return r;
    type = sl_load_be16(c->src + g + GROUP_TYPE);
    for (i = 0; i < LIST_COUNT; ++i)
        if ((r = claim(c, g + GROUP_LISTS + 4 * i, 4, NULL)) != SL_OK)
            return r;
    if (type == 1 || type == 0)
        for (i = 0; i < (type == 1 ? 1u : 3u); ++i)
            if ((r = claim(c, g + GROUP_DATA + 4 * i, 4, NULL)) != SL_OK)
                return r;

    for (i = 0; i < LIST_COUNT; ++i) {
        int list_names = 0;
        if ((r = convert_list(c, sl_load_be32(c->src + g + GROUP_LISTS + 4 * i), &list_names)) != SL_OK)
            return r;
        if (list_names && list_pool_kind[i] < POOL_KINDS)
            names[list_pool_kind[i]] = 1;
    }
    if (type == 1)
        return convert_fx(c, sl_load_be32(c->src + g + GROUP_DATA));
    if (type == 0) {
        if ((r = convert_pages(c, sl_load_be32(c->src + g + GROUP_DATA))) != SL_OK ||
            (r = convert_pages(c, sl_load_be32(c->src + g + GROUP_DATA + 4))) != SL_OK)
            return r;
        return convert_midi_setups(c, sl_load_be32(c->src + g + GROUP_DATA + 8));
    }
    return SL_OK;
}

/* ---- The pool ------------------------------------------------------------------------------------------------ */

typedef struct pool_ctx {
    const uint8_t* src;   /* the console's pool */
    size_t size;          /* its bytes */
    const uint8_t* views; /* a VIEW_ for each curve ID */
} pool_ctx;

/* The entry of a chain at `at`: *end set for the chain's end, or the extent of its data, nextOff less its 8-byte
   header, in *ext. Returns SL_OK, or SL_ERROR_INVALID_ARGUMENT for an entry past the pool's end, a nextOff under 8,
   or a next entry past the pool's end: each a walk that leaves the pool or never ends. */
static sl_result pool_entry(const uint8_t* pool, size_t size, size_t at, int* end, size_t* ext) {
    uint32_t next;
    if (at > size || size - at < 4)
        return SL_ERROR_INVALID_ARGUMENT;
    next = sl_load_be32(pool + at);
    if (next == 0xFFFFFFFFu) {
        *end = 1;
        return SL_OK;
    }
    if (next < 8 || next > size - at || size - at - next < 4)
        return SL_ERROR_INVALID_ARGUMENT;
    *end = 0;
    *ext = next - 8u;
    return SL_OK;
}

static void note_view(uint8_t* views, uint16_t id, uint8_t view) {
    if (views[id] == VIEW_NONE)
        views[id] = view;
    else if (views[id] != view)
        views[id] = VIEW_MIXED;
}

/* Notes how the macros of the chain at `at` read their curves: as an envelope, linear or DLS, by mcmdSetADSR
   (0x0C; synthmacros.c:325-326) and as DLS by mcmdSetPitchADSR (0x20; synthmacros.c:375), and as a volume table by
   mcmdScaleVolume (0x0D; synthmacros.c:1185-1186), mcmdEnvelope and mcmdFadeIn (0x0F, 0x14; synthmacros.c:525-526),
   where curve 0xFFFF is none (synthmacros.c:482). Every step of each macro's data is read. */
static sl_result scan_macros(const uint8_t* pool, size_t size, size_t at, uint8_t* views) {
    for (;;) {
        int end = 0;
        size_t ext = 0;
        size_t s;
        const sl_result r = pool_entry(pool, size, at, &end, &ext);
        if (r != SL_OK)
            return r;
        if (end)
            return SL_OK;
        for (s = 0; s + 8 <= ext; s += 8) {
            const uint32_t p0 = sl_load_be32(pool + at + 8 + s);
            const uint32_t p1 = sl_load_be32(pool + at + 8 + s + 4);
            switch (p0 & 0x7Fu) {
            case 0x0C: note_view(views, (uint16_t)(p0 >> 8), (uint8_t)(p0 >> 24) == 0 ? VIEW_LINEAR : VIEW_DLS); break;
            case 0x20: note_view(views, (uint16_t)(p0 >> 8), VIEW_DLS); break;
            case 0x0D:
            case 0x0F:
            case 0x14: {
                const uint16_t id = (uint16_t)((p0 >> 24) | (p1 & 0xFFu) << 8);
                if (id != 0xFFFFu)
                    note_view(views, id, VIEW_TABLE);
            } break;
            default: break;
            }
        }
        at += 8 + ext;
    }
}

/* The bytes the runtime reads from the data of a `kind` entry at `data` with ID `id`, in *n, and how, in *view.
   Returns SL_OK; SL_ERROR_UNSUPPORTED for a curve the macros read in two ways; SL_ERROR_INVALID_ARGUMENT for a
   layer whose count or entries run past the pool's end. */
static sl_result entry_read(const pool_ctx* p, unsigned kind, size_t data, size_t ext, uint16_t id, size_t* n,
                            uint8_t* view) {
    *view = VIEW_NONE;
    switch (kind) {
    case POOL_CURVE:
        *view = p->views != NULL ? p->views[id] : VIEW_NONE;
        switch (*view) {
        case VIEW_LINEAR: *n = 8; break;  /* SynthADSRInfo.data.linear */
        case VIEW_DLS: *n = 20; break;    /* SynthADSRInfo.data.dls */
        case VIEW_TABLE: *n = 128; break; /* ptr[0] to ptr[0x7F] (synthmacros.c:488-491) */
        case VIEW_MIXED: return SL_ERROR_UNSUPPORTED;
        default: *n = ext; break;
        }
        return SL_OK;
    case POOL_KEYMAP: *n = KEYMAP_READ_BYTES; return SL_OK;
    case POOL_LAYER: {
        size_t num;
        if (p->size - data < 4)
            return SL_ERROR_INVALID_ARGUMENT;
        /* num, as dataInsertLayer's u16 count keeps it (s_data.c:118). */
        num = (uint16_t)sl_load_be32(p->src + data);
        *n = 4 + num * 12;
        return *n > p->size - data ? SL_ERROR_INVALID_ARGUMENT : SL_OK;
    }
    default: *n = ext; return SL_OK;
    }
}

/* Puts an entry's data, copied with the console's bytes, in the host's order for how the runtime reads it. */
static void convert_entry(uint8_t* d, unsigned kind, uint8_t view, size_t ext, size_t n) {
    size_t i;
    switch (kind) {
    case POOL_MACRO:
        for (i = 0; i + 4 <= ext; i += 4)
            host32_at(d, i);
        break;
    case POOL_CURVE:
        /* The runtime swaps the u16s itself and reads the DLS s32s byte by byte, least significant first
           (synthmacros.c:327-330, :333-348): the u16s are converted, the s32s stay as they are. */
        if (view == VIEW_LINEAR)
            for (i = 0; i < 8; i += 2)
                host16_at(d, i);
        else if (view == VIEW_DLS) {
            host16_at(d, 8);
            host16_at(d, 10);
        }
        break;
    case POOL_KEYMAP:
        /* id and prioOffset of entries 0 to 127; the rest is read only as panning bytes. */
        for (i = 0; i < 128; ++i) {
            host16_at(d, i * 8);
            host16_at(d, i * 8 + 4);
        }
        break;
    case POOL_LAYER:
        host32_at(d, 0);
        for (i = 0; i < (n - 4) / 12; ++i) {
            host16_at(d, 4 + i * 12);     /* id */
            host16_at(d, 4 + i * 12 + 6); /* prioOffset */
        }
        break;
    default: break;
    }
}

/* Copies the chain `kind` at `at` to `out`, or with `out` NULL only sizes it: each entry with room for what the
   runtime reads from it, the console's bytes after its data there and zeros past the pool's end, and its nextOff
   set to its size in the copy. Its bytes in the copy go in *bytes. */
static sl_result copy_chain(const pool_ctx* p, unsigned kind, size_t at, uint8_t* out, size_t* bytes) {
    size_t w = 0;
    for (;;) {
        int end = 0;
        size_t ext = 0;
        size_t n = 0;
        size_t area;
        uint8_t view = VIEW_NONE;
        uint16_t id;
        sl_result r = pool_entry(p->src, p->size, at, &end, &ext);
        if (r != SL_OK)
            return r;
        if (end) {
            if (out)
                memset(out + w, 0xFF, 4);
            if (!add_size(&w, 4))
                return SL_ERROR_OUT_OF_MEMORY;
            *bytes = w;
            return SL_OK;
        }
        id = sl_load_be16(p->src + at + 4);
        if ((r = entry_read(p, kind, at + 8, ext, id, &n, &view)) != SL_OK)
            return r;
        area = round_up(ext > n ? ext : n, 4);
        if (out) {
            const uint32_t next = (uint32_t)(8 + area);
            const uint16_t reserved = sl_load_be16(p->src + at + 6);
            const size_t avail = p->size - (at + 8);
            uint8_t* d = out + w + 8;
            memcpy(out + w, &next, 4);
            memcpy(out + w + 4, &id, 2);
            memcpy(out + w + 6, &reserved, 2);
            memset(d, 0, area);
            memcpy(d, p->src + at + 8, avail < area ? avail : area);
            convert_entry(d, kind, view, ext, n);
        }
        if (!add_size(&w, 8) || !add_size(&w, area))
            return SL_ERROR_OUT_OF_MEMORY;
        at += 8 + ext;
    }
}

/* ---- The sample directory ------------------------------------------------------------------------------------ */

/* The entries before the one of ID 0xFFFF, in *n. Returns SL_OK, or SL_ERROR_INVALID_ARGUMENT for a directory that
   ends before it, or with more entries than dataInsertSDir's u16 count holds (synthdata.c:292, :302). */
static sl_result count_sdir(const uint8_t* sdir, size_t size, size_t* n) {
    size_t i;
    for (i = 0;; ++i) {
        const size_t at = i * CONSOLE_SDIR_BYTES;
        if (at > size || size - at < 2)
            return SL_ERROR_INVALID_ARGUMENT;
        if (sl_load_be16(sdir + at) == 0xFFFFu) {
            *n = i;
            return SL_OK;
        }
        if (size - at < CONSOLE_SDIR_BYTES || i == 0xFFFFu)
            return SL_ERROR_INVALID_ARGUMENT;
    }
}

/* The ADPCM information at `at` of a sample whose header's length is `length`: an SNDADPCMinfo for compression
   types 0, 4 and 5, a DSPADPCMplusInfo for type 1 with a block for each place a voice may start, the start offset
   clamped below the length (synthmacros.c:180-181) and rounded up to its block (hw_dspctrl.c:537). Other types'
   extra data is not read. */
static sl_result convert_adpcm(const conv* c, size_t at, uint32_t length) {
    const uint32_t comp = length >> 24;
    size_t blocks = 0;
    size_t i;
    sl_result r;
    if (comp == 1)
        blocks = ((length & 0xFFFFFFu) + 12u) / 14u + 1u;
    else if (comp != 0 && comp != 4 && comp != 5)
        return SL_OK;
    /* numCoef, initialPS, loopPS, loopY0, loopY1 and coefTab's 16. */
    if ((r = claim(c, at, 2, NULL)) != SL_OK || (r = claim_bytes(c, at + 2, 2)) != SL_OK)
        return r;
    for (i = 4; i < ADPCM_INFO_BYTES; i += 2)
        if ((r = claim(c, at + i, 2, NULL)) != SL_OK)
            return r;
    for (i = 0; i < blocks; ++i) {
        const size_t b = at + ADPCM_INFO_BYTES + i * ADPCM_BLOCK_BYTES;
        /* Y0, Y1, PS and reserved. */
        if ((r = claim(c, b, 2, NULL)) != SL_OK || (r = claim(c, b + 2, 2, NULL)) != SL_OK ||
            (r = claim_bytes(c, b + 4, 2)) != SL_OK)
            return r;
    }
    return SL_OK;
}

/* The directory of `n` entries into `copy`: the entries at sl_musyx_sdir_entry's size, then the console's bytes
   after them, moved by the entries' growth, with the end's ID and the ADPCM information in the host's order. */
static sl_result convert_sdir(const uint8_t* sdir, size_t size, size_t n, uint8_t* copy, uint8_t* claims) {
    const size_t grow = n * (sizeof(sl_musyx_sdir_entry) - CONSOLE_SDIR_BYTES);
    const size_t entries = n * CONSOLE_SDIR_BYTES;
    conv c;
    size_t j;
    sl_result r;
    c.src = sdir;
    c.size = size;
    c.dst = copy + grow;
    c.claims = claims;
    memcpy(copy + n * sizeof(sl_musyx_sdir_entry), sdir + entries, size - entries);
    if ((r = claim(&c, entries, 2, NULL)) != SL_OK)
        return r;
    for (j = 0; j < n; ++j) {
        const uint8_t* e = sdir + j * CONSOLE_SDIR_BYTES;
        const uint32_t extra = sl_load_be32(e + 28);
        sl_musyx_sdir_entry d;
        memset(&d, 0, sizeof d);
        d.id = sl_load_be16(e);
        d.ref_cnt = sl_load_be16(e + 2);
        d.offset = sl_load_be32(e + 4);
        d.addr = (uintptr_t)sl_load_be32(e + 8);
        d.header.info = sl_load_be32(e + 12);
        d.header.length = sl_load_be32(e + 16);
        d.header.loop_offset = sl_load_be32(e + 20);
        d.header.loop_length = sl_load_be32(e + 24);
        if (extra != 0) {
            /* dataGetSample adds extraData to the directory's start (synthdata.c:682-683). */
            if (extra < entries)
                return SL_ERROR_INVALID_ARGUMENT;
            if (grow > UINT32_MAX - extra)
                return SL_ERROR_UNSUPPORTED;
            d.extra_data = (uint32_t)(extra + grow);
            if ((r = convert_adpcm(&c, extra, d.header.length)) != SL_OK)
                return r;
        }
        memcpy(copy + j * sizeof d, &d, sizeof d);
    }
    return SL_OK;
}

/* ---- The API --------------------------------------------------------------------------------------------------- */

sl_result sl_musyx_group_to_host(const void* project, size_t project_size, uint16_t group, const void* samples,
                                 const void* sdir, size_t sdir_size, const void* pool, size_t pool_size,
                                 sl_musyx_group** out) {
    const uint8_t* prj = (const uint8_t*)project;
    const uint8_t* sd = (const uint8_t*)sdir;
    const uint8_t* pl = (const uint8_t*)pool;
    size_t n = 0;
    size_t sdir_copy;
    size_t pool_copy = 0;
    size_t chain[POOL_KINDS] = {0, 0, 0, 0};
    uint32_t pool_off[POOL_KINDS] = {0, 0, 0, 0};
    int names[POOL_KINDS] = {0, 0, 0, 0};
    size_t claims_size;
    size_t views_size = 0;
    size_t temp_size = 0;
    size_t bytes = 0;
    uint8_t* temp;
    group_block* block = NULL;
    uint8_t* base;
    pool_ctx pc;
    conv c;
    unsigned k;
    sl_result r;

    if (out)
        *out = NULL;
    if (!project || !sdir || !out || (!pool && pool_size != 0) || (pool && pool_size < POOL_HEADER_BYTES))
        return SL_ERROR_INVALID_ARGUMENT;

    if ((r = count_sdir(sd, sdir_size, &n)) != SL_OK)
        return r;
    sdir_copy = sdir_size;
    if (!add_size(&sdir_copy, n * (sizeof(sl_musyx_sdir_entry) - CONSOLE_SDIR_BYTES)))
        return SL_ERROR_OUT_OF_MEMORY;

    if (pool) {
        for (k = 0; k < POOL_KINDS; ++k)
            pool_off[k] = sl_load_be32(pl + 4 * k);
        if (pool_off[POOL_MACRO] != 0)
            views_size = 65536;
    }

    claims_size = project_size > sdir_size ? project_size : sdir_size;
    temp_size = claims_size;
    if (!add_size(&temp_size, views_size))
        return SL_ERROR_OUT_OF_MEMORY;
    temp = (uint8_t*)sl_mem_alloc(temp_size, 1);
    if (!temp)
        return SL_ERROR_OUT_OF_MEMORY;
    memset(temp, 0, temp_size);
    pc.src = pl;
    pc.size = pool_size;
    pc.views = views_size != 0 ? temp + claims_size : NULL;

    if (pool) {
        pool_copy = POOL_HEADER_BYTES;
        if (pool_off[POOL_MACRO] != 0 &&
            (r = scan_macros(pl, pool_size, pool_off[POOL_MACRO], temp + claims_size)) != SL_OK)
            goto fail;
        for (k = 0; k < POOL_KINDS; ++k) {
            if (pool_off[k] == 0)
                continue;
            if ((r = copy_chain(&pc, k, pool_off[k], NULL, &chain[k])) != SL_OK)
                goto fail;
            if (!add_size(&pool_copy, chain[k])) {
                r = SL_ERROR_OUT_OF_MEMORY;
                goto fail;
            }
        }
        /* nextOff and the header's offsets are u32s, and 0xFFFFFFFF ends a chain. */
        if (pool_copy >= UINT32_MAX) {
            r = SL_ERROR_UNSUPPORTED;
            goto fail;
        }
    }

    bytes = round_up(sizeof(group_block), BLOCK_ALIGN);
    if (!add_size(&bytes, round_up(project_size, BLOCK_ALIGN)) || !add_size(&bytes, round_up(sdir_copy, BLOCK_ALIGN)) ||
        !add_size(&bytes, round_up(pool_copy, BLOCK_ALIGN)) || bytes > SIZE_MAX - BLOCK_ALIGN) {
        r = SL_ERROR_OUT_OF_MEMORY;
        goto fail;
    }
    block = (group_block*)sl_mem_alloc(bytes, BLOCK_ALIGN);
    if (!block) {
        r = SL_ERROR_OUT_OF_MEMORY;
        goto fail;
    }
    memset(block, 0, bytes);
    block->bytes = bytes;
    base = (uint8_t*)block + round_up(sizeof(group_block), BLOCK_ALIGN);
    block->group.project = base;
    block->group.project_size = project_size;
    block->group.id = group;
    block->group.samples = samples;
    base += round_up(project_size, BLOCK_ALIGN);
    block->group.sdir = base;
    block->group.sdir_size = sdir_copy;
    base += round_up(sdir_copy, BLOCK_ALIGN);
    block->group.pool = pool ? base : NULL;
    block->group.pool_size = pool_copy;

    /* The project, copied and then its group's fields claimed and converted from the console's bytes. */
    memcpy(block->group.project, project, project_size);
    c.src = prj;
    c.size = project_size;
    c.dst = (uint8_t*)block->group.project;
    c.claims = temp;
    if ((r = convert_project(&c, group, names)) != SL_OK)
        goto fail;

    if (pool) {
        uint8_t* p = (uint8_t*)block->group.pool;
        size_t at = POOL_HEADER_BYTES;
        for (k = 0; k < POOL_KINDS; ++k) {
            /* A list naming entries of a chain the pool lacks: GetPoolAddr would walk the pool's header. */
            if (names[k] && pool_off[k] == 0) {
                r = SL_ERROR_INVALID_ARGUMENT;
                goto fail;
            }
        }
        for (k = 0; k < POOL_KINDS; ++k) {
            uint32_t off = 0;
            if (pool_off[k] != 0) {
                size_t written = 0;
                off = (uint32_t)at;
                if ((r = copy_chain(&pc, k, pool_off[k], p + at, &written)) != SL_OK)
                    goto fail;
                at += written;
            }
            memcpy(p + 4 * k, &off, 4);
        }
    }

    memset(temp, 0, claims_size);
    if ((r = convert_sdir(sd, sdir_size, n, (uint8_t*)block->group.sdir, temp)) != SL_OK)
        goto fail;

    sl_mem_free(temp, temp_size, 1);
    *out = &block->group;
    return SL_OK;

fail:
    if (block)
        sl_mem_free(block, bytes, BLOCK_ALIGN);
    sl_mem_free(temp, temp_size, 1);
    return r;
}

void sl_musyx_group_release(sl_musyx_group* group) {
    group_block* block;
    if (!group)
        return;
    block = (group_block*)group;
    sl_mem_free(block, block->bytes, BLOCK_ALIGN);
}
