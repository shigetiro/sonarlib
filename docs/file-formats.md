# File formats

This page describes the files sonarlib and its tools write and read: save containers, packages, the pipeline list
and its cache, input recordings, the two script formats, and the schema files that describe a game's structures. Read it to write a
program that reads or makes one of these files, such as a save manager or a tool that inspects a package.

The functions that read and write these files are in `sonar/save.h` (save containers), `sonar/fs.h` and
`sonar/import.h` (packages), `sonar/render/device.h` (the pipeline list and cache) and `sonar/input.h` (recordings). The
headers give each function's full contract.

## Conventions

| Format | Magic | Version | Where it lives |
|---|---|---|---|
| [Save container](#save-container) | `SLSAVE` | 1 | `NAME.slsave` in a save store's directory |
| [Package](#package-format) | `SLPACK` | 1 | where the port's importer writes it |
| [Pipeline list](#pipeline-list) | `SLPL` | 2 | `pipelines.slpc` in the user cache directory |
| [Pipeline cache](#pipeline-cache) | `SLPD` | 1 | beside the pipeline list: `pipelines.slpd` |
| [Input recording](#input-recordings) | `SLIR` | 2 | wherever the port's `write` callback puts it |
| [Replay script](#replay-scripts) | none | none | a text file for `sl-replay` |
| [Device script](#device-scripts) | none | none | text given to `sl_input_script_load` |
| [Schema](#schema-files) | none | none | a text file in the port's source tree |

- Integers in sonarlib's own binary formats are little-endian, whatever the host. Bytes in the console's layout, such
  as a card file or a header the card kit keeps, are big-endian, as the console stored them.
- Hashes are XXH3, 64-bit, of the xxHash family ([xxHash](https://github.com/Cyan4973/xxHash)), with seed 0 unless a
  section says otherwise. `sl_hash_xxh3` in `sonar/hash.h` computes it.
- Offsets in a layout table are from the start of the file, or of the structure the table describes.
- The text formats are ASCII lines. `#` starts a comment that runs to the end of the line, a CR before the line's end
  is ignored, and blank lines are skipped.

The save container and the package keep their first 12 bytes and their header hash in the same place in every
version. A reader checks the magic and the header hash, then the version: a newer version is
`SL_ERROR_VERSION_MISMATCH` and anything else wrong is damage, `SL_ERROR_IO`. So a program can always tell a file
from a newer build from a damaged one.

## Save container

A save container holds one save of a save store: the game's sections, each with its own version, and the save's
metadata. [The save store](files-and-saves.md#the-save-store) describes how a port writes and loads saves; this
section describes the bytes.

A store keeps a save named `NAME` as `NAME.slsave` in its directory. A write goes to `NAME.slsave.tmp`, which then
replaces `NAME.slsave`, and the copies before it are kept as `NAME.slsave.1` (the newest) to `NAME.slsave.N`, two by
default. Loading takes the newest copy that is good. An exported save is the same bytes.

### Header

The header is 64 bytes at offset 0.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[8]` | magic: `53 4C 53 41 56 45 1A 0A` (`SLSAVE`, then 0x1A and a newline) |
| 8 | `u16` | format version: 1 |
| 10 | `u16` | header size: 64 |
| 12 | `u32` | section count: 1 to 1026 (`SL_SAVE_MAX_SECTIONS` and the two reserved sections) |
| 16 | `u32` | table entry size: 96 |
| 20 | `u32` | flags: 0 |
| 24 | `u64` | file size: the file is exactly this long |
| 32 | `u64` | sequence: 1 for a save's first write, one more for each later write |
| 40 | `u64` | table hash: XXH3-64 of the section table |
| 48 | `u64` | reserved: 0 |
| 56 | `u64` | header hash: XXH3-64 of bytes 0 to 55 |

### Section table

The table starts at offset 64: one 96-byte entry per section, in file order.

| Offset | Type | Field |
|---|---|---|
| 0 | `char[64]` | id: 1 to 63 characters of `a-z`, `0-9`, `_`, `-` and `.`, padded with zero bytes; unique in the file |
| 64 | `u32` | section version |
| 68 | `u32` | flags: 0 |
| 72 | `u64` | offset of the section's data |
| 80 | `u64` | size of the section's data |
| 88 | `u64` | data hash: XXH3-64 of the section's data |

The data follows the table, in table order. Each section starts at the first multiple of 16 at or after the end of
the one before it, the first at or after the table's end. The gaps are zero bytes, and the file ends where the last
section's data ends.

### Reserved sections

Ids that start with `sonar.` belong to sonarlib and are never shown to the game. `sonar.meta` is always the first
section. The store writes `sonar.image` second, when the save has a picture, but a reader takes it anywhere. A
reader accepts and hides other `sonar.` sections.

`sonar.meta`, version 1, holds the save's metadata (`sl_save_metadata`):

| Offset | Type | Field |
|---|---|---|
| 0 | `u64` | play time in milliseconds |
| 8 | `s64` | saved-at time, Unix time in milliseconds |
| 16 | `u32` | image width |
| 20 | `u32` | image height |
| 24 | `u32` | mod count |
| 28 | `u32` | reserved: 0 |
| 32 | strings | the port id, the build, then one string per mod |

Each string is a `u32` byte length, the bytes, which hold no zero byte, and a zero byte. The strings end the section.

`sonar.image`, version 1, is the save's picture: width times height times 4 bytes of RGBA8, the top row first. It is
present exactly when the width and the height are both nonzero.

### Versions

A game section's version is the version of its schema when it was written. The store migrates an older section step
by step and refuses a newer one with `SL_ERROR_VERSION_MISMATCH`
([Versions and migrations](files-and-saves.md#versions-and-migrations)); a section with no schema loads as stored. A
`sonar.meta` or `sonar.image` of a version above 1 is `SL_ERROR_VERSION_MISMATCH` too.

### The card kit's saves

A port that keeps the game's card code keeps each memory card as saves of its store
([Keeping the game's card code](files-and-saves.md#keeping-the-games-card-code)). There is no card image: the card's
header is one save and each file on the card another.

| Save | Section | Contents |
|---|---|---|
| `CARD` | `card.header`, version 1 | 38 bytes, big-endian: the serial (`u8[32]` at 0), the device id (`u16` at 32), the size in megabits (`u16` at 34) and the encoding (`u16` at 36) |
| `CARD-fNNN` | `card.gci`, version 1 | the file in the GCI layout: its 64-byte directory entry, then its blocks of 8192 bytes |

`CARD` is the card's name, such as `card-a`: lowercase letters, digits, `_` and `-`, not ending in `-f` and three
digits. `NNN` is the file's directory slot, three digits from `000`. The GCI layout is the one Dolphin and other
tools use for one card file, so a `card.gci` section is a `.gci` file as it is; `sonar/fmt/card/card.h` reads and
writes it. The kit writes version 1 and does not check the version when it reads.

## Package format

A package holds the native data a port's importer converts from the player's disc, and the record of where each
entry came from. `sl_fs_mount` with `SL_MOUNT_PACKAGE` mounts it and reads it in place
([Packages](files-and-saves.md#packages)). The port names the file; the library assumes no extension.

### Header

The header is 128 bytes at offset 0.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[8]` | magic: `53 4C 50 41 43 4B 1A 0A` (`SLPACK`, then 0x1A and a newline) |
| 8 | `u16` | format version: 1 |
| 10 | `u16` | header size: 128 |
| 12 | `u32` | flags: 0 |
| 16 | `u8` | pointer size of the importer's build |
| 17 | `u8` | `long` size of the importer's build |
| 18 | `u8` | byte order of the importer's build: 1, little-endian |
| 19 | `u8` | 0 |
| 20 | `u32` | importer version |
| 24 | `u32` | entry count |
| 28 | `u32` | entry size: 48 |
| 32 | `u64` | file size: the file is exactly this long |
| 40 | `u64` | names offset |
| 48 | `u64` | names size |
| 56 | `u64` | provenance offset |
| 64 | `u64` | provenance size |
| 72 | `u64` | tables hash: XXH3-64 of the entry table, the names and the provenance |
| 80 | `char[32]` | importer id: 1 to 31 characters of `a-z`, `0-9`, `_`, `-` and `.`, padded with zero bytes |
| 112 | `u64` | reserved: 0 |
| 120 | `u64` | header hash: XXH3-64 of bytes 0 to 119 |

Bytes 16 to 18 record the ABI the importer was built for, because the importer lays out the converted structures as
that build's compiler does.

### Entries, names and provenance

The entry table starts at offset 128: one 48-byte entry per file, in byte-wise order of the paths.

| Offset | Type | Field |
|---|---|---|
| 0 | `u64` | name offset |
| 8 | `u32` | name length, without the zero byte |
| 12 | `u32` | flags: 0 |
| 16 | `u64` | data offset |
| 24 | `u64` | data size |
| 32 | `u64` | data hash: XXH3-64 of the entry's data |
| 40 | `u64` | reserved: 0 |

The names follow the table: each path ends in a zero byte, in table order. A path is normalized as the file system
normalizes a path inside a mount ([Paths](files-and-saves.md#paths)). No two paths are equal when ASCII case is
folded, and no path equals, folded, a directory of another.

The provenance follows the names: UTF-8 lines of fields separated by tabs, each line ending in a newline, with
decimal numbers.

| Line | Fields |
|---|---|
| `source` | the disc's ID, its disc number (0 for the first disc), its revision |
| `left` | one per path the importer left out, in byte order of the paths: the path, `pending`, `unused` or `deferred`, the reason |
| `entry` | one per entry in table order: its path, its recipe, the recipe's version |
| `input` | one per input of the entry before it: the disc path, the offset, the size, the SHA-1 of the bytes in hex |

A `left` line records a file of the disc that the package does not hold: `pending` for one the port does not convert
yet, `unused` for one the port has no use for, `deferred` for a pending one the game asks for ahead of its use
(`sl_import_leave`,
[Assets and the importer](porting.md#assets-and-the-importer)). Its path is normalized as an entry's is, and folded it equals no entry's
path, no directory of one and no other left path. Its reason is 1 to 255 bytes with no control character. The lines
are optional and do not change the format's version: a package without them reads as before, and a mount answers
`sl_fs_left_out` from them.

The data follows the provenance, in table order. Each entry's data starts at the first multiple of 32 at or after
the end of the one before it, the first after the provenance's end. The gaps are zero bytes, and the file ends where
the last entry's data ends, or where the provenance ends when there are no entries.

### Reading a package

A mount checks a package in this order:

1. The magic and the header hash. A mismatch is `SL_ERROR_IO`.
2. The format version. A newer one is `SL_ERROR_VERSION_MISMATCH`.
3. The other header fields. A bad one is `SL_ERROR_IO`.
4. The ABI. Another pointer size, `long` size or byte order than the running build's is `SL_ERROR_VERSION_MISMATCH`.
5. The importer. Another id or version than the mount asks for is `SL_ERROR_VERSION_MISMATCH`.
6. The file size, the tables hash, the names and the layout. A mismatch is `SL_ERROR_IO`.

Each entry's data is checked against its hash when it is first opened, and a damaged entry is `SL_ERROR_IO` from then
on. The `sl-package` tool lists a package's entries and its provenance, the paths left out with it, verifies every
hash and extracts the entries ([The host tools](building.md#the-host-tools)).

## Pipeline list

The pipeline list is the GPU sink's record of the pipelines a run made, so the sink makes them when it next starts,
before a frame needs them ([Rendering](rendering.md)). It holds pipeline keys only, never driver binaries, so it
stays valid across drivers and GPUs. It is a cache: a list that cannot be read is treated as empty, and the sink
rebuilds it as the game runs.

The list lives at `sl_render_desc.pipeline_cache`, a host path. NULL means `pipelines.slpc` in the user cache
directory ([User directories](files-and-saves.md#user-directories)), or no list when the file system is not started;
an empty string means no list. The sink replaces the file atomically when the list has changed: after 120 frames that
made no new pipeline, and at shutdown. It writes the pipelines the run drew first, then the ones it only made from the
list while the list stays under half the sink's table (`max_pipelines`); at start it makes at most that half, in the
list's order.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[4]` | magic: `SLPL` |
| 4 | `u32` | format version: 2 |
| 8 | `u32` | key version: the writer's, changed whenever its records change meaning |
| 12 | `u32` | table count: 1 to 4 |
| 16 | `u32` pairs | for each table: its record size, then its record count |
| after the pairs | records | each table's records in table order, one after another |
| end minus 8 | `u64` | XXH3-64, seed `0x534C504C`, of every byte before it |

The GPU sink writes two tables. Table 0 holds specializations, 364-byte records of 91 little-endian `u32` words, at most
32768. Table 1 holds pipeline keys, 64-byte records: 62 bytes of key, then a `u16` that is 0 for a general pipeline or
`n` for one specialized by table 0's `n`-th record; at most 65536. The key bytes mean something only to a sink of the
same key version.

A missing file is `SL_ERROR_NOT_FOUND`. A short file, a bad magic or hash, or a table with more records than the sink
takes is `SL_ERROR_IO`. Another format version, key version, table count or record size is
`SL_ERROR_VERSION_MISMATCH`. In every case the sink starts from an empty list.

## Pipeline cache

The pipeline cache holds the driver's compiled pipelines, so a pipeline the list makes again at the next start is not
compiled again ([Rendering](rendering.md)). Unlike the list, its data is the driver's own and valid only for the GPU
and driver that wrote it, so the file carries their identity. It is a cache too: a file that cannot be read, or that
another GPU or driver wrote, is left out, and the sink writes it anew as the game runs.

The file lives beside the pipeline list, named as the list is with its extension replaced by `.slpd`, or `.slpd` added
to a name without one: `pipelines.slpd` beside the default list. There is none without a list, nor where the device
keeps no pipeline cache: today only SDL_GPU's Vulkan backend in SDL built from source with sonarlib's patches
([Dependencies](building.md#dependencies)). Direct3D 12 and Metal keep none yet, nor does an installed SDL, and a file
left there is kept as it is. The sink replaces the file atomically when the device has made pipelines since it was
read or written and its data has changed: after 120 frames that made no new pipeline, at `sl_render_save_pipelines`
and at shutdown.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[4]` | magic: `SLPD` |
| 4 | `u32` | format version: 1 |
| 8 | `u32` | the data's format: 1 Vulkan; 2 Direct3D 12 and 3 Metal are reserved |
| 12 | `u32` | the GPU's vendor ID (a PCI vendor ID on Vulkan) |
| 16 | `u32` | the GPU's device ID |
| 20 | `u32` | the driver's version, in its vendor's encoding |
| 24 | `u8[16]` | the driver's identity for its cache data (`pipelineCacheUUID` on Vulkan) |
| 40 | `u64` | the data's size: 1 byte to 256 MiB |
| 48 | bytes | the data, as the driver gave it (on Vulkan, `vkGetPipelineCacheData`'s, with its own header) |
| end minus 8 | `u64` | XXH3-64, seed `0x534C5044`, of every byte before it |

A missing file is `SL_ERROR_NOT_FOUND`. A file larger than its fields allow, a bad magic or hash, a size that does not
match the file's, or no data is `SL_ERROR_IO`, checked before the version; another format version is
`SL_ERROR_VERSION_MISMATCH`. A whole file goes to the device, which gives its data to the driver only when the data's
own header names the same GPU and driver cache, and the file the same driver version; otherwise the cache starts
empty. In every case the run goes on, compiling the pipelines it lacks.

## Input recordings

An input recording holds what the game saw of its controllers, so a replay gives it exactly the same input, and a
start block that says how the run began ([Recording and replay](windows-and-input.md#recording-and-replay)). The
format is SLIR. `sl_input_record_start` writes version 2 through the port's `write` callback, which decides where the
bytes go; the library reads versions 1 and 2.

### Encodings

| Name | Encoding |
|---|---|
| `u8`, `u16`, `u64` | little-endian integers |
| varint | unsigned LEB128: 7 bits a byte, low bits first, the top bit set on every byte but the last; at most 10 bytes, and no value larger than its field holds |
| zigzag | a signed value as a varint: 0, -1, 1, -2 and so on as 0, 1, 2, 3 |
| string | a varint length, then that many bytes |

### Header

| Field | Encoding |
|---|---|
| magic | `SLIR`, 4 bytes |
| version | `u16`: 1 or 2 |
| port count | `u8`: 1 to 8; a replay needs the same count as the replaying input module |
| reserved | `u8`: 0 |
| port states | two per port: every port as the tick view held it, then every port as the retrace view held it |
| retrace edges | per port: varint pressed, then varint released; the retrace view's edges not yet published |
| lead | varint: the events the retrace view had applied beyond the tick view, which are the first `lead` events below and already part of the retrace states |

Each port state is:

| Field | Encoding |
|---|---|
| flags | `u8`: bit 0 set when connected; the other bits 0 |
| profile | `u8`: the controller profile (`sl_input_profile`) |
| axis count | `u8`: at most 16 |
| held buttons | varint: one bit per button |
| axes | zigzag: one per axis |

### Start block

Version 2 has a start block after the header: a varint chunk count, then each chunk as a 4-byte id, a varint length
and that many bytes. A reader skips a chunk it does not know. A known chunk given twice, or one whose bytes are not
exactly its fields, makes the recording invalid.

| Id | Fields |
|---|---|
| `PROG` | varint library version (`sl_get_version`); strings app name, port version and package version, each below 64 bytes; then the build id's bytes, at most 32 |
| `PKGS` | varint count, then for each mounted package: string mount name and string importer id, each below 32 bytes; varint importer version; `u64` tables hash |
| `CLOK` | the calendar the CPU model started at: zigzag year, then varint month, day, hour, minute, second, millisecond, microsecond, weekday and year day |
| `SETS` | varint count, then each setting as string key and string value, in the text form `sl_settings_set_text` reads: every tick setting's value at the start |
| `PORT` | the port's own bytes (`sl_input_record_desc.port_data`) |
| `SAVE` | varint count, then for each save of the store: string name, then varint length and the save's container bytes as `sl_save_export` gives them; no `SAVE` chunk means the run had no store |

### Records

Records follow until `END`, or until the bytes run out in a recording cut short. A byte below 0x40 is a marker or
`END`; a byte from 0x40 up starts an event.

| First byte | Then | Record |
|---|---|---|
| `0x00` | nothing | `END`: the last byte of a recording its run ended |
| `0x01` | varint delta | `TICK`: a tick was published once the tick view had applied the previous `TICK`'s count plus delta events (0 at first) |
| `0x02` | varint delta | `RETRACE`: the same for a retrace and the retrace view |
| `0x03` | varint count, then count pairs of string key and string value | `SETTINGS`, version 2 only: the tick settings that changed at a tick boundary, at most one a tick |
| `0x40` plus 8 when pressed, plus the port | `u8` button bit, below 64 | button event |
| `0x80` plus the port | `u8` axis below 16, then zigzag value | axis event |
| `0xC0` plus 8 when connected, plus the port | `u8` profile | connection event: the port goes to rest in that profile |

Events are numbered from 0 in record order. The port is below the port count, bits 4 and 5 of an event's first byte
are 0, and so is bit 3 of an axis event's. A marker's count never exceeds the events before it. A `SETTINGS` record
belongs to the tick of the last `TICK` before it, or to the tick the recording started in. Anything else makes the
recording invalid.

A recording is written as its run goes: the header, the start block and the lead's events at the start, then each
tick's and each retrace's records as it begins. A run that stops without ending its recording leaves one cut short,
whose bytes run out before `END`, after a whole record or within one. It is valid when the lead's events are among
its whole records, and it reads as a recording that ended after the last of them. `sl-replay show` prints a
`cut short` line for it.

### The GameCube profile

The GameCube profile is profile 1, with 6 axes.

| Button bit | Button | Axis | Axis | Range |
|---|---|---|---|---|
| 0, 1, 2, 3 | left, right, down, up | 0, 1 | control stick x, y | -128 to 127, right and up positive |
| 4, 5, 6 | Z, R, L | 2, 3 | C stick x, y | -128 to 127 |
| 8, 9, 10, 11 | A, B, X, Y | 4, 5 | L, R analog travel | 0 to 255 |
| 12 | Start | | | |

### Versions

Version 1 is version 2 without the start block and without `SETTINGS` records. `sl_input_replay_read_info`,
`sl_input_replay_import_saves` and `sl_input_replay_start` return `SL_ERROR_UNSUPPORTED` for another version, and
`SL_ERROR_INVALID_ARGUMENT` for bytes that break the rules above. `sl_input_replay_start` also returns
`SL_ERROR_UNSUPPORTED` when the port count differs from the input module's, and `SL_ERROR_VERSION_MISMATCH` when a
package in `PKGS` is not mounted under its name with the same importer id, version and tables hash.

## Replay scripts

A replay script describes a controller's input by retrace, for `sl-replay build`, which writes the input recording
that a player who did exactly that would have made. [Recordings](testing.md#recordings) shows a script in a test.
The recording is version 2 with an empty start block. `sl-replay` is a development tool and does not install with
the package. A script has no version field.

```sh
sl-replay build SCRIPT RECORDING
sl-replay show RECORDING
```

Each line is split into words at spaces and tabs. A line whose first word starts with a digit is a timed line; any
other line is a directive. Directives come before the first timed line, each at most once:

| Directive | Meaning |
|---|---|
| `ticks N` | the recording's length in ticks; required, above 0 |
| `retraces-per-tick N` | retraces in each tick; 1 by default |
| `ports N` | the port count, 1 to 8; 4 by default |
| `profile NAME` | the controller profile of every port; `gamecube`, the default |

Ticks times retraces a tick stays below 2 to the 32nd. Timed lines start with a retrace, counted from 0, and a port,
counted from 0 and below the port count:

| Timed line | Meaning |
|---|---|
| `RETRACE PORT connect` | plugs a controller in, at rest |
| `RETRACE PORT disconnect` | unplugs it |
| `RETRACE PORT press BUTTON... HOLD` | holds one or more buttons for `HOLD` retraces |
| `RETRACE PORT move AXIS=VALUE... HOLD` | holds one or more axes at a value for `HOLD` retraces, then returns them to 0 |

- Every port starts disconnected. A press or move needs a connected port, and a port cannot be plugged in or out while
  one of its holds runs.
- Retraces never decrease from one line to the next. The last retrace is ticks times retraces a tick, minus 1, and a
  hold, at least 1, ends at or before it.
- A button or axis cannot be held again while it is held.
- Buttons in the GameCube profile are `left`, `right`, `down`, `up`, `z`, `r`, `l`, `a`, `b`, `x`, `y` and `start`;
  axes are `stick-x`, `stick-y`, `substick-x` and `substick-y`, from -128 to 127, and `trigger-l` and `trigger-r`,
  from 0 to 255.

`sl-replay build` refuses a script with the number of the first line it cannot take and why. Both commands exit with
0 on success, 1 when a script or recording is refused or a file cannot be read or written, and 2 on wrong arguments.

## Device scripts

A device script drives input at the level of host devices, for tests: gamepads and keyboards plugged in and worked
through the port's bindings, settings changed and the window closed, each at a retrace of a deterministic run. The
format is stable. The function that loads it, `sl_input_script_load` in `sonar/dev/input_script.h`, is outside the
version promise ([Device scripts](testing.md#device-scripts)). A script has no version field.

Each line is one step, its words separated by spaces or tabs. A CR LF ends a line as an LF does.

| Step | Meaning |
|---|---|
| `RETRACE DEVICE add gamepad` | plugs in a gamepad |
| `RETRACE DEVICE add keyboard` | plugs in a keyboard |
| `RETRACE DEVICE remove` | unplugs the device |
| `RETRACE DEVICE press CONTROL` | presses a button or key |
| `RETRACE DEVICE release CONTROL` | releases it |
| `RETRACE DEVICE axis AXIS VALUE` | moves an axis to a value |
| `RETRACE set KEY=VALUE` | changes a setting, its value read as `sl_settings_set_text` reads text |
| `RETRACE close` | closes the window as a player's close does |

- A device is 0 to 15, the script's own number. A step on a device needs it added first, and an add needs it absent.
- A control is a gamepad button's or a key's name from `sonar/input.h` without its prefix, in lowercase with hyphens:
  `south`, `east`, `west`, `north`, `back`, `guide`, `start`, `left-stick`, `right-stick`, `left-shoulder`,
  `right-shoulder` and `dpad-up`, `dpad-down`, `dpad-left`, `dpad-right` for a gamepad; `a`, `return` or `space` for
  keys.
- An axis is `left-x`, `left-y`, `right-x` or `right-y`, from -32768 to 32767, or `left-trigger` or `right-trigger`,
  from 0 to 32767.
- Retraces never decrease from one line to the next, and none is past the last retrace the run's clock reaches.

## Schema files

A schema describes the console layout of a game's structures, so `sl-schema` can write C functions that convert them
between the console's bytes and the port's own structures. A port runs it in its build with `sonar_add_schema`, and
checks a schema against the port's types with `sonar_add_schema_check`
([The host tools](building.md#the-host-tools)). A schema whose pointers name their targets also gets what an importer
needs to lay a file's tree of structures out again at the host's sizes ([Pointer targets](#pointer-targets)). A
schema has no version field.

```sh
sl-schema SCHEMA -o SOURCE -H HEADER --prefix PREFIX [--include HEADER]...
sl-schema --describe SCHEMA [-o FILE]
```

`sl-schema` writes nothing when the schema has an error, and exits with 1 and the error's line.

### Lines

Words are separated by spaces, tabs or CRs. Numbers are decimal, or hexadecimal after `0x`. A member is a C member
path, identifiers joined by `.`, and may end in counts such as `[4]` or `[2][8]`, the outermost first.

A structure is a `struct` line, the lines of its fields, and `end`:

```text
struct NAME size SIZE type "CTYPE" [same] [order le] [align N]
    ...
end
```

`NAME` is the console name, unique and none of the words that begin a line (the builtin types, `bits`, `end`,
`struct`, `union`, `case`, `else`) or `string`. `SIZE` is the console size in bytes, and `CTYPE` the port's C type.
`same` asserts that the port's type has the console's layout, which the generated source checks at compile time.
`order le` marks a structure whose console bytes are little-endian: its fields and bits members are read and written
in that order, and a structure field in its own structure's order. `order be`, big-endian, is the default. `align N`
raises the structure's console alignment to `N`, a power of two, for data the console placed at a wider alignment
than its fields need, such as a display list at 32 bytes: a walk then takes the zeros before it, or before the first
of an array of it, as padding ([Pointer targets](#pointer-targets)). `N` need not divide `SIZE`: an array's later
elements follow at `SIZE` bytes. A structure's console alignment is otherwise the largest of its fields'. `same`,
`order` and `align` may come in any order. A structure must be declared before a field uses it; a pointer's target may
be declared anywhere.

| Line | Meaning |
|---|---|
| `TYPE MEMBER OFFSET [POLICY]` | a field: a builtin type or a structure declared above, at `OFFSET` in the console layout |
| `ptr MEMBER OFFSET [offset] -> TARGET [COUNT] ...` | a pointer that names what it points to ([Pointer targets](#pointer-targets)) |
| `bits TYPE OFFSET { MEMBER:WIDTH ... }` | an integer split into bit fields, from the most significant bit; `WIDTH` followed by `s` is signed, the bits left after the last member are padding, and the braces are words of their own |
| `union MEMBER OFFSET SIZE by PATH` | a union whose case is chosen by an integer field or bits member converted above it, followed by `case` lines, an optional `else` and `end` |

The builtin types are `u8`, `s8`, `u16`, `s16`, `u32`, `s32`, `u64`, `s64`, `f32`, `f64` and `ptr`, a 4-byte
console pointer. A field may name a policy:

| Policy | For | Meaning |
|---|---|---|
| `bytes` | `u8` or `s8` arrays | copied as bytes |
| `offset` | `ptr`, the default | the 32-bit value goes into a pointer or `uintptr_t` member as it is, such as an offset into a file that the port relocates |
| `null` | `ptr` | the port's member is NULL; writing the console bytes leaves 0, and updating them leaves them as they were |

A `case VALUE[,VALUE]...` line starts the fields of the values it names, with offsets from the union's start. Without
an `else`, a value no case names copies the union's bytes whole. A union cannot hold another union directly or have
counts, but a case may hold a structure that has its own union. Fields must not overlap, run past the structure's
size, or name a member twice.

```text
struct Choice size 0x10 type "test_choice"
    u8   kind       0x00
    union u 0x04 8 by kind
    case 1
        u16  point.x    0
        u16  point.y    2
    case 2,0x10
        u32  word       0
    end
    u16  tail       0x0C
end

struct Flags size 8 type "test_flags"
    bits u8 0x00 { mode:4s flag:4 }
    ptr  data       0x04 null
end
```

### Pointer targets

A `ptr` field may name its target after `->`, for an importer that lays a file's tree out again at the host's sizes
with `sl_schema_walk` ([Assets and the importer](porting.md#assets-and-the-importer)). The target's elements follow
in the file at the pointer's value, an offset from the start of the region the importer walks.

```text
struct Node size 0x14 type "my_node"
    u16  count   0x00
    ptr  next    0x04 -> Node
    ptr  items   0x08 -> Item [by count]
    ptr  names   0x0C -> ptr [2] -> string
    ptr  owner   0x10 null
end
```

| Target | Its elements |
|---|---|
| `NAME` | structures of the schema, declared before or after the line, the line's own included |
| a builtin type other than `ptr` | scalars, in the byte order of the structure holding the pointer |
| `string` | a NUL-terminated byte string, the NUL included, copied as it is; it takes no count |
| `ptr` | 4-byte pointers, in the holding structure's byte order, then a further `-> TARGET` for what each points to |

A line names at most 4 levels of target (`SL_SCHEMA_MAX_LEVELS`), the last one not `ptr`. A target without a count
has one element. A count is a bracketed word or words after its target:

| Count | Elements |
|---|---|
| `[N]` | N, at least 1 |
| `[by PATH]` | the value of an integer field or bits member converted on a line above, in the holding structure, through structure fields but not arrays; `PATH` is from the structure's start, so a member in a union's case is `UNION.MEMBER` |
| `[until PATH == VALUE]` | on a structure target: up to and including the first element whose integer field, bits member or ptr field at `PATH` holds `VALUE`; the member lies outside unions and arrays |
| `[until == VALUE]` | on a scalar or `ptr` target: up to and including the first element equal to `VALUE` |
| `[extent]` | as many whole elements as fit before the next object the walk finds, or the region's end; refused by `sl_schema_walk_gaps`, where bytes the root does not reach may lie before that object |
| `[call NAME]` | what the importer's count function `NAME` answers (`sl_schema_call` in `sonar/import_walk.h`) |

`VALUE` is a number, with a `-` only for a signed member, in its member's range. A pointer's `VALUE` is 0, and it
ends the count only when no relocation slot lists it, since a listed 0 points to the region's first byte. A `null`
ptr takes no target: the game sets it. A ptr without a target is converted as before; in a walk it must be a NULL, a
0 that no slot lists.

On a 64-bit host, a union whose cases hold a ptr needs an `else`, even an empty one: its host pointers make it wider
than its console bytes, so a value no case names cannot copy them whole.

### The generated functions

The header includes each `--include` header, then `sonar/endian.h`, and for each structure `NAME` declares:

```c
#define PREFIX_NAME_CONSOLE_SIZE SIZE /* PREFIX and NAME in uppercase */
void PREFIX_NAME_from_console(CTYPE* dst, const void* src);
int PREFIX_NAME_to_console(void* dst, const CTYPE* src);
int PREFIX_NAME_update_console(void* dst, const CTYPE* src);
```

- `from_console` zeroes `dst`, then fills each named member from the console bytes.
- `update_console` writes only the bytes of named members, and leaves the rest of `dst` as it was.
- `to_console` zeroes `dst`, then updates it.
- Both return 1, or 0 when a pointer's value does not fit in 32 bits.

When a ptr of the schema names a target, the header also includes `sonar/import_walk.h` and declares, for each
structure, its type description, and for each structure with a ptr field, its visitor:

```c
extern const sl_schema_type PREFIX_NAME_type;
int PREFIX_NAME_visit(const CTYPE* host, sl_schema_visit_fn fn, void* user);
```

- The type description gives `sl_schema_walk` the structure's name, console size and alignment, host size and
  alignment, `from_console` and visitor.
- The visitor calls `fn` for each ptr field of a converted structure, in the schema's order: each array element and
  each structure field's own in turn, and in a union only the case its member chose. Each call gets the field's
  console and host offsets, policy, byte order, target and the counts a constant or `by` gives (`sl_schema_ptr`). It
  returns 1, or 0 as soon as `fn` returns 0.
- `sonar/import_walk.h` is `sonar::import`'s, so the target that compiles them links it for the header; they call none
  of its functions. A schema without a target gets the same output as before targets existed.

`sl-schema --describe` prints the schema as the parser read it, one line per structure and per field, for the
`sonar_add_schema_check` test.
