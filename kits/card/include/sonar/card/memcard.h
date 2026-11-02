/* A virtual GameCube memory card with the console card library's semantics (platform.md, Saves, Two ways to port
   save code), for ports that keep the game's card code. The port's glue maps the game's card calls to it.

   - Two slots, 0 and 1. A card is inserted into a slot, mounted before use, and unmounted; ejecting a mounted
     card calls the detach callback given at mount.
   - Files are found by name among the game's own files: the game and maker codes given at init and the name,
     compared byte for byte. A file of another game is reached only by directory slot, and only for reading and
     its status, and only when it is public (SL_CARD_PERM_PUBLIC).
   - Results are the card library's codes, values included, so glue passes them through.
   - Every call does its work before it returns. A call without a callback returns its result. A call given one
     returns SL_MEMCARD_READY once it has started, or the error that kept it from starting without calling the
     callback, as the card library's did; the callback then gets the result in interrupt context, raised through
     core os as the call ends and delivered at the next sl_os_irq_dispatch in deterministic mode (D29). Until it
     runs the slot is busy: SL_MEMCARD_BUSY from sl_memcard_get_result and from any other call on the slot.
   - Every change reaches the save store before the call returns, one save per card file, written atomically: the
     file's directory entry and blocks in the GCI layout (formats/card), so exporting a file is a copy. A card
     interrupted mid-save keeps every completed write, as the console's card did.

   Saves in the store: "<card name>" holds the card's header (its size, encoding and serial) in a section
   "card.header", and "<card name>-f<slot>" (three digits) each file in a section "card.gci". No other saves of the
   store may start with "<card name>-f".

   Calls come from game threads under the CPU token or from interrupt context, as the card library's did; a
   callback may start the slot's next operation. */
#ifndef SONAR_CARD_MEMCARD_H
#define SONAR_CARD_MEMCARD_H

#include <sonar/card/format.h>
#include <sonar/fs.h>

SL_EXTERN_C_BEGIN

#define SL_MEMCARD_SLOTS 2u
#define SL_MEMCARD_READ_SIZE 512u /* reads start and end on multiples of this */

/* The card library's result codes. */
typedef enum sl_memcard_result {
    SL_MEMCARD_READY = 0,
    SL_MEMCARD_BUSY = -1,
    SL_MEMCARD_WRONG_DEVICE = -2,
    SL_MEMCARD_NO_CARD = -3,
    SL_MEMCARD_NO_FILE = -4,
    SL_MEMCARD_IO_ERROR = -5, /* the save store could not take a change; the card is as it was */
    SL_MEMCARD_BROKEN = -6,   /* the card's header save is damaged: format it */
    SL_MEMCARD_EXIST = -7,
    SL_MEMCARD_NO_ENTRY = -8, /* all 127 directory slots are in use */
    SL_MEMCARD_INSUFFICIENT_SPACE = -9,
    SL_MEMCARD_NO_PERMISSION = -10,
    SL_MEMCARD_LIMIT = -11, /* past the file's end */
    SL_MEMCARD_NAME_TOO_LONG = -12,
    SL_MEMCARD_ENCODING = -13, /* mounted, but the card's encoding is not the console's */
    SL_MEMCARD_CANCELED = -14,
    SL_MEMCARD_FATAL_ERROR = -128 /* a bad argument: a size or offset off its unit, a slot out of range */
} sl_memcard_result;

/* An operation's completion, in interrupt context. */
typedef void (*sl_memcard_callback)(void* user, uint32_t slot, int32_t result);

typedef struct sl_memcard_desc {
    /* Where cards persist; an id of 0 keeps them in memory only, lost at shutdown or eject. */
    sl_save_store store;
    /* The running game, as its disc header names it: the owner of the files it creates and finds by name. */
    uint8_t game_code[4];
    uint8_t maker_code[2];
    /* The console's character encoding, 0 ANSI or 1 Shift JIS: what format writes and mount expects. */
    uint16_t encoding;
} sl_memcard_desc;

/* Starts the virtual card library, with both slots empty. Requires core os started. Game thread. */
SL_API sl_result sl_memcard_init(const sl_memcard_desc* desc);
/* Ejects both cards, dropping callbacks not yet delivered, and stops. Game thread. */
SL_API void sl_memcard_shutdown(void);

typedef struct sl_memcard_card_desc {
    /* The card's save name in the store: 1 to 59 characters of a-z, 0-9, '_' and '-'. */
    const char* name;
    /* For a card the store does not hold yet, which is formatted: 4, 8, 16, 32, 64 or 128; 0 means 16. */
    uint16_t size_mbits;
} sl_memcard_card_desc;

/* Inserts a card into an empty slot: the one the store holds under the name, or a newly formatted one written to
   it, with the file saves the store holds under the name. File saves that are damaged or do not fit the card are
   left in the store, logged and not shown. Fails with
   SL_ERROR_BUSY when the slot holds a card, SL_ERROR_IO when the store cannot be read or written. Game thread. */
SL_API sl_result sl_memcard_insert(uint32_t slot, const sl_memcard_card_desc* desc);
/* Ejects the slot's card. When it was mounted, its detach callback runs with SL_MEMCARD_NO_CARD in interrupt
   context; a callback of an operation not yet delivered still runs, with the operation's result. Game thread. */
SL_API void sl_memcard_eject(uint32_t slot);

/* The slot's last result: SL_MEMCARD_BUSY while an operation's callback is pending, SL_MEMCARD_NO_CARD with no
   card. */
SL_API int32_t sl_memcard_get_result(uint32_t slot);

/* Whether the slot holds a card, mounted or not, and its size and sector size. SL_MEMCARD_NO_CARD without one.
   size_mbits and sector_size may be NULL. */
SL_API int32_t sl_memcard_probe(uint32_t slot, uint32_t* size_mbits, uint32_t* sector_size);

/* Mounts the slot's card. detach runs, with detach_user, when the card is ejected while mounted. */
SL_API int32_t sl_memcard_mount(uint32_t slot, sl_memcard_callback detach, void* detach_user,
                                sl_memcard_callback callback, void* user);
/* Unmounts it, at once. */
SL_API int32_t sl_memcard_unmount(uint32_t slot);
/* Checks the mounted card: SL_MEMCARD_BROKEN when its header save is damaged. */
SL_API int32_t sl_memcard_check(uint32_t slot, sl_memcard_callback callback, void* user);
/* Formats the mounted card with the console's encoding and a new serial, removing every file. */
SL_API int32_t sl_memcard_format(uint32_t slot, sl_memcard_callback callback, void* user);

/* Free bytes (free blocks times SL_CARD_BLOCK_SIZE) and free directory slots. Either may be NULL. */
SL_API int32_t sl_memcard_free_space(uint32_t slot, uint32_t* bytes, uint32_t* files);

/* ---- Files ---- */

/* A file found or created: its directory slot, and its length in bytes. */
typedef struct sl_memcard_file {
    uint32_t slot;
    uint32_t file_no;
    uint32_t length;
} sl_memcard_file;

/* Finds the game's file of that name. SL_MEMCARD_NO_FILE when it has none. */
SL_API int32_t sl_memcard_open(uint32_t slot, const char* name, sl_memcard_file* out);
/* Opens directory slot file_no: the game's file, or a public file of another game, for reading. */
SL_API int32_t sl_memcard_open_slot(uint32_t slot, uint32_t file_no, sl_memcard_file* out);

/* Creates a file of `size` bytes, a multiple of SL_CARD_BLOCK_SIZE, its blocks filled with 0xFF as a formatted
   card's are, in the first free directory slot. SL_MEMCARD_NAME_TOO_LONG for a name of more than 32 bytes,
   SL_MEMCARD_FATAL_ERROR for a size of 0 or off the block size, SL_MEMCARD_EXIST when the game has a file of that
   name, SL_MEMCARD_NO_ENTRY, SL_MEMCARD_INSUFFICIENT_SPACE. out may be NULL. */
SL_API int32_t sl_memcard_create(uint32_t slot, const char* name, uint32_t size, sl_memcard_file* out,
                                 sl_memcard_callback callback, void* user);
/* Deletes the game's file of that name, or the game's file in a directory slot. */
SL_API int32_t sl_memcard_delete(uint32_t slot, const char* name, sl_memcard_callback callback, void* user);
SL_API int32_t sl_memcard_delete_slot(uint32_t slot, uint32_t file_no, sl_memcard_callback callback, void* user);
/* Renames the game's file. SL_MEMCARD_EXIST when the game has a file of the new name. */
SL_API int32_t sl_memcard_rename(uint32_t slot, const char* old_name, const char* new_name,
                                 sl_memcard_callback callback, void* user);

/* Reads `length` bytes at `offset` of an open file; both multiples of SL_MEMCARD_READ_SIZE, else
   SL_MEMCARD_FATAL_ERROR, and within the file, else SL_MEMCARD_LIMIT. The data is in `buffer` when the call
   returns. */
SL_API int32_t sl_memcard_read(const sl_memcard_file* file, void* buffer, uint32_t length, uint32_t offset,
                               sl_memcard_callback callback, void* user);
/* Writes the game's file: offset and length are multiples of SL_CARD_BLOCK_SIZE. The file's time becomes now. */
SL_API int32_t sl_memcard_write(const sl_memcard_file* file, const void* buffer, uint32_t length, uint32_t offset,
                                sl_memcard_callback callback, void* user);

/* ---- Directory entries ---- */

/* A file's entry, the game's or a public one: SL_MEMCARD_NO_FILE for a free slot. The virtual card keeps no block
   table, so first_block is as the file's GCI had it when it came from another card, and 0 for a file created
   here. */
SL_API int32_t sl_memcard_get_entry(uint32_t slot, uint32_t file_no, sl_card_dir_entry* out);

/* Sets where the game's file keeps its banner, icons and comment, from those fields of `graphics`
   (banner_format, icon_address, icon_formats, icon_speeds, comment_address); the time becomes now.
   SL_MEMCARD_FATAL_ERROR when the icon address is not in the file's first SL_MEMCARD_READ_SIZE bytes or the
   comment's 64 bytes cross a block. */
SL_API int32_t sl_memcard_set_graphics(uint32_t slot, uint32_t file_no, const sl_card_dir_entry* graphics,
                                       sl_memcard_callback callback, void* user);
/* Replaces the game's file's entry but for where its blocks are (first_block and block_count), as the card
   library's raw entry access does: it may change the name and the codes, but not to another file's. The time is
   the entry's. SL_MEMCARD_EXIST when the entry names another file on the card. */
SL_API int32_t sl_memcard_set_entry(uint32_t slot, uint32_t file_no, const sl_card_dir_entry* entry,
                                    sl_memcard_callback callback, void* user);
/* Sets the game's file's permissions: SL_CARD_PERM_PUBLIC, NO_COPY and NO_MOVE. SL_MEMCARD_NO_PERMISSION for
   other bits. */
SL_API int32_t sl_memcard_set_permissions(uint32_t slot, uint32_t file_no, uint8_t permissions,
                                          sl_memcard_callback callback, void* user);

SL_EXTERN_C_END

#endif
