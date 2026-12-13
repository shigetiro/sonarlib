// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Kit registry and lifecycle hooks: lets both built-in and third-party middleware kits register themselves with
   sonarlib's core runtime without core depending on any specific kit.

   A kit registers an sl_kit_desc with sl_kit_register (which validates header/runtime version compatibility against
   SL_VERSION) and unregisters with sl_kit_unregister. During frame recording, a port or adapter may call
   sl_kit_notify_frame_begin and sl_kit_notify_frame_end so every registered render kit receives tick boundaries in
   registration order; sl_shutdown automatically invokes each remaining kit's on_shutdown hook in reverse registration
   order before shutting down the renderer and audio modules.

   Thread safety: registration, queries, and stats formatting are safe from any thread. Frame callbacks run on the
   calling thread (normally the game thread) with the registry lock released so kits may freely call sonarlib APIs. */
#ifndef SONAR_KIT_H
#define SONAR_KIT_H

#include <sonar/config.h>
#include <sonar/result.h>
#include <sonar/version.h>

#include <stddef.h>
#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Forward declaration of a frame handle (sonar/render/frame.h). */
typedef struct sl_frame sl_frame;

/** Maximum length (including terminating NUL) of a kit name. */
#define SL_KIT_MAX_NAME 64u
/** Maximum length (including terminating NUL) of a kit version string. */
#define SL_KIT_MAX_VERSION 32u
/** Maximum length (including terminating NUL) of a kit description. */
#define SL_KIT_MAX_DESCRIPTION 128u

/** @name sl_kit_desc.flags */
/** @{ */
#define SL_KIT_FLAG_RENDER 0x1u      /**< records rendering resources or frame draws */
#define SL_KIT_FLAG_AUDIO 0x2u       /**< drives audio voices, streams, or DSP rendering */
#define SL_KIT_FLAG_SDK 0x4u         /**< stands in for console SDK or OS libraries */
#define SL_KIT_FLAG_THIRD_PARTY 0x8u /**< external / third-party kit built outside sonarlib */
/** @} */

/** Registration descriptor for a built-in or third-party kit. */
typedef struct sl_kit_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_kit_desc); /**< in C: SL_SIZE(sl_kit_desc) */
    /** Unique identifier (1..63 ASCII letters, digits, '_', '-', '.'), e.g. "j3d" or "acme.mykit". Required. */
    const char* name;
    const char* version;     /**< optional semantic version string, e.g. "0.1.0"; NULL means "0.0.0" */
    const char* description; /**< optional one-line summary; NULL means "" */
    uint32_t flags;          /**< bitmask of SL_KIT_FLAG_* */
    void* user;              /**< opaque pointer passed to every callback below */
    /** Optional hook invoked by sl_kit_notify_frame_begin on the game thread. */
    void (*on_frame_begin)(void* user, sl_frame* frame);
    /** Optional hook invoked by sl_kit_notify_frame_end before sl_frame_submit on the game thread. */
    void (*on_frame_end)(void* user, sl_frame* frame);
    /** Optional cleanup hook invoked by sl_shutdown (in reverse registration order) if still registered. */
    void (*on_shutdown)(void* user);
    /** Optional one-line status/stats formatter into buf (NUL-terminated); returns bytes written (excluding NUL). */
    size_t (*on_stats)(void* user, char* buf, size_t buf_size);
} sl_kit_desc;

/** Read-only snapshot of a registered kit's metadata, returned by sl_kit_get_info and sl_kit_list. */
typedef struct sl_kit_info {
    uint32_t struct_size SL_SIZE_INIT(sl_kit_info); /**< in C: SL_SIZE(sl_kit_info) */
    char name[SL_KIT_MAX_NAME];                     /**< NUL-terminated kit identifier */
    char version[SL_KIT_MAX_VERSION];               /**< NUL-terminated kit version */
    char description[SL_KIT_MAX_DESCRIPTION];       /**< NUL-terminated kit summary */
    uint32_t flags;                                 /**< SL_KIT_FLAG_* */
    uint32_t sonar_version;                         /**< SL_VERSION the kit was compiled against */
} sl_kit_info;

/** Registers a kit with sonarlib's runtime, verifying ABI compatibility against SL_VERSION.
    Returns SL_OK, SL_ERROR_VERSION_MISMATCH if built against an incompatible sonarlib version,
    SL_ERROR_INVALID_ARGUMENT for a NULL/unsized desc, invalid name, or unknown flag, or
    SL_ERROR_ALREADY_INITIALIZED if a kit with the same name is already registered. Any thread. */
#define sl_kit_register(desc) sl_kit_register_versioned((desc), SL_VERSION)

/** Explicit-version form of sl_kit_register, for bindings or plugins passing their own SL_VERSION. Any thread. */
SL_API sl_result sl_kit_register_versioned(const sl_kit_desc* desc, uint32_t header_version);

/** Unregisters a kit by name (does NOT call on_shutdown; the caller owns explicit teardown).
    Returns SL_OK, SL_ERROR_INVALID_ARGUMENT for NULL/empty name, or SL_ERROR_NOT_FOUND. Any thread. */
SL_API sl_result sl_kit_unregister(const char* name);

/** Returns nonzero if a kit with the given name is currently registered, 0 otherwise. Any thread. */
SL_API int sl_kit_is_registered(const char* name);

/** Copies metadata for a registered kit into *out. Returns SL_OK, SL_ERROR_INVALID_ARGUMENT, or SL_ERROR_NOT_FOUND.
    Any thread. */
SL_API sl_result sl_kit_get_info(const char* name, sl_kit_info* out);

/** Returns the user pointer registered for name, or NULL if not found. Any thread. */
SL_API void* sl_kit_get_user(const char* name);

/** Returns the number of currently registered kits. Any thread. */
SL_API uint32_t sl_kit_count(void);

/** Copies up to capacity registered kit descriptors into out, and writes the total number of registered kits into
 *out_count (if non-NULL). Passing out == NULL with capacity == 0 queries the total count. Any thread. */
SL_API sl_result sl_kit_list(sl_kit_info* out, uint32_t capacity, uint32_t* out_count);

/** Formats one-line stats from a kit's on_stats callback into buf. Returns SL_OK (empty string if no on_stats),
    SL_ERROR_NOT_FOUND, or SL_ERROR_INVALID_ARGUMENT. Any thread. */
SL_API sl_result sl_kit_format_stats(const char* name, char* buf, size_t buf_size);

/** Invokes every registered kit's on_frame_begin callback in registration order. Game thread. */
SL_API void sl_kit_notify_frame_begin(sl_frame* frame);

/** Invokes every registered kit's on_frame_end callback in reverse registration order. Game thread. */
SL_API void sl_kit_notify_frame_end(sl_frame* frame);

SL_EXTERN_C_END

#endif
