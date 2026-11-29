// SPDX-License-Identifier: GPL-3.0-or-later
/* Reading and writing the caller's sized structs, the ones whose first field is struct_size (SL_SIZE, config.h).
   Internal: not installed.

   A struct's first size is its sizeof when it was first published; its full size is its sizeof in this library.
   A caller's struct_size between them is a caller built before the struct grew: the fields it lacks read as zero,
   every sized struct's default. When a sized struct grows, its readers and writers pass its first size, which until
   then is its full size. */
#ifndef SONAR_BASE_SIZED_H
#define SONAR_BASE_SIZED_H

#include <sonar/config.h>

#include <stddef.h>

SL_EXTERN_C_BEGIN

/* The caller's struct `in`, never NULL, as `full` bytes: `in` itself when its struct_size is `full`; when it is from
   `first` to `full`, its bytes copied into `scratch` (`full` bytes, need not be initialized) with zeros after them and
   its struct_size made `full`, and `scratch`; otherwise NULL, with an error naming `type`. Any thread. */
const void* sl_sized_read(const void* in, void* scratch, size_t first, size_t full, const char* type);
/* Fills the caller's struct `out`, never NULL, from `value` (`full` bytes): the bytes its struct_size covers, which
   must be from `first` to `full`, keeping its struct_size. 0, with an error naming `type` and `out` untouched, for
   any other struct_size; 1 otherwise. Any thread. */
int sl_sized_write(void* out, const void* value, size_t first, size_t full, const char* type);
/* Nonzero when `p`, never NULL, has a struct_size from `first` to `full`; 0, with an error naming `type`, otherwise.
   For an output to check before the work that fills it. Any thread. */
int sl_sized_check(const void* p, size_t first, size_t full, const char* type);

SL_EXTERN_C_END

/* The caller's T at `in` as a whole T, or NULL after logging: `in` itself when it is the library's size, else a copy in
   `scratch` (a T* the caller provides). */
#ifdef __cplusplus
#define SL_SIZED_READ(T, in, scratch)                                                                                  \
    ((in)->struct_size == sizeof(T) ? (in)                                                                             \
                                    : static_cast<const T*>(sl_sized_read((in), (scratch), sizeof(T), sizeof(T), #T)))
#else
#define SL_SIZED_READ(T, in, scratch)                                                                                  \
    ((in)->struct_size == sizeof(T) ? (in) : (const T*)sl_sized_read((in), (scratch), sizeof(T), sizeof(T), #T))
#endif
/* Fills the caller's T at `out` from the T `value`; nonzero when it could, 0 after logging. */
#define SL_SIZED_WRITE(T, out, value) sl_sized_write((out), &(value), sizeof(T), sizeof(T), #T)
/* Nonzero when the caller's T at `p` has a struct_size the library can fill or read, 0 after logging. */
#define SL_SIZED_CHECK(T, p) ((p)->struct_size == sizeof(T) || sl_sized_check((p), sizeof(T), sizeof(T), #T))

/* The same three for a T that grew after it was published: `field` is the first field appended to it, so its first
   size is offsetof(T, field), the size of a T built before it grew. */
#ifdef __cplusplus
#define SL_SIZED_READ_GROWN(T, field, in, scratch)                                                                     \
    ((in)->struct_size == sizeof(T)                                                                                    \
         ? (in)                                                                                                        \
         : static_cast<const T*>(sl_sized_read((in), (scratch), offsetof(T, field), sizeof(T), #T)))
#else
#define SL_SIZED_READ_GROWN(T, field, in, scratch)                                                                     \
    ((in)->struct_size == sizeof(T) ? (in)                                                                             \
                                    : (const T*)sl_sized_read((in), (scratch), offsetof(T, field), sizeof(T), #T))
#endif
#define SL_SIZED_WRITE_GROWN(T, field, out, value) sl_sized_write((out), &(value), offsetof(T, field), sizeof(T), #T)
#define SL_SIZED_CHECK_GROWN(T, field, p)                                                                              \
    ((p)->struct_size == sizeof(T) || sl_sized_check((p), offsetof(T, field), sizeof(T), #T))

#endif
