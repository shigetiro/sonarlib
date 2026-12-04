# Files and saves

A port reads its game's data through sonarlib's file system and keeps the player's saves in its save store. The API is
in `sonar/fs.h`, `sonar/save.h`, and the card kit's `sonar/kit/card/card.h` and `sonar/kit/card/store.h`; the headers
give each call's contract. `examples/saves` is a whole program that writes and reads a file, then writes a save and
loads it with a migration.

## Starting the file system

`sl_fs_init` starts the file system on the main thread after `sl_init`. It creates the player's user directories when
they are missing and mounts two of them: `user:`, the data directory, which holds `user:saves` and `user:logs`, and
`config:`, which holds the [settings file](settings-and-overlay.md#the-settings-file).

```c
sl_fs_desc fs = {SL_SIZE(sl_fs_desc)};
fs.org_name = "example-org"; /* NULL: no organization directory */
fs.app_name = "example-port"; /* NULL: "sonarlib" */
sl_result result = sl_fs_init(&fs);
```

`sl_fs_desc.user_root` puts every user directory under one host directory, for a portable install or a test.

### User directories

`sl_fs_user_dir` gives each user directory's host path, for a port that needs one outside the file system, such as
the cache directory, which nothing mounts. The Windows and macOS locations are not tested.

| Kind | Linux | Windows | macOS |
|---|---|---|---|
| `SL_USER_DIR_DATA` | `$XDG_DATA_HOME/org/app` | `%APPDATA%\org\app` | `~/Library/Application Support/org/app` |
| `SL_USER_DIR_SAVES` | `saves` in the data directory | the same | the same |
| `SL_USER_DIR_CONFIG` | `$XDG_CONFIG_HOME/org/app` | the data directory | the data directory |
| `SL_USER_DIR_CACHE` | `$XDG_CACHE_HOME/org/app` | `%LOCALAPPDATA%\org\app\cache` | `~/Library/Caches/org/app` |

## Paths

A virtual path is a mount name, a colon and a path in the mount: `game:stage/forest.pak`. Both `/` and `\` separate
components, and `..` never leaves the mount. Several mounts may share a name: reads search them newest first, so a
later mount layers over an earlier one, and writes go to the newest writable layer.

The console's disc finds names without regard to ASCII case. A mount made with `SL_MOUNT_CASE_INSENSITIVE` does the
same on a case-sensitive host, so the game's own spelling of a name finds the file.

## Mounting the game's data

The library mounts only `user:` and `config:`. The game's data is the port's to mount, usually as `game:`, which the
Dolphin SDK kit's DVD calls read unless told otherwise. It can be a package, a host directory such as an extracted
disc, or anything the port serves itself through a backend.

### Packages

A package is the native data a port's importer writes once from the player's disc: one file of converted entries,
read in place. The file system checks its header at mount and each entry's hash at the entry's first open.

```c
sl_mount_desc desc = {SL_SIZE(sl_mount_desc)};
desc.name = "game";
desc.host_path = package_path;
desc.flags = SL_MOUNT_PACKAGE | SL_MOUNT_CASE_INSENSITIVE;
desc.importer = "example-port"; /* the id the importer wrote */
desc.importer_version = 3;
sl_mount mount;
sl_result result = sl_fs_mount(&desc, &mount);
```

The result tells the port what to say to the player: `SL_ERROR_NOT_FOUND` means run the importer, `SL_ERROR_IO` means
the package is damaged, and `SL_ERROR_VERSION_MISMATCH` means another importer or version wrote it. A package is read
only. `sl_fs_left_out` says why the importer left a path out, so a missing file can be explained.
[File formats](file-formats.md#package-format) gives the layout, and `sl-package` lists, verifies and extracts one
([the host tools](building.md#the-host-tools)).

The importer is a host program of the port's, linked with `sonar::import` (`sonar/import.h`): `sl_import_begin`, one
`sl_import_add` per entry with the disc ranges it reads and its conversion, then `sl_import_finish`. Its cache is
keyed by the SHA-1 of the importer's executable, so a rebuilt importer converts everything again, and the same inputs
give the same package bytes.

### The disc for the SDK's DVD calls

The Dolphin SDK kit's `DVDInit` reads the mount `sl_dolphin_sdk_desc.disc` names
([Kits and formats](kits-and-formats.md#the-dolphin-sdk-kit)). A mount with `sys/boot.bin` and `files/`, the layout
`sl-disc` extracts, has `files/` as the disc's root; any other mount is the root itself. The disk ID in
`sys/boot.bin` gives the game and maker codes that card files are made with, so a package the kit reads must hold
it. Without one the ID is zeros, with a warning in the log.

### A port's own mounts

`sl_fs_mount_backend` mounts a `sl_mount_backend`, a set of calls the port serves files with: a disc image read
through `sonar/fmt/disc/disc.h`, an archive in the game's own format, or data in memory. `read`, `write` and `size`
run on any thread at once; every other call runs under the file system's lock and must not call the file system.
`SL_ERROR_NOT_FOUND` from `open`, `stat` or `list` passes the call to the next older mount of the name. A save store
cannot live on a backend's mount.

## Reading and writing files

`sl_fs_open` opens a file for reading, or with `SL_FS_OPEN_WRITE` creates or truncates it. Reads and writes are
positional, so one open file serves several threads:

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

`sl_fs_write_atomic` writes a whole file to a temporary file and renames it over the old one, so a crash leaves the
old file or the new one. Use it for settings and other small files.

### Asynchronous reads

`sl_fs_read_async` queues a read on the file system's I/O threads. Its completion arrives on the game thread at the
next tick boundary, never before the call returns, and completions arrive in the order the reads were submitted. The
buffer must stay valid until then, and `sl_fs_close` is `SL_ERROR_BUSY` while a read of the file runs.

```c
static void on_read(void* user, const sl_read_result* result) {
    /* result->result, result->bytes_read */
}

sl_read_desc read = {SL_SIZE(sl_read_desc)};
read.file = file;
read.buffer = buffer;
read.size = size;
read.callback = on_read;
sl_read_request request;
sl_result result = sl_fs_read_async(&read, &request);
```

A read without a callback is polled with `sl_fs_read_poll` and released with `sl_fs_read_release`. In deterministic
mode a tick boundary waits for every read submitted before it
([Ticks, frames and interpolation](time-and-frames.md#deterministic-and-paced-runs)).

## The save store

The save store keeps each save as one file of sonarlib's container: named sections, each with its own version, plus
metadata. `sl_save_store_open` with a NULL desc opens `user:saves` with two backups per save. The desc can name
another directory, keep the store in memory with `SL_SAVE_STORE_MEMORY`, and give each section's schema and
migrations. Every call takes any thread.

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

By convention the `game` section holds the game's data and `port` the port's additions; ids that start with `sonar.`
are the library's.

```c
const sl_save_section sections[] = {
    {"game", 1, game_bytes, game_size},
    {"port", 2, &port_data, sizeof port_data},
};
sl_save_metadata meta = {SL_SIZE(sl_save_metadata)};
meta.port_id = "example-port";
meta.build = "1.2.0";

sl_save_write_desc write = {SL_SIZE(sl_save_write_desc)};
write.name = "slot-1";
write.metadata = &meta;
write.sections = sections;
write.section_count = 2;
result = sl_save_write(store, &write);
```

A write is renamed into place, so a crash leaves the old save or the new one, and the copy it replaces becomes the
first backup. A game that saves in several writes sets `SL_SAVE_WRITE_KEEP_BACKUPS` on every write after the first,
or its own half-done steps push the earlier saves out of the backups.

```c
sl_save save;
sl_save_info info = {SL_SIZE(sl_save_info)};
if (sl_save_load(store, "slot-1", &save, &info) == SL_OK) {
    sl_save_section game;
    if (sl_save_find_section(save, "game", &game) == SL_OK)
        memcpy(game_bytes, game.data, game.size);
    sl_save_release(save);
}
```

A load takes the newest copy whose checksums hold, and `sl_save_info` says which copy that was. A copy from a newer
build ends the search with `SL_ERROR_VERSION_MISMATCH`, so an older backup never loads in its place.

`sl_save_export` and `sl_save_import` move a save's bytes between stores and files, as the overlay's
[saves page](settings-and-overlay.md#the-saves-page) does. A replay seeds a memory store from its recording, so it
never touches the player's saves ([Recording and replay](windows-and-input.md#recording-and-replay)).

### Versions and migrations

A section's version is the port's. On load, a section with a schema loads as it is at the schema's version; older,
it runs one migration per version step until it gets there; newer, or with a step missing, the load is
`SL_ERROR_VERSION_MISMATCH`. A section without a schema loads as stored. A migration runs on the thread calling
`sl_save_load` and must not open or close a store.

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

## Porting the game's save code

A port keeps its saves in the save store either way, never in a card image. It either keeps the game's card code,
which suits a game whose saving is spread through its code, or replaces a small save module in a seam file.

### Keeping the game's card code

With the Dolphin SDK kit linked, the game's CARD calls stay as they are. They are thin glue onto the card kit, which
keeps the card library's results and interrupt-context callbacks and stores each card file as a save. Nothing
emulates the card's hardware.

`CARDInit` starts the card kit on `user:saves`. If that store cannot be opened, the cards live in memory and are lost
at exit, with a warning in the log. A port can give its own store as `sl_dolphin_sdk_desc.card_store`, or call
`sl_memcard_init` before the game's `CARDInit` to start the card kit with views. Every change reaches the store before
the call returns. The game's writes to one file less than 5 seconds apart, up to a minute after the first, count as
one save, so the backups hold whole earlier saves rather than half-written steps.

A card is a name in the store ([the card's saves](file-formats.md#the-card-kits-saves)), and no card is in a slot
until the port puts one there. `sl_memcard_settings_bind`, on the main thread before the card kit starts, makes the
slots the settings `kit.card.slot_a` and `kit.card.slot_b` with the port's defaults:

```c
sl_memcard_settings_bind("card-a", NULL); /* slot A holds card-a, slot B is empty */
```

A change while the game runs takes effect at the tick boundary, and the game sees one card ejected and the other
inserted. A card the store does not hold yet is made at 16 Mbit.

A 64-bit build lays out the game's save structures differently from the console, but card files must keep the
console's bytes to move to Dolphin or a console. A view (`sl_memcard_view` in `sl_memcard_desc`) covers the files
whose names start with a prefix: the card kit stores the console's bytes, and the game reads and writes a copy in the
host's layout. Its two functions convert a whole file each way and are written with `sl-schema`'s converters
([schema files](file-formats.md#schema-files)).

### Replacing the save seam

The seam converts the game's save structure to the console's bytes with `sl-schema`'s converters, writes it as the
`game` section with the port's additions in `port`, and converts it back on load. The `game` section then does not
depend on the host or the pointer size. `sl-card` does not read such saves; a port that exports card files builds
them with `sonar/fmt/card/card.h`.

## Moving saves

`sl-card` reads and changes the cards in a port's save store. It imports Dolphin's card images and GCI folders and
GCI, GCS and SAV files, and exports a card as an image or a GCI folder. It finds the store as the port does, by
`--app` and `--org`, or by `--user-dir` or `--saves`:

```sh
sl-card --app example-port --org example-org import card-a "MemoryCardA.USA.raw"
sl-card --app example-port --org example-org extract card-a "Card A"
```

Quit the game first: a running port holds the cards its slots name, and nothing locks a card across processes.
Nothing is replaced without `--replace`. `sonar/kit/card/store.h` is the API under `sl-card`, for a port's own tools
or menus, and `sonar/fmt/card/card.h` reads and writes card images and card files directly
([Kits and formats](kits-and-formats.md#formats)).
