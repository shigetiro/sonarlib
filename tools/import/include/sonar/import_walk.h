// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Walking a schema's tree: a region of console bytes laid out again at the host's sizes, its pointers moved to where
   their targets lie in the copy. An importer reads a file's relocation table into slots, calls sl_schema_walk with
   the visitors and type descriptions sl-schema writes for a schema whose pointers name their targets
   (docs/file-formats.md, "Schema files"), and writes the host's slots in the game's own table format. The walker
   knows no game's table format.

   A pointer here is a 4-byte console word holding an offset from the region's start, as a relocatable file holds
   it before the console adds its base. A slot is the byte offset of such a word that the console's relocation table
   lists, a 0 among them: a listed 0 points to the region's first byte, and a 0 no slot lists is NULL. In the copy,
   each pointer is a pointer-wide host offset from the copy's start, and the host's slots list them, for the port's
   loader to add the copy's address to.

   The types below are what sl-schema's generated code fills in. A program may also write them by hand. */
#ifndef SONAR_IMPORT_WALK_H
#define SONAR_IMPORT_WALK_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** The most levels a pointer's target goes: the pointer's own target and up to three arrays of pointers before it.
    sl-schema refuses a deeper line, and sl_schema_walk a deeper target. */
#define SL_SCHEMA_MAX_LEVELS 4

/** A structure's byte order on the console. */
typedef enum sl_schema_order {
    SL_SCHEMA_ORDER_BIG = 0,    /**< big-endian, every structure but one marked `order le` */
    SL_SCHEMA_ORDER_LITTLE = 1, /**< little-endian, `order le` */
} sl_schema_order;

/** A scalar target's element type, as the schema names it. */
typedef enum sl_schema_scalar {
    SL_SCHEMA_SCALAR_U8 = 0,
    SL_SCHEMA_SCALAR_S8 = 1,
    SL_SCHEMA_SCALAR_U16 = 2,
    SL_SCHEMA_SCALAR_S16 = 3,
    SL_SCHEMA_SCALAR_U32 = 4,
    SL_SCHEMA_SCALAR_S32 = 5,
    SL_SCHEMA_SCALAR_U64 = 6,
    SL_SCHEMA_SCALAR_S64 = 7,
    SL_SCHEMA_SCALAR_F32 = 8,
    SL_SCHEMA_SCALAR_F64 = 9,
} sl_schema_scalar;

/** What a ptr field's value means. */
typedef enum sl_schema_policy {
    /** An offset in the region: a slot lists it, or it is a 0 no slot lists, which is NULL. */
    SL_SCHEMA_POLICY_OFFSET = 0,
    /** Set by the game at run time: the copy keeps NULL, and no slot may list it. */
    SL_SCHEMA_POLICY_NULL = 1,
} sl_schema_policy;

/** What a pointer points to. */
typedef enum sl_schema_target_kind {
    SL_SCHEMA_TARGET_STRUCT = 0, /**< structures of a schema's type */
    SL_SCHEMA_TARGET_SCALAR = 1, /**< scalars, converted to the host's order */
    SL_SCHEMA_TARGET_STRING = 2, /**< a NUL-terminated byte string, the NUL included, copied as it is */
    SL_SCHEMA_TARGET_PTR = 3,    /**< pointers, each to its target's `next` */
} sl_schema_target_kind;

/** How a target's elements are counted. */
typedef enum sl_schema_count_kind {
    /** `[n]`, and a target with no count, which is 1: sl_schema_count.value. */
    SL_SCHEMA_COUNT_CONSTANT = 0,
    /** `[by PATH]`: a member of the structure holding the pointer, which its visitor reads from the converted
        structure into sl_schema_ptr.counts. */
    SL_SCHEMA_COUNT_BY = 1,
    /** `[until ...]`: up to and including the first element whose member has the value: sl_schema_count.until. */
    SL_SCHEMA_COUNT_UNTIL = 2,
    /** `[extent]`: as many whole elements as fit before the next object the walk knows, or the region's end. */
    SL_SCHEMA_COUNT_EXTENT = 3,
    /** `[call NAME]`: what the importer's function of that name answers (sl_schema_call). */
    SL_SCHEMA_COUNT_CALL = 4,
} sl_schema_count_kind;

/** An until count's member: where it lies in an element and how it is read. A whole member is read in `size` bytes
    in `order` and sign-extended when `is_signed`; a bits member is the `width` bits `shift` above the least
    significant of its `size`-byte container, sign-extended from its top bit when `is_signed`. */
typedef struct sl_schema_until {
    uint64_t offset;    /**< the member's, or its container's, byte offset from the element's start */
    uint8_t size;       /**< 1, 2, 4 or 8 */
    uint8_t order;      /**< an sl_schema_order */
    uint8_t is_signed;  /**< 1 when the member is signed */
    uint8_t is_pointer; /**< 1 for a ptr member: the value is 0, and the element ends the count only if no slot lists
                             its member */
    uint8_t shift;      /**< a bits member's shift; 0 for a whole member */
    uint8_t width;      /**< a bits member's width; 0 for a whole member */
    uint64_t value;     /**< the value that ends the count, as uint64_t; a signed one sign-extended */
} sl_schema_until;

/** A target's count. */
typedef struct sl_schema_count {
    sl_schema_count_kind kind; /**< which count, and so which of the members below it uses */
    uint64_t value;            /**< SL_SCHEMA_COUNT_CONSTANT's count, at least 1 */
    sl_schema_until until;     /**< SL_SCHEMA_COUNT_UNTIL's member and value */
    const char* call;          /**< SL_SCHEMA_COUNT_CALL's function name; NULL otherwise */
} sl_schema_count;

typedef struct sl_schema_type sl_schema_type;

/** A pointer's target: its kind and count, and for an array of pointers, what each of them points to. A string's
    count is its NUL, and its sl_schema_count is unused. */
typedef struct sl_schema_target {
    sl_schema_target_kind kind;          /**< what its elements are */
    const sl_schema_type* type;          /**< SL_SCHEMA_TARGET_STRUCT's structure; NULL otherwise */
    sl_schema_scalar scalar;             /**< SL_SCHEMA_TARGET_SCALAR's element type */
    sl_schema_order order;               /**< the byte order of a scalar target's elements or of an array's pointers */
    sl_schema_count count;               /**< how many elements */
    const struct sl_schema_target* next; /**< SL_SCHEMA_TARGET_PTR's: what its pointers point to; NULL otherwise */
} sl_schema_target;

/** One ptr field of a structure, as its visitor reports it. Valid during the callback's call. */
typedef struct sl_schema_ptr {
    /** The structure's name and the field's member, "Node.child". A failed walk's error_type and error_field
        point to this and to sl_schema_type.name, so they must outlive the walk's result. */
    const char* name;
    uint64_t console_offset;        /**< the pointer's byte offset from the visited structure's console start */
    size_t host_offset;             /**< the pointer member's byte offset from the visited host structure's start */
    sl_schema_policy policy;        /**< what its value means */
    sl_schema_order order;          /**< the byte order of its console word */
    const sl_schema_target* target; /**< what it points to; NULL when the schema names no target */
    /** One count for each level of the target, `target` first, then each `next`: the count of a constant or `by`
        count, 0 for the others, which the walker works out. NULL without a target. */
    const uint64_t* counts;
} sl_schema_ptr;

/** A visitor's callback, called once for each ptr field in the field order of the schema, each array element in
    turn. Returns nonzero to go on, 0 to stop the visit. */
typedef int (*sl_schema_visit_fn)(void* user, const sl_schema_ptr* ptr);

/** A structure of a schema, as sl-schema writes it for `<prefix>_<Name>_type`. */
struct sl_schema_type {
    const char* name;       /**< the schema's name for it */
    uint64_t console_size;  /**< its console bytes */
    uint32_t console_align; /**< the largest natural alignment of its fields' elements, at least 1 */
    size_t host_size;       /**< sizeof the port's type */
    size_t host_align;      /**< alignof the port's type */
    /** Its from_console: fills `host_size` bytes at `host` from `console_size` bytes at `console`. */
    void (*from_console)(void* host, const void* console);
    /** Its visitor, on the converted structure at `host`: returns 1 after calling `fn` for every ptr field, 0 when
        `fn` stopped it. NULL for a structure with no ptr field. */
    int (*visit)(const void* host, sl_schema_visit_fn fn, void* user);
};

/** What a `[call NAME]` count's function is asked. Valid during the call. */
typedef struct sl_schema_call_query {
    const char* name;               /**< the count's function name */
    const uint8_t* console;         /**< the region's console bytes */
    size_t console_size;            /**< their size */
    const sl_schema_target* target; /**< the target whose count is asked */
    uint64_t target_offset;         /**< the target's first element, as a byte offset in the region */
    uint64_t pointer_offset;        /**< the pointer's byte offset in the region; the root's offset for the root */
    const sl_schema_type* holder;   /**< the structure holding the pointer; NULL for an array of pointers or the root */
    uint64_t holder_offset;         /**< that structure's byte offset in the region */
    const void* holder_host;        /**< that structure converted to the host's type; NULL without a holder */
} sl_schema_call_query;

/** A count function: writes the target's element count to `count` and returns nonzero, or returns 0 to fail the
    walk with SL_SCHEMA_WALK_CALL_FAILED. Called on the walk's thread. */
typedef int (*sl_schema_call_fn)(void* user, const sl_schema_call_query* query, uint64_t* count);

/** A count function the importer registers for `[call NAME]`. */
typedef struct sl_schema_call {
    const char* name;     /**< the schema's NAME */
    sl_schema_call_fn fn; /**< the function */
    void* user;           /**< its first argument */
} sl_schema_call;

/** What sl_schema_walk lays out. sl_schema_walk copies nothing; every pointer must stay valid during its call. */
typedef struct sl_schema_walk_desc {
    const uint8_t* console; /**< the region's console bytes */
    size_t console_size;    /**< their size, at most 2^32: pointers are 4 bytes */
    /** The relocation slots: byte offsets of 4-byte pointers in the region, ascending, each at least 4 past the one
        before, as the importer read them from the console's relocation table. */
    const uint32_t* slots;
    size_t slot_count;                   /**< the number of slots; `slots` may be NULL when it is 0 */
    uint64_t root;                       /**< the root's byte offset in the region */
    const sl_schema_target* root_target; /**< what lies at the root and how many: any count but `by` */
    const sl_schema_call* calls;         /**< the count functions for `[call NAME]`; names are unique */
    size_t call_count;                   /**< the number of calls; `calls` may be NULL when it is 0 */
    /** The alignment the console gave the region's objects, at least each object's own: zero bytes up to the next
        multiple of it before an object are padding. 0 or 1: each object's own alignment alone. */
    uint32_t alignment;
    /** Likewise, before the region's end: zero bytes after the last object that end at or before its next multiple
        are padding. 0 or 1: no padding at the end. */
    uint32_t end_alignment;
} sl_schema_walk_desc;

/** One object of a walk's copy: the elements of one type over a run of console bytes, merged where pointers reach
    into them, as the walk laid them out. */
typedef struct sl_schema_walk_object {
    uint64_t console;           /**< its byte offset in the region */
    uint64_t console_size;      /**< its console bytes: its element count times one element's */
    size_t host;                /**< its byte offset in the copy */
    size_t host_size;           /**< its host bytes: its element count times one element's */
    sl_schema_target_kind kind; /**< what its elements are */
    const sl_schema_type* type; /**< SL_SCHEMA_TARGET_STRUCT's structure; NULL otherwise */
    sl_schema_scalar scalar;    /**< SL_SCHEMA_TARGET_SCALAR's element type; 0 otherwise */
    sl_schema_order order;      /**< the byte order of a scalar's elements or of an array's pointers; 0 otherwise */
} sl_schema_walk_object;

/** A walk's result. sl_schema_walk_free frees it. */
typedef struct sl_schema_walk_out {
    /** The host's bytes: every object at its host size and alignment, in the console's order, each pointer a
        pointer-wide host offset from this start. */
    void* host;
    size_t host_size;  /**< the bytes at `host` */
    size_t host_align; /**< the largest alignment of its objects; `host` is aligned to it */
    size_t* slots;     /**< the byte offset of each host pointer, ascending; NULL when there are none */
    size_t slot_count; /**< the number of slots */
    size_t root;       /**< the root's host offset */
    /** On a failure, the console byte offset the check failed at (each result's comment names it); 0 otherwise. */
    uint64_t error_offset;
    /** On a failure, the name of the object's type there ("Node", "u16", "string", "ptr"), or NULL. */
    const char* error_type;
    /** On a failure at a ptr field, its sl_schema_ptr.name, or NULL. */
    const char* error_field;
    /** The copy's objects, ascending by their console and so by their host offsets, none overlapping: where each
        console object lies in the copy, for a format whose code converts some targets itself. NULL when there are
        none. */
    sl_schema_walk_object* objects;
    size_t object_count; /**< the number of objects */
} sl_schema_walk_out;

/** The result of sl_schema_walk: SL_SCHEMA_WALK_OK or the check that failed. sl_schema_walk_result_string describes
    each. */
typedef enum sl_schema_walk_result {
    SL_SCHEMA_WALK_OK = 0,
    /** A slot no ptr field reached; error_offset is the lowest such slot. */
    SL_SCHEMA_WALK_UNREACHED_SLOT = 1,
    /** A ptr field of policy offset holding a value other than 0 that no slot lists; error_offset is the field's. */
    SL_SCHEMA_WALK_UNLISTED_POINTER = 2,
    /** Console bytes no object covers that are not zero padding at an alignment; error_offset is the first. */
    SL_SCHEMA_WALK_UNCOVERED_BYTE = 3,
    /** A slot listing a ptr field of policy null, which the game sets; error_offset is the slot. */
    SL_SCHEMA_WALK_NULL_SLOT = 4,
    /** A slot listing a ptr field the schema gives no target; error_offset is the slot. */
    SL_SCHEMA_WALK_NO_TARGET = 5,
    /** An object, or a pointer's target, past the region's end; error_offset is its start. */
    SL_SCHEMA_WALK_OUT_OF_RANGE = 6,
    /** Two objects of different types over the same bytes, a pointer into one at a place that is no element's
        start, or one slot reached as two targets; error_offset is the later object's start or the slot. */
    SL_SCHEMA_WALK_OVERLAP = 7,
    /** A string or an until count that reaches the region's end first; error_offset is its start. */
    SL_SCHEMA_WALK_UNTERMINATED = 8,
    /** An extent that leaves bytes before the next object that are not zero padding at an alignment, or whose end
        later objects kept moving; error_offset is its start. */
    SL_SCHEMA_WALK_BAD_EXTENT = 9,
    /** A `[call NAME]` count whose NAME no sl_schema_call names; error_offset is the target's. */
    SL_SCHEMA_WALK_NO_CALL = 10,
    /** A count function that returned 0; error_offset is the target's. */
    SL_SCHEMA_WALK_CALL_FAILED = 11,
    /** Slots not ascending, closer than 4 bytes, or past the region's end; error_offset is the first bad one. */
    SL_SCHEMA_WALK_BAD_SLOTS = 12,
    /** An allocation failed. */
    SL_SCHEMA_WALK_OUT_OF_MEMORY = 13,
    /** A NULL pointer where one is needed, a region past 2^32 bytes, a root counted `by`, a target deeper than
        SL_SCHEMA_MAX_LEVELS, or a malformed target or type. */
    SL_SCHEMA_WALK_INVALID_ARGUMENT = 14,
    /** An `[extent]` count in sl_schema_walk_gaps: an extent ends at the next object the walk knows, and bytes the
        root does not reach may lie before that object; error_offset is the extent's start. */
    SL_SCHEMA_WALK_GAP_EXTENT = 15,
} sl_schema_walk_result;

/** Lays out the tree `desc` describes.
    1. From the root, it reaches every object through the visitors: a structure's element is converted with its
       from_console and visited once for each console offset, so a target several pointers share is laid out once.
    2. It counts each target: constant and `by` counts as the visitor gives them, until counts and strings by their
       console bytes, call counts from desc->calls, and extents last, one element at a time, each up to the next
       object known. An object found later inside an extent shortens it, and the walk starts again.
    3. It checks the coverage: every slot reached by a ptr field, every ptr field's value listed by a slot or 0 or
       its policy null, and every console byte inside an object or zero padding at an alignment. Objects of one
       type that overlap merge into one, when one starts at an element of the other: a pointer into an array or a
       string's tail.
    4. It lays the objects out in the console's order, each at its host alignment, converts them, writes each
       pointer as its target's host offset, and lists the host's slots.
    On SL_SCHEMA_WALK_OK, fills `out`, which sl_schema_walk_free frees. On a failure, `out` holds NULL and zeros
    but for error_offset, error_type and error_field; nothing needs freeing. Allocates through sl_mem. Any thread;
    the walk calls the visitors and count functions on it. */
SL_API sl_schema_walk_result sl_schema_walk(const sl_schema_walk_desc* desc, sl_schema_walk_out* out);

/** Frees what sl_schema_walk put in `out` and zeroes it. NULL, or an `out` already freed or zeroed, is ignored. Any
    thread. */
SL_API void sl_schema_walk_free(sl_schema_walk_out* out);

/** A short English description of a result, "unknown result" for a value not listed; a static string. Any
    thread. */
SL_API const char* sl_schema_walk_result_string(sl_schema_walk_result result);

/** A gap of sl_schema_walk_gaps: a run of the region's bytes that the root does not reach, kept in the copy at its
    console size. */
typedef struct sl_schema_walk_gap {
    uint64_t console; /**< its first byte's offset in the region */
    uint64_t size;    /**< its bytes, as many in the copy as in the region */
    size_t host;      /**< its byte offset in the copy */
} sl_schema_walk_gap;

/** sl_schema_walk for a region that holds bytes its root does not reach, such as a file whose tool kept models that
    nothing refers to any more. It reaches, counts, converts and writes the objects as sl_schema_walk does, and
    differs in the coverage check and in the copy:
    - A slot that lies in an object the walk reached must still be one of its ptr fields: one that is not fails with
      SL_SCHEMA_WALK_UNREACHED_SLOT, error_type the object's type. A slot outside every object is no failure.
    - The bytes between two objects, before the first or after the last that are not zero padding at an alignment, or
      that hold a slot, are a gap: the whole run from the end of the object before to the start of the object after,
      or to the region's end. Nothing is read from a gap, and no slot of the copy lies in one.
    - The copy holds each gap where the console's bytes were, between the same objects: `size` bytes of `fill` at
      `host`, with no alignment of its own. The object after it lies at its own host alignment. A port can so mark the
      gaps of what it loads as bytes that must not be read, and a read that walks off a reached object meets `fill`,
      not another object's bytes.
    - No target may be counted by `[extent]`, which fails with SL_SCHEMA_WALK_GAP_EXTENT: use a count the bytes or
      the importer give.
    - A pointer to no elements whose console value lies in a gap points to the same byte of the gap in the copy.
    A pointer of a reached object never points into a gap otherwise: what it points to is reached and laid out. A
    region without extents that sl_schema_walk lays out has no gap, and its copy here is the same.
    On SL_SCHEMA_WALK_OK, fills `out` as sl_schema_walk does, and `*gaps` and `*gap_count` with the gaps, ascending
    by their console and so by their host offsets, `*gaps` NULL when there are none; sl_schema_walk_free frees `out`
    and sl_schema_walk_gaps_free the gaps. On a failure, `out` is as sl_schema_walk leaves it, `*gaps` NULL and
    `*gap_count` 0. A NULL `gaps` or `gap_count` is SL_SCHEMA_WALK_INVALID_ARGUMENT. Allocates through sl_mem. Any
    thread; the walk calls the visitors and count functions on it. */
SL_API sl_schema_walk_result sl_schema_walk_gaps(const sl_schema_walk_desc* desc, uint8_t fill, sl_schema_walk_out* out,
                                                 sl_schema_walk_gap** gaps, size_t* gap_count);

/** Frees the `gap_count` gaps sl_schema_walk_gaps listed at `gaps`. NULL is ignored. Any thread. */
SL_API void sl_schema_walk_gaps_free(sl_schema_walk_gap* gaps, size_t gap_count);

SL_EXTERN_C_END

#endif
