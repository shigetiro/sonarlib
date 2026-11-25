// SPDX-License-Identifier: GPL-3.0-or-later
/* The cards of a save store, read and changed outside a running game: by sl-card (tools/card). A card is what
   sl_memcard_insert would show: its header save and its file saves as memcard.h names them. A file save that is damaged
   or not a GCI, past slot 126, a second file of one name, or past the card's space is left out and left in the store,
   logged as at insert. Files are given in slot order.

   Each changing call checks everything before its first write: the image or GCI, the names, the space, the slots.
   Each write is one save, written atomically. A store failure part way through returns SL_MEMCARD_IO_ERROR and
   leaves every save whole:
   - creating or importing writes the header save first, then the files;
   - replacing writes the new saves over the old ones, which keeps the store's backups, then removes every other
     file save of the card, shown or not, as formatting does;
   - removing removes the files first, then the header save.

   Results are the card library's codes, as the kit's are:
   - SL_MEMCARD_NO_CARD: no such card;
   - SL_MEMCARD_NO_FILE: no file at the slot;
   - SL_MEMCARD_EXIST: the card exists, or a file of the same game, maker and name, without
     SL_MEMCARD_STORE_REPLACE;
   - SL_MEMCARD_NO_ENTRY and SL_MEMCARD_INSUFFICIENT_SPACE: the card is full;
   - SL_MEMCARD_BROKEN: a damaged header save, image or GCI, with the reason logged;
   - SL_MEMCARD_IO_ERROR: the store failed;
   - SL_MEMCARD_BUSY: a slot of this process holds the card through the same store (the same sl_save_store id),
     put in by sl_memcard_insert or by its slot setting;
   - SL_MEMCARD_FATAL_ERROR: a bad argument, a name sl_memcard_card_desc refuses among them.

   Nothing locks a card across processes: a card that a running game's slot holds is the player's not to change from
   another process, so the game is quit first.

   Any thread but interrupt context. Calls on one store are serialized by the store. A changing call holds the kit's
   lock from its check of the slots through its last write, so a slot change from a setting waits for it and then
   loads the whole card. The calls need a store and nothing else: not core os, not sl_memcard_init. */
#ifndef SONAR_KIT_CARD_STORE_H
#define SONAR_KIT_CARD_STORE_H

#include <sonar/fmt/card/card.h>
#include <sonar/kit/card/memcard.h>
#include <sonar/fs.h>

SL_EXTERN_C_BEGIN

#define SL_MEMCARD_STORE_REPLACE 0x1u /* the card, or the file of the same game, maker and name, is replaced */

/* 1 when the kit and these calls take `card` as a card's name, 0 otherwise: 1 to SL_MEMCARD_CARD_NAME_MAX_LEN
   characters of a-z, 0-9, '_' and '-', not ending in "-f" and three digits, which would read as another card's file
   save. A tool checks it before it makes anything. */
SL_API int sl_memcard_store_valid_name(const char* card);
/* The kit's serial for a card named `card` formatted at `format_time`, in console ticks: the name's FNV-1a hash
   where a card keeps its flash ID, then the format time. */
SL_API void sl_memcard_store_new_serial(const char* card, uint64_t format_time, uint8_t serial[32]);
/* Receives one card's name; returns nonzero to stop the listing. It must not call into the same store. */
typedef int (*sl_memcard_store_cards_fn)(void* user, const char* card);
/* Calls fn with each card of the store, in byte order of their names: each save that holds a "card.header"
   section. */
SL_API sl_memcard_result sl_memcard_store_cards(sl_save_store store, sl_memcard_store_cards_fn fn, void* user);
/* The card's header, its blocks, and its free blocks and files as an insert counts them. */
SL_API sl_memcard_result sl_memcard_store_info(sl_save_store store, const char* card, sl_card_image_info* out);
/* Receives one file of a card: its directory slot, its entry, and its GCI bytes, `size` of them, valid during the
   call; returns nonzero to stop the listing. */
typedef int (*sl_memcard_store_files_fn)(void* user, uint32_t file_no, const sl_card_dir_entry* entry, const void* gci,
                                         size_t size);
/* Calls fn with each file of the card, in slot order. */
SL_API sl_memcard_result sl_memcard_store_files(sl_save_store store, const char* card, sl_memcard_store_files_fn fn,
                                                void* user);
/* Makes an empty card from `format`, first removing the file saves a cut-short remove left under the name. A
   size_mbits of 0 means 16; any other than 4, 8, 16, 32, 64 or 128, or an encoding other than 0 (ANSI) or 1 (Shift
   JIS), is SL_MEMCARD_FATAL_ERROR. With SL_MEMCARD_STORE_REPLACE a card of the name is formatted over. */
SL_API sl_memcard_result sl_memcard_store_create(sl_save_store store, const char* card,
                                                 const sl_card_format_desc* format, uint32_t flags);
/* Makes the card from a card image of 4 to 128 Mbit (formats/card): its header, and its files at their slots, each
   entry as the image has it. A damaged image, or one with two files of one name, is SL_MEMCARD_BROKEN. With
   SL_MEMCARD_STORE_REPLACE a card of the name is replaced. */
SL_API sl_memcard_result sl_memcard_store_import_image(sl_save_store store, const char* card, const void* image,
                                                       size_t size, uint32_t flags);
/* Makes the card from `format`, as create does, and `count` GCI files, gcis[i] of sizes[i] bytes, at slots 0 up in
   that order, each entry as its GCI has it. Each is checked in turn: a damaged GCI is SL_MEMCARD_BROKEN, a second of
   one game, maker and name SL_MEMCARD_EXIST, the 128th SL_MEMCARD_NO_ENTRY, and one past the card's blocks
   SL_MEMCARD_INSUFFICIENT_SPACE. With SL_MEMCARD_STORE_REPLACE a card of the name is replaced as import_image
   replaces it: the new saves go over the old ones, so the old card's backups are kept. */
SL_API sl_memcard_result sl_memcard_store_import_gcis(sl_save_store store, const char* card,
                                                      const sl_card_format_desc* format, const void* const* gcis,
                                                      const size_t* sizes, uint32_t count, uint32_t flags);
/* The card as a card image: formatted with its header, then each file added at its slot in slot order
   (sl_card_image_add_file_at), so each file's first block is where the export put it and its copy counter is kept.
   Importing it and exporting again gives the same bytes. *size is the card's size, which a NULL buffer asks for;
   SL_MEMCARD_FATAL_ERROR when `capacity` is less. */
SL_API sl_memcard_result sl_memcard_store_export_image(sl_save_store store, const char* card, void* buffer,
                                                       size_t capacity, size_t* size);
/* Adds a GCI file at the card's first free slot, its entry kept as the GCI has it, and sets *file_no to the slot
   when file_no is not NULL. With SL_MEMCARD_STORE_REPLACE, it goes over the file of the same game, maker and name,
   in that file's slot. */
SL_API sl_memcard_result sl_memcard_store_add_gci(sl_save_store store, const char* card, const void* gci, size_t size,
                                                  uint32_t flags, uint32_t* file_no);
/* The GCI bytes of the file at a directory slot, 0 to 126. *size is the file's, which a NULL buffer asks for;
   SL_MEMCARD_FATAL_ERROR when `capacity` is less. */
SL_API sl_memcard_result sl_memcard_store_get_gci(sl_save_store store, const char* card, uint32_t file_no, void* buffer,
                                                  size_t capacity, size_t* size);
/* Removes the file at a directory slot, 0 to 126. */
SL_API sl_memcard_result sl_memcard_store_remove_file(sl_save_store store, const char* card, uint32_t file_no);
/* Removes the card: every file save of it, shown or not, then its header save. */
SL_API sl_memcard_result sl_memcard_store_remove(sl_save_store store, const char* card);

SL_EXTERN_C_END

#endif
