# Files and saves

This page covers the file system a port reads its game's data through and writes the player's files to, and the save
store that keeps the player's saves, with the memory card files that move in and out of it. Read it when you mount
the game's data, port the game's file or save code, or move saves between a port, Dolphin and a console.

The API is in `sonar/fs.h` (the file system), `sonar/save.h` (the save store), and the card kit's
`sonar/kit/card/card.h` and `sonar/kit/card/store.h`. The headers give each function's full contract.
`examples/saves` in the repository is a whole program that writes a file and reads it back, then writes a save and
loads it, migrating one of its sections.

## Starting the file system

`sl_fs_init` starts the file system, on the main thread after `sl_init`. It starts the threads that run asynchronous
reads, creates the player's user directories when they are missing, and mounts two of them:

```c
sl_fs_desc fs = {SL_SIZE(sl_fs_desc)};
fs.org_name = "example-org"; /* NULL: no organization directory */
fs.app_name = "example-port"; /* NULL: "sonarlib" */
sl_result result = sl_fs_init(&fs);
```

| Mount | Holds | Writable |
|---|---|---|
| `user:` | the data directory, with `user:saves` for the save store and `user:logs` for [logs](logging.md) | yes |
| `config:` | the config directory, with the [settings file](settings-and-overlay.md#the-settings-file) | yes |

`sl_fs_desc.user_root` puts every user directory under one host directory instead, for a portable install or a test:
the data directory is the root itself, and the saves, config and cache directories are its `saves`, `config` and
`cache` subdirectories. `SL_FS_INIT_NO_USER_MOUNT` mounts neither. `sl_shutdown` stops the file system after the CPU
model; `sl_fs_shutdown` stops it earlier. Either closes the files still open and removes every mount.

### User directories

`sl_fs_user_dir` gives the host path of each user directory, for a port that needs one outside the file system, such
as the cache directory, which nothing mounts:

| Kind | Linux | Windows | macOS |
|---|---|---|---|
| `SL_USER_DIR_DATA` | `$XDG_DATA_HOME/org/app` | `%APPDATA%\org\app` | `~/Library/Application Support/org/app` |
| `SL_USER_DIR_SAVES` | `saves` in the data directory | the same | the same |
| `SL_USER_DIR_CONFIG` | `$XDG_CONFIG_HOME/org/app` | the data directory | the data directory |
| `SL_USER_DIR_CACHE` | `$XDG_CACHE_HOME/org/app` | `%LOCALAPPDATA%\org\app\cache` | `~/Library/Caches/org/app` |

On Linux an XDG variable that is unset or not an absolute path means its default under the home directory. The
Windows and macOS locations are not tested.

## Paths

A virtual path is a mount name, a colon and a path in the mount: `game:stage/forest.pak`, `user:saves`. Mount names
are 1 to 31 characters of `a-z`, `0-9` and `_`. Both `/` and `\` separate components, empty components and `.` are
dropped, and `..` removes the component before it but never leaves the mount. A component holds no `:` and no control
character. Paths are UTF-8, at most `SL_FS_PATH_SIZE` bytes with the terminating NUL.

Several mounts may share a name. Reads search them newest first, so a later mount layers over an earlier one; writes,
removals and new directories go to the newest writable layer. `sl_fs_list` merges the layers' entries and lists them
in byte order.

The console's disc file system finds names without regard to ASCII case. A mount made with
`SL_MOUNT_CASE_INSENSITIVE` does the same on a case-sensitive host: an exact match wins, otherwise each component
matches the entry equal to it under ASCII case folding. Other mounts match names as the host does.

## Mounting the game's data

The library mounts only `user:` and `config:`. The game's data is the port's to mount, under a name the port picks;
`game:` is the usual one, and the one the Dolphin SDK kit's DVD calls read unless told otherwise. There are three
ways to provide it:

| Source | Call | Writes |
|---|---|---|
| A package the port's importer wrote from the player's disc | `sl_fs_mount` with `SL_MOUNT_PACKAGE` | refused |
| A host directory, such as an extracted disc | `sl_fs_mount`, usually with `SL_MOUNT_CASE_INSENSITIVE` | with `SL_MOUNT_WRITABLE` |
| Anything the port serves itself: a disc image, an archive, memory | `sl_fs_mount_backend` | when the backend has them |

A port may layer several mounts under one name, such as a directory of its own files over the package.

### Packages

A package is the native data a port's importer writes once from the player's disc: one file of entries, each the
output of a conversion, read in place. The file system checks the package's header when it mounts, and each entry's
hash at its first open.

```c
sl_mount_desc desc = {SL_SIZE(sl_mount_desc)};
desc.name = "game";
desc.host_path = package_path; /* a host path */
desc.flags = SL_MOUNT_PACKAGE | SL_MOUNT_CASE_INSENSITIVE;
desc.importer = "example-port"; /* the id the importer wrote */
desc.importer_version = 3;      /* the version the importer wrote */
sl_mount mount;
sl_result result = sl_fs_mount(&desc, &mount);
```

| Result | Meaning | What the port tells the player |
|---|---|---|
| `SL_ERROR_NOT_FOUND` | no package at the path | run the importer |
| `SL_ERROR_IO` | the package is damaged | run the importer again |
| `SL_ERROR_VERSION_MISMATCH` | another importer, importer version, format or ABI wrote it | run this build's importer |

A package is read only: writes, removals and new directories through it are `SL_ERROR_UNSUPPORTED`. An entry whose
data does not match its hash is `SL_ERROR_IO` from its first open on. [File formats](file-formats.md#package-format)
gives the layout, and the `sl-package` tool lists, verifies and extracts a package
([the host tools](building.md#the-host-tools)).

The importer is a host program of the port's, linked with `sonar::import` (`sonar/import.h`). It begins an import with
the player's disc image or extracted disc, its output and cache paths, and its id and version (`sl_import_begin`). It
adds each entry with the disc ranges it reads and the conversion that makes it (`sl_import_add`), and finishes
(`sl_import_finish`). A conversion may also write entries it derives from the same inputs, each at a path of its own
(`sl_import_write_entry`), such as a part of a converted file that the port finds by its hash; a part that several
files share, at the same path with the same bytes, is kept once. An entry whose
conversion, recipe version and input bytes match an earlier run's, made by the same build of the importer, is taken
from the cache, with the entries its conversion derived. The build is told by the SHA-1 of the importer's executable
file, so an importer built again with other code converts every entry again, whether or not a recipe's version was
bumped: a cache file is never used by code other than the code that wrote it. The package is written to a temporary
file and renamed over the output, so the output is always a whole package, and the same inputs give the same bytes.
Then the cache files no entry of that import used are removed, so the cache holds the last import's: a cache directory
is one importer's.

### The disc for the SDK's DVD calls

A port that keeps the game's DVD calls links the Dolphin SDK kit
([Kits and formats](kits-and-formats.md#the-dolphin-sdk-kit)), whose `DVDInit` lists the mount named by
`sl_dolphin_sdk_desc.disc`, `game:` by default. That mount may be a package, a host directory or a port's backend:

- A mount with `sys/boot.bin` and `files/`, the layout `sl-disc` extracts, has `files/` as the disc's root, and the
  first 32 bytes of `sys/boot.bin` as the disk ID.
- Any other mount is the disc's root. Its disk ID comes from `sys/boot.bin` when it has one, and is zeros otherwise,
  with a warning in the log.

The disk ID gives the game and maker codes that card files are made with, so a package that the SDK kit reads holds
`sys/boot.bin`. Names are found without regard to case, and a read copies the bytes when it is issued. The drive is
always ready, and nothing streams audio.

### A port's own mounts

A port serves files itself with a backend: a set of calls, `sl_mount_backend`, mounted by `sl_fs_mount_backend`. A
disc image read through the disc format module (`sonar/fmt/disc/disc.h`), an archive in the game's own format and
data in memory are examples. `open`, `read`, `size`, `close`, `stat` and `list` are required; `write`, `remove`,
`create_directory` and `write_atomic` are optional and reach the backend only on a mount made with
`SL_MOUNT_WRITABLE`.

- Paths reach the backend relative to the mount and normalized, with `""` for its root.
- `SL_ERROR_NOT_FOUND` from `open`, `stat` or `list` hands the call to the next older mount of the name.
- `open`, `close`, `stat`, `list`, `remove`, `create_directory`, `write_atomic` and `destroy` run under the file
  system's lock and must not call the file system. `read`, `write` and `size` run on any thread at the same time as
  the rest.
- `SL_MOUNT_CASE_INSENSITIVE` tells the file system that the backend finds names without regard to case, so listings
  merge names that differ only in case.
- `destroy` runs once the mount is gone, and not when the mount fails.

A save store cannot live on a backend's mount.

## Reading and writing files

`sl_fs_open` opens a file for reading, or with `SL_FS_OPEN_WRITE` creates or truncates it in the newest writable
layer. Reads and writes are positional, so one open file serves several threads:

```c
sl_file file;
if (sl_fs_open("game:stage/forest.pak", 0, &file) == SL_OK) {
    uint64_t size = 0;
    size_t read = 0;
    sl_fs_size(file, &size);
    sl_fs_read(file, 0, buffer, (size_t)size, &read);
    sl_fs_close(file);
}
```

| Call | What it does |
|---|---|
| `sl_fs_stat` | a path's size and whether it is a directory |
| `sl_fs_list` | a directory's entries, merged across layers, in byte order |
| `sl_fs_left_out` | why a package's importer left a path out: not converted yet (and whether the game goes on without it) or of no use to the port, with the importer's reason; `SL_ERROR_NOT_FOUND` when no package mounted under the name recorded the path |
| `sl_fs_create_directory`, `sl_fs_remove` | change the newest writable layer |
| `sl_fs_write_atomic` | writes a whole file to a temporary file, flushes it and renames it over the old one |
| `sl_fs_unmount` | removes a mount, `SL_ERROR_BUSY` while a file opened through it is open |

`sl_fs_write_atomic` suits settings and other small files: a crash leaves the old file or the new one, never part of
either. Host failures come back as `SL_ERROR_NOT_FOUND`, `SL_ERROR_BUSY`, `SL_ERROR_OUT_OF_MEMORY`,
`SL_ERROR_INVALID_ARGUMENT` or `SL_ERROR_IO`.

### Asynchronous reads

`sl_fs_read_async` queues a read, which runs on the file system's I/O threads. Its completion is delivered at the next
tick boundary, on the game thread, never before the call returns, and completions arrive in the order the reads were
submitted, whatever order the host finished them in. A read with a callback is released when the callback returns;
one without is polled with `sl_fs_read_poll` and released with `sl_fs_read_release`. The buffer stays the port's and
must stay valid until delivery, and `sl_fs_close` is `SL_ERROR_BUSY` while a read of the file runs.

```c
static void on_read(void* user, const sl_read_result* result) {
    /* result->result, result->bytes_read */
}

sl_read_desc read = {SL_SIZE(sl_read_desc)};
read.file = file;
read.offset = 0;
read.buffer = buffer;
read.size = size;
read.callback = on_read;
sl_read_request request;
sl_result result = sl_fs_read_async(&read, &request);
```

`SL_READ_COMPLETE_INTERRUPT` asks for delivery in interrupt context as soon as the data is in. The library installs
no interrupt delivery for the file system, so such a read is delivered at the next tick boundary too. In deterministic
mode a tick boundary waits for every read submitted before it, so a read always completes at the first boundary after
it, and its times are virtual ([Ticks, frames and interpolation](time-and-frames.md#deterministic-and-paced-runs)).

## The save store

The save store keeps a game's saves as files of sonarlib's own container, one file per save. A save holds named
sections, each with its own version, and metadata. A store is opened on a writable mount, `user:saves` by default, or
in memory.

### Opening a store

`sl_save_store_open` opens a store; a NULL desc opens `user:saves` with two backups per save. A store on the disk
needs the file system and creates its directory.

```c
static const sl_save_schema schemas[] = {{"game", 1}, {"port", 2}};
static const sl_save_migration migrations[] = {{"port", 1, migrate_port_v1, NULL}};

sl_save_store_desc desc = {SL_SIZE(sl_save_store_desc)};
desc.schemas = schemas;
desc.schema_count = 2;
desc.migrations = migrations;
desc.migration_count = 1;
sl_save_store store;
sl_result result = sl_save_store_open(&desc, &store);
```

| Field | Default (0 or NULL) | What it sets |
|---|---|---|
| `path` | `user:saves` | the store's directory, on a mount of a host directory |
| `flags` | none | `SL_SAVE_STORE_MEMORY` keeps the store in memory; `SL_SAVE_STORE_NO_BACKUPS` keeps none |
| `backups` | 2 | backups per save, up to `SL_SAVE_MAX_BACKUPS` (16) |
| `schemas`, `migrations` | none | each section's current version, and the steps that upgrade older ones |

Every call takes any thread, and calls on one store are serialized.

### Writing and loading

A save's name is 1 to 64 characters of `a-z`, `0-9`, `_` and `-`. Its sections are ids of up to 63 characters, which
may also hold `.`: `game` for the game's data and `port` for the port's additions, by convention. Ids that start with
`sonar.` are the library's.

```c
const sl_save_section sections[] = {
    {"game", 1, game_bytes, game_size},
    {"port", 2, &port_data, sizeof port_data},
};
sl_save_metadata meta = {SL_SIZE(sl_save_metadata)};
meta.port_id = "example-port";
meta.build = "1.2.0";
meta.play_time_ms = play_time_ms;
meta.saved_at_unix_ms = now_ms;

sl_save_write_desc write = {SL_SIZE(sl_save_write_desc)};
write.name = "slot-1";
write.metadata = &meta;
write.sections = sections;
write.section_count = 2;
result = sl_save_write(store, &write);
```

A write goes to `name.slsave.tmp`, is flushed to the disk and renamed over `name.slsave`. The copy it replaces
becomes the backup `name.slsave.1`, and older backups move up to the store's count. A crash leaves the old save or the
new one.

A save the game makes in several writes keeps its backups for the saves before it: its first write rotates them as
above, and each later step sets `SL_SAVE_WRITE_KEEP_BACKUPS` in the desc's `flags`, so it replaces `name.slsave` alone
and the step it replaces becomes no backup. A copy from a newer build is kept as a backup even then.

```c
sl_save save;
sl_save_info info = {SL_SIZE(sl_save_info)};
result = sl_save_load(store, "slot-1", &save, &info);
if (result == SL_OK) {
    sl_save_section game;
    if (sl_save_find_section(save, "game", &game) == SL_OK)
        memcpy(game_bytes, game.data, game.size);
    sl_save_release(save);
}
```

A load takes the newest copy whose checksums hold and migrates its sections. `sl_save_info` says which copy loaded (0
for the save, n for its n-th backup), how many damaged copies it skipped, how many sections it migrated, and the
save's sequence, which counts its writes.

| Result | Meaning |
|---|---|
| `SL_ERROR_NOT_FOUND` | no copy of the save |
| `SL_ERROR_IO` | every copy is damaged |
| `SL_ERROR_VERSION_MISMATCH` | the save is from a newer build, or a section has no way to its schema's version |

A copy from a newer build ends the search, so an older backup is not loaded in its place, and a write keeps that copy
as a backup. `sl_save_list` gives the saves' names in byte order, and `sl_save_remove` removes a save with its
backups. A loaded save's sections come from `sl_save_section_count` and `sl_save_section_at` in stored order, or by id
from `sl_save_find_section`; their data is 16-byte aligned and lives until `sl_save_release`.

### Versions and migrations

A section's version is the port's. `sl_save_write` stores it as given. On load, a section that has a schema in the
store's desc is checked against it:

- At the schema's version, it loads as it is.
- Older, it runs one migration per version step, each from `from_version` to the next, until it reaches the schema's
  version. A missing step is `SL_ERROR_VERSION_MISMATCH`.
- Newer is `SL_ERROR_VERSION_MISMATCH`.

A section without a schema loads as stored. A migration reads the old bytes and writes the new ones through
`sl_save_buffer_resize`; it runs on the thread calling `sl_save_load` and must not open or close a store.

```c
static sl_result migrate_port_v1(void* user, const void* data, size_t size, sl_save_buffer* out) {
    uint8_t* bytes = sl_save_buffer_resize(out, size + 4);
    if (bytes == NULL)
        return SL_ERROR_OUT_OF_MEMORY;
    memcpy(bytes, data, size);
    memset(bytes + size, 0, 4); /* version 2 adds a field */
    return SL_OK;
}
```

### Metadata

The metadata holds the port's id and build, the play time, the time of the save and an optional RGBA8 image, as
`sl_save_metadata`. `sl_save_get_metadata` reads it from a loaded save. The overlay's Saves page shows it
([the saves page](settings-and-overlay.md#the-saves-page)).

### Export, import and memory stores

`sl_save_export` gives the container bytes of a save's newest good copy, and `sl_save_import` checks such bytes and
writes them as a save, atomically and with a backup. They copy saves between stores and files: the overlay's Saves
page exports and imports `.slsave` files this way. An imported save keeps its own sequence, and its sections are not
checked against the schemas until it loads.

A store opened with `SL_SAVE_STORE_MEMORY` keeps the same files in memory and behaves the same way, with no file
system. Replays use one: a recording holds every save of the store its run started with, and
`sl_input_replay_import_saves` seeds an empty memory store from them, so a replay never reads or changes the player's
saves ([Recording and replay](windows-and-input.md#recording-and-replay)).

## Porting the game's save code

A port keeps its saves in the save store either way, never in a card image. It chooses how the game's code reaches
the store:

| | Keep the game's card code | Replace the save seam |
|---|---|---|
| Game code | unchanged: its CARD calls, checksums and prompts | the save and load functions are replaced in a seam file |
| What the port writes | views of the game's files, when the build's layout differs from the console's | the seam, calling `sl_save_write` and `sl_save_load` |
| What the store holds | one save per card file, in the GCI layout | the port's sections, such as `game` and `port` |
| Moving saves to Dolphin or a console | `sl-card` exports and imports card files | the port's own export, built on `sonar/fmt/card/card.h` |

### Keeping the game's card code

A port that links the Dolphin SDK kit keeps the game's calls to the SDK's card library as they are. The kit's CARD
functions are a thin glue onto the card kit, which keeps the card library's behavior, results and interrupt-context
callbacks, and keeps each card file in the save store. It does not emulate the card's hardware or keep a card image.

- `CARDInit` starts the card kit with the game and maker codes of the disc's disk ID, on the store at `user:saves`.
  When that store cannot be opened, the cards are kept in memory only and are lost at exit, with a warning in the log.
- A port that keeps the cards in a store of its own gives it as `sl_dolphin_sdk_desc.card_store`: a memory store for
  a test, or the one a replay seeded with its recording's saves (`sl_input_replay_import_saves`), so a replay never
  reads or writes the player's. The store stays the port's to close.
- A port that needs its own views starts the card kit with `sl_memcard_init` itself before the game's `CARDInit`,
  which then uses it as it is.
- Every change reaches the store before the call returns, written atomically, so a crash leaves each file as it was
  before or after the change.
- The store's backups of a card file are the game's earlier saves, whole. The game's writes to one file that come less
  than 5 seconds apart, up to a minute after the first, are one save: the first keeps the copy it replaces as a backup
  and the rest replace the newest copy alone. A change to a file's status, permissions or name keeps the backups too.

A card is a name in the store. Its header is the save `name`, and each of its files the save `name-fNNN`, where `NNN`
is the file's directory slot in three digits ([the card's saves](file-formats.md#the-card-kits-saves)). No card is in
a slot until the port puts one there. `sl_memcard_settings_bind`, on the main thread before the card kit starts,
makes the two slots settings, `kit.card.slot_a` and `kit.card.slot_b`, whose values are card names and whose defaults
the port gives:

```c
sl_memcard_settings_bind("card-a", NULL); /* slot A holds card-a, slot B is empty */
```

The player changes them in the settings file or the overlay. A change while the game runs takes effect at the tick
boundary, as a hand at the console swaps the cards: the game sees the old card ejected and the new one inserted. A
card the store does not hold yet is made at 16 Mbit. `sl_memcard_insert` and `sl_memcard_eject` do the same from the
port's code.

A 64-bit build lays the game's save structures out differently from the console, but card files have to stay in the
console's bytes to move to Dolphin or a console. A view, `sl_memcard_view` in `sl_memcard_desc`, covers the game's
files whose names start with a prefix: the card kit keeps their console bytes, and the game reads and writes a copy in
the host's layout. The view's two functions convert a whole file each way, and are written with `sl-schema`'s
converters ([schema files](file-formats.md#schema-files)). A checksum the game keeps over the file stays valid in both
layouts, since the view carries it. A port without views reads and writes the bytes as they are.

### Replacing the save seam

A port whose game has a small save module replaces it in a seam file. The seam converts the game's save structure to
the console's bytes with `sl-schema`'s converters, writes it as the `game` section with the port's additions in a
`port` section, and on load converts it back. The `game` section then has the console's layout, which does not
depend on the host or the pointer size. `sl-card` does not read such saves; a port that offers export to card files
builds them with the card format module (`sonar/fmt/card/card.h`), which encodes a directory entry and its blocks.

## Moving saves

`sl-card` reads and changes the cards in a port's save store: it lists cards and files, makes cards from Dolphin's
card images and GCI folders, adds GCI, GCS and SAV files, and exports a card as an image or its files as a GCI folder.
It finds the store as the port does, by `--app` and `--org` as the port names them, by the port's `--user-dir`, or by
`--saves` and the store's directory:

```sh
sl-card --app example-port --org example-org import card-a "MemoryCardA.USA.raw"
sl-card --app example-port --org example-org extract card-a "Card A"
```

Nothing is replaced without `--replace`. Quit the game first: a running port holds the cards its slots name, and
nothing locks a card across processes. `sl-card --help` lists the commands, and
[the host tools](building.md#the-host-tools) lists the tool.

`sonar/kit/card/store.h` is the API under `sl-card`, for a port's own tools or menus: it lists, creates, imports,
exports and removes cards and files in a store without the card kit running, from any thread but interrupt context.
`sonar/fmt/card/card.h` reads and writes card images and GCI, GCS and SAV files directly
([Kits and formats](kits-and-formats.md#formats)).
