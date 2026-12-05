# File formats

This page gives the layout of the files sonarlib writes, for a program that reads or makes one, such as a save
manager, and the grammar of the text formats a port writes: replay scripts, device scripts and schemas.

## Conventions

| Format | Magic | Version | Read and written by |
|---|---|---|---|
| [Save container](#save-container) | `SLSAVE` | 1 | `sonar/save.h` |
| [Package](#package-format) | `SLPACK` | 1 | `sonar/import.h` and `sonar/fs.h` |
| [Pipeline list](#pipeline-list) | `SLPL` | 2 | the GPU sink |
| [Pipeline cache](#pipeline-cache) | `SLPD` | 1 | the GPU sink |
| [Baked occlusion](#baked-occlusion) | `SLAO` | 2 | the GPU sink |
| [Input recording](#input-recordings) | `SLIR` | 2 | `sonar/input.h` |

Integers in these formats are little-endian on every host; bytes in the console's layout, such as a card file, are
big-endian. Hashes are 64-bit XXH3 with seed 0 unless a table says otherwise (`sl_hash_xxh3` in `sonar/hash.h`). The
text formats are ASCII lines, where `#` starts a comment, a CR before the line's end is ignored and blank lines are
skipped.

The save container and the package keep their first 12 bytes and their header hash in place in every version. A
reader checks the magic and the header hash, then the version, so a newer version (`SL_ERROR_VERSION_MISMATCH`) is
never mistaken for damage (`SL_ERROR_IO`).

## Save container

A save container holds one save of a save store: the game's sections, each with its own version, and the save's
metadata ([The save store](files-and-saves.md#the-save-store)). A write goes to `NAME.slsave.tmp`, which then replaces
`NAME.slsave`; the copies before it are kept as `NAME.slsave.1`, the newest, and up. An exported save is the same
bytes.

The header is 64 bytes:

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[8]` | magic: `53 4C 53 41 56 45 1A 0A` (`SLSAVE`, 0x1A, a newline) |
| 8 | `u16` | format version: 1 |
| 10 | `u16` | header size: 64 |
| 12 | `u32` | section count: 1 to 1026 (`SL_SAVE_MAX_SECTIONS` and the two reserved sections) |
| 16 | `u32` | table entry size: 96 |
| 20 | `u32` | flags: 0 |
| 24 | `u64` | file size |
| 32 | `u64` | sequence: 1 for a save's first write, one more for each later write |
| 40 | `u64` | table hash, of the section table |
| 48 | `u64` | reserved: 0 |
| 56 | `u64` | header hash, of bytes 0 to 55 |

The section table follows at offset 64, one 96-byte entry per section in file order:

| Offset | Type | Field |
|---|---|---|
| 0 | `char[64]` | id: 1 to 63 characters of `a-z`, `0-9`, `_`, `-` and `.`, zero-padded; unique in the file |
| 64 | `u32` | section version |
| 68 | `u32` | flags: 0 |
| 72 | `u64[3]` | data offset, size and hash |

The data follows the table in table order, each section at the next multiple of 16, the gaps zero bytes. The file
ends where the last section's data ends.

Ids that start with `sonar.` are sonarlib's and never shown to the game; a reader accepts and hides ones it does not
know. `sonar.meta`, version 1, is always the first section and holds `sl_save_metadata`:

| Offset | Type | Field |
|---|---|---|
| 0 | `u64` | play time in milliseconds |
| 8 | `s64` | saved-at time, Unix time in milliseconds |
| 16 | `u32[2]` | image width and height |
| 24 | `u32` | mod count |
| 28 | `u32` | reserved: 0 |
| 32 | strings | the port id, the build, then one string per mod; each a `u32` length, the bytes and a zero byte |

`sonar.image`, version 1, is the save's picture, present exactly when the width and height are nonzero: width times
height RGBA8 pixels, the top row first. The store writes it second, but a reader takes it anywhere.

A game section's version is its schema's version when it was written. The store migrates an older section step by
step and refuses a newer one, or a `sonar.` section above version 1, with `SL_ERROR_VERSION_MISMATCH`
([Versions and migrations](files-and-saves.md#versions-and-migrations)).

### The card kit's saves

A port that keeps the game's card code keeps each memory card as saves of its store, with no card image
([Keeping the game's card code](files-and-saves.md#keeping-the-games-card-code)):

| Save | Section | Contents |
|---|---|---|
| `CARD` | `card.header`, version 1 | 38 bytes, big-endian: serial (`u8[32]` at 0), device id (`u16` at 32), size in megabits (`u16` at 34), encoding (`u16` at 36) |
| `CARD-fNNN` | `card.gci`, version 1 | the file in the GCI layout: its 64-byte directory entry, then its 8192-byte blocks |

`CARD` is the card's name, such as `card-a`, of lowercase letters, digits, `_` and `-`, and `NNN` the file's directory
slot from `000`. A `card.gci` section is a `.gci` file as Dolphin writes one; `sonar/fmt/card/card.h` reads and writes
the layout.

## Package format

A package holds the data a port's importer converted from the player's disc, and where each entry came from.
`sl_fs_mount` with `SL_MOUNT_PACKAGE` reads it in place ([Packages](files-and-saves.md#packages)). The header is 128
bytes:

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[8]` | magic: `53 4C 50 41 43 4B 1A 0A` (`SLPACK`, 0x1A, a newline) |
| 8 | `u16` | format version: 1 |
| 10 | `u16` | header size: 128 |
| 12 | `u32` | flags: 0 |
| 16 | `u8[4]` | the importer build's pointer size, `long` size and byte order (1, little-endian), then 0 |
| 20 | `u32` | importer version |
| 24 | `u32` | entry count |
| 28 | `u32` | entry size: 48 |
| 32 | `u64` | file size |
| 40 | `u64[2]` | names offset and size |
| 56 | `u64[2]` | provenance offset and size |
| 72 | `u64` | tables hash, of the entry table, the names and the provenance |
| 80 | `char[32]` | importer id: 1 to 31 characters of `a-z`, `0-9`, `_`, `-` and `.`, zero-padded |
| 112 | `u64` | reserved: 0 |
| 120 | `u64` | header hash, of bytes 0 to 119 |

Bytes 16 to 18 record the ABI, because the importer lays out converted structures as its build's compiler does. The
entry table follows at offset 128, one 48-byte entry per file in byte-wise order of the paths:

| Offset | Type | Field |
|---|---|---|
| 0 | `u64` | name offset |
| 8 | `u32` | name length, without the zero byte |
| 12 | `u32` | flags: 0 |
| 16 | `u64[3]` | data offset, size and hash |
| 40 | `u64` | reserved: 0 |

The names follow, each path normalized as inside a mount ([Paths](files-and-saves.md#paths)) and ended by a zero
byte; no two are equal, or one a directory of another, with ASCII case folded. Then comes the provenance, UTF-8 lines
of tab-separated fields with decimal numbers:

| Line | Fields |
|---|---|
| `source` | the disc's ID, its disc number (0 for the first), its revision |
| `left` | one per path left out, in path order: the path, `pending`, `unused` or `deferred`, and a reason of 1 to 255 bytes |
| `entry` | one per entry in table order: its path, its recipe, the recipe's version |
| `input` | one per input of the entry before it: the disc path, the offset, the size, the SHA-1 of the bytes in hex |

`left` lines record the disc's files the package does not hold (`sl_import_leave`,
[Assets and the importer](porting.md#assets-and-the-importer)), and a mount answers `sl_fs_left_out` from them. The
data follows the provenance in table order, each entry at the next multiple of 32, the gaps zero bytes.

A mount checks the magic and header hash, the format version, the other header fields, the ABI against the running
build, the importer id and version against what the mount asks for, and then the file size, the tables hash and the
layout. A newer format version, another ABI and another importer are `SL_ERROR_VERSION_MISMATCH`, the rest
`SL_ERROR_IO`. Each entry's data is checked against its hash when first opened. `sl-package` lists, verifies and
extracts a package.

## Pipeline list

The pipeline list records the keys of the pipelines a run made, so the GPU sink makes them on the next start before
a frame needs them ([Rendering](rendering.md)). Keys stay valid across drivers and GPUs. The list lives at
`sl_render_desc.pipeline_cache`, by default `pipelines.slpc` in the user cache directory, and the sink replaces it
atomically when it has changed, after 120 frames that made no new pipeline and at shutdown.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[4]` | magic: `SLPL` |
| 4 | `u32` | format version: 2 |
| 8 | `u32` | key version: the writer's, changed whenever its records change meaning |
| 12 | `u32` | table count: 1 to 4 |
| 16 | `u32` pairs | for each table: its record size, then its record count |
| after the pairs | records | each table's records, in table order |
| end minus 8 | `u64` | hash, seed `0x534C504C`, of every byte before it |

The GPU sink writes two tables. Table 0 holds up to 32768 specializations, each 91 `u32` words (364 bytes). Table 1
holds up to 65536 pipeline keys of 64 bytes: 62 bytes of key, then a `u16` that is 0 for a general pipeline or `n`
for one specialized by table 0's `n`-th record. A list that is missing or damaged, or of another format version, key
version, table count or record size, reads as empty, and the sink rebuilds it as the game runs.

## Pipeline cache

The pipeline cache holds the driver's compiled pipelines, so the pipelines the list makes are not compiled again. It
is the list's file with the extension `.slpd`, and only SDL_GPU's Vulkan backend, in SDL built with sonarlib's
patches, keeps one ([Dependencies](building.md#dependencies)). Its data is valid only for the GPU and driver that
wrote it, so the file carries their identity. The sink replaces it as it does the list, and at
`sl_render_save_pipelines`.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[4]` | magic: `SLPD` |
| 4 | `u32` | format version: 1 |
| 8 | `u32` | the data's format: 1 Vulkan; 2 Direct3D 12 and 3 Metal are reserved |
| 12 | `u32[3]` | the GPU's vendor ID (PCI's on Vulkan) and device ID, and the driver's version in its vendor's encoding |
| 24 | `u8[16]` | the driver's identity for its cache data (`pipelineCacheUUID` on Vulkan) |
| 40 | `u64` | the data's size: 1 byte to 256 MiB |
| 48 | bytes | the data as the driver gave it (`vkGetPipelineCacheData`'s, with its own header) |
| end minus 8 | `u64` | hash, seed `0x534C5044`, of every byte before it |

A file that is missing, damaged or of another version is left out, and the driver takes the data only when it names
the same GPU, driver cache and driver version. Otherwise the cache starts empty and the run compiles what it lacks.

## Baked occlusion

The baked occlusion holds the openness of the still world's vertices ([Rendering](rendering.md#bloom-and-ambient-occlusion)),
so a scene seen before reads its values instead of baking them again. The values depend only on the triangles, so
they hold for any GPU, and deleting the packs costs only bakes. The packs live in `occlusion/` beside the pipeline
list, one `<sequence>.slao` written after each bake that baked anything; past 32 MiB in all the oldest go. A goldens
run (`sl_render_set_shader_wait`) neither reads nor writes them.

| Offset | Type | Field |
|---|---|---|
| 0 | `u8[4]` | magic: `SLAO` |
| 4 | `u32` | format version: 2 |
| 8 | `u32[3]` | entry count, neighbor count, value count |
| 20 | 24-byte entries | each a key (`u64`), its first neighbor and neighbor count, its first value and value count (`u32` each) |
| after the entries | `u64` neighbors | each an occluder's content: its triangles in the world, their sides, and a cut-out's alpha |
| after the neighbors | `u16` values | each a vertex's openness, 0 closed to 65535 open |
| end minus 8 | `u64` | hash, seed `0x534C414F`, of every byte before it |

An entry is one placement of a mesh as a bake saw it: the values of its vertices from the lowest to the highest its
draw names, baked against the occluders its neighbors name, those whose boxes came within the bake's reach. Its key
hashes the format version, the bake's settings and the placement's own triangles in the world with their sides, so it
stays whatever else is seen. Several entries can share a key, the latest first: a placement seen again reads the
latest whose neighbors include all of those it has now, and bakes again only when one is new. A damaged pack or one of
a later version is left out; one of an earlier version is removed.

## Input recordings

An input recording holds what the game saw of its controllers, so a replay gives it the same input, and a start
block that says how the run began ([Recording and replay](windows-and-input.md#recording-and-replay)).
`sl_input_record_start` writes version 2 through the port's `write` callback; the library reads versions 1 and 2.
Version 1 has no start block and no `SETTINGS` records.

A varint is unsigned LEB128, at most 10 bytes; a zigzag is a signed value as a varint (0, -1, 1, -2 as 0, 1, 2, 3);
a string is a varint length and that many bytes.

| Header field | Encoding |
|---|---|
| magic | `SLIR`, 4 bytes |
| version | `u16`: 1 or 2 |
| port count | `u8`: 1 to 8; a replay needs the same count as the replaying input module |
| reserved | `u8`: 0 |
| port states | two per port: every port as the tick view held it, then every port as the retrace view held it |
| retrace edges | per port: varint pressed, then varint released, the retrace view's edges not yet published |
| lead | varint: the events the retrace view had applied beyond the tick view, the first `lead` events below |

A port state is a `u8` of flags (bit 0 connected), a `u8` profile (`sl_input_profile`), a `u8` axis count of at most
16, a varint of held buttons, one bit each, and a zigzag per axis.

Version 2's start block follows: a varint chunk count, then each chunk as a 4-byte id, a varint length and its bytes.
A reader skips a chunk it does not know; a known chunk given twice, or not exactly its fields, is invalid.

| Id | Fields |
|---|---|
| `PROG` | varint library version (`sl_get_version`); strings app name, port version and package version, each below 64 bytes; the build id's bytes, at most 32 |
| `PKGS` | varint count, then per mounted package: string mount name and string importer id, each below 32 bytes; varint importer version; `u64` tables hash |
| `CLOK` | the calendar the CPU model started at: zigzag year, then varint month, day, hour, minute, second, millisecond, microsecond, weekday and year day |
| `SETS` | varint count, then string key and string value, as `sl_settings_set_text` reads them: every tick setting's value at the start |
| `PORT` | the port's own bytes (`sl_input_record_desc.port_data`) |
| `SAVE` | varint count, then per save of the store: string name, varint length and the container bytes `sl_save_export` gives; no chunk means no store |

Records follow until `END`. A byte below 0x40 starts a marker; one from 0x40 up, an event:

| First byte | Then | Record |
|---|---|---|
| `0x00` | nothing | `END`: the last byte of a recording its run ended |
| `0x01` | varint delta | `TICK`: a tick was published once the tick view had applied the previous `TICK`'s count plus delta events |
| `0x02` | varint delta | `RETRACE`: the same for a retrace and the retrace view |
| `0x03` | varint count, then count pairs of string key and value | `SETTINGS`: the tick settings that changed at a tick boundary, for the last `TICK`'s tick; at most one a tick |
| `0x40` plus 8 when pressed, plus the port | `u8` button bit, below 64 | button event |
| `0x80` plus the port | `u8` axis below 16, then zigzag value | axis event |
| `0xC0` plus 8 when connected, plus the port | `u8` profile | connection event: the port goes to rest in that profile |

Events are numbered from 0. Bits 4 and 5 of an event's first byte are 0, and so is bit 3 of an axis event's; a
marker's count never exceeds the events before it. A run that stops without ending its recording leaves it cut short,
with no `END`; it is valid when the lead's events are among its whole records, and reads as ending after the last
whole record.

The GameCube profile is profile 1, with 6 axes; its button bits and axes are `SL_INPUT_GC_BIT_*` and
`SL_INPUT_GC_AXIS_*` in `sonar/input.h`.

A replay of another version is `SL_ERROR_UNSUPPORTED`, and so is one with another port count than the input module;
bytes that break these rules are `SL_ERROR_INVALID_ARGUMENT`. `sl_input_replay_start` returns
`SL_ERROR_VERSION_MISMATCH` when a package in `PKGS` is not mounted under its name with the same importer id, version
and tables hash.

## Replay scripts

A replay script describes a controller's input by retrace, and `sl-replay build SCRIPT RECORDING` writes the version 2
recording a player who did exactly that would have made. `sl-replay show RECORDING` prints one.
[Recordings](testing.md#recordings) shows a script in a test.

Directives come before the first timed line, each at most once:

| Directive | Meaning |
|---|---|
| `ticks N` | the recording's length in ticks; required |
| `retraces-per-tick N` | retraces in each tick; 1 by default |
| `ports N` | the port count, 1 to 8; 4 by default |
| `profile NAME` | every port's controller profile; `gamecube`, the default |

A timed line starts with a retrace, from 0, and a port, from 0:

| Timed line | Meaning |
|---|---|
| `RETRACE PORT connect` | plugs a controller in, at rest |
| `RETRACE PORT disconnect` | unplugs it |
| `RETRACE PORT press BUTTON... HOLD` | holds one or more buttons for `HOLD` retraces |
| `RETRACE PORT move AXIS=VALUE... HOLD` | holds one or more axes at a value for `HOLD` retraces, then returns them to 0 |

Every port starts disconnected, and a press or move needs it connected. Retraces never decrease, every hold ends by
the last retrace, and a button or axis cannot be held again while held. The GameCube profile's buttons are `left`,
`right`, `down`, `up`, `z`, `r`, `l`, `a`, `b`, `x`, `y` and `start`; its axes are `stick-x`, `stick-y`,
`substick-x` and `substick-y`, from -128 to 127, and `trigger-l` and `trigger-r`, from 0 to 255. `sl-replay build`
refuses a script with the first line it cannot take and why.

## Device scripts

A device script drives input at the level of host devices: gamepads and keyboards plugged in and worked through the
port's bindings, settings changed and the window resized or closed, each at a retrace of a deterministic run. The
format is stable; `sl_input_script_load` in `sonar/dev/input_script.h`, which loads it, is outside the version promise
([Device scripts](testing.md#device-scripts)).

| Step | Meaning |
|---|---|
| `RETRACE DEVICE add gamepad` | plugs in a gamepad |
| `RETRACE DEVICE add keyboard` | plugs in a keyboard |
| `RETRACE DEVICE remove` | unplugs the device |
| `RETRACE DEVICE press CONTROL` | presses a button or key |
| `RETRACE DEVICE release CONTROL` | releases it |
| `RETRACE DEVICE axis AXIS VALUE` | moves an axis to a value |
| `RETRACE set KEY=VALUE` | changes a setting, its value read as `sl_settings_set_text` reads text |
| `RETRACE size WIDTH HEIGHT` | resizes the window bound to the video settings as a player's drag does, 1 to 16384 a side |
| `RETRACE close` | closes the window as a player's close does |
| `seats press` or `seats plug` | how the devices take ports (`sl_input_set_seating`); once, before every step |

A device is 0 to 15, and must be added before its other steps. A control is a gamepad button's or key's name from
`sonar/input.h` without its prefix, in lowercase with hyphens, such as `south`, `start`, `left-shoulder` and
`dpad-up`, or `a`, `return` and `space`. An axis is `left-x`, `left-y`, `right-x` or `right-y`, from -32768 to 32767,
or `left-trigger` or `right-trigger`, from 0 to 32767. Retraces never decrease, and none is past the last the run's
clock reaches. Without a `seats` line, the devices take ports as they are plugged in, whatever `sonar.input.seats` says;
with `seats press`, a gamepad's `start` or a keyboard's `return` takes a port, and before any device has one, any
button or key port 0's bindings read takes port 0.

## Schema files

A schema describes the console layout of a game's structures, and `sl-schema` writes C functions that convert them
between the console's bytes and the port's own structures. A port runs it in its build with `sonar_add_schema` and
checks a schema against its types with `sonar_add_schema_check` ([The host tools](building.md#the-host-tools)). When
its pointers name their targets, it also gives an importer what it needs to lay a file's tree of structures out again
at the host's sizes.

```sh
sl-schema SCHEMA -o SOURCE -H HEADER --prefix PREFIX [--include HEADER]...
sl-schema --describe SCHEMA [-o FILE]
```

### Lines

Words are separated by spaces, tabs or CRs, and numbers are decimal or hexadecimal after `0x`. A member is a C member
path, identifiers joined by `.`, and may end in counts such as `[2][8]`, the outermost first. A structure is a
`struct` line, its fields and `end`:

```text
struct NAME size SIZE type "CTYPE" [same] [order le] [align N]
    ...
end
```

`NAME` is the console name, `SIZE` the console size in bytes and `CTYPE` the port's C type. `same` asserts that the
port's type has the console's layout, checked at compile time. `order le` marks a structure whose console bytes are
little-endian; big-endian is the default. `align N` raises the console alignment, for data the console placed wider
than its fields need, such as a display list at 32 bytes. A structure is declared before a field uses it.

| Line | Meaning |
|---|---|
| `TYPE MEMBER OFFSET [POLICY]` | a field: a builtin type or a structure declared above, at `OFFSET` in the console layout |
| `ptr MEMBER OFFSET [offset] -> TARGET [COUNT] ...` | a pointer that names what it points to ([Pointer targets](#pointer-targets)) |
| `bits TYPE OFFSET { MEMBER:WIDTH ... }` | an integer split into bit fields from the most significant bit; a `WIDTH` followed by `s` is signed |
| `union MEMBER OFFSET SIZE by PATH` | a union whose case an integer field or bits member converted above it chooses, then `case` lines, an optional `else` and `end` |

The builtin types are `u8`, `s8`, `u16`, `s16`, `u32`, `s32`, `u64`, `s64`, `f32`, `f64` and `ptr`, a 4-byte console
pointer. A field's policy is `bytes` for `u8` or `s8` arrays copied as bytes; `offset`, the default for `ptr`, which
copies the 32-bit value into a pointer or `uintptr_t` member, such as a file offset the port relocates; or `null`, for a
`ptr` the port's member holds as NULL, written as 0 and left as it was on an update.

A `case VALUE[,VALUE]...` line starts the fields of the values it names, with offsets from the union's start; without
an `else`, a value no case names copies the union's bytes whole. Fields must not overlap, run past the structure or
name a member twice.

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
with `sl_schema_walk` ([Assets and the importer](porting.md#assets-and-the-importer)). The pointer's value is an offset
from the start of the region the importer walks.

```text
struct Node size 0x14 type "my_node"
    u16  count   0x00
    ptr  next    0x04 -> Node
    ptr  items   0x08 -> Item [by count]
    ptr  names   0x0C -> ptr [2] -> string
    ptr  owner   0x10 null
end
```

A target is a structure of the schema, declared anywhere; a builtin type other than `ptr`, in the holding structure's
byte order; `string`, a NUL-terminated byte string that takes no count; or `ptr`, followed by a further `-> TARGET`, to
at most 4 levels (`SL_SCHEMA_MAX_LEVELS`). A target without a count has one element. A count is one of:

| Count | Elements |
|---|---|
| `[N]` | N, at least 1 |
| `[by PATH]` | the value of an integer field or bits member converted above, from the holding structure's start, outside arrays |
| `[until PATH == VALUE]` | on a structure: up to and including the first element whose member at `PATH` holds `VALUE` |
| `[until == VALUE]` | on a scalar or `ptr`: up to and including the first element equal to `VALUE` |
| `[extent]` | as many whole elements as fit before the next object the walk finds, or the region's end |
| `[call NAME]` | what the importer's count function `NAME` answers (`sl_schema_call` in `sonar/import_walk.h`) |

A `null` ptr takes no target. On a 64-bit host, a union whose cases hold a ptr needs an `else`, even an empty one: its
host pointers make it wider than its console bytes, so it cannot be copied whole.

### The generated functions

The header includes each `--include` header, then `sonar/endian.h`, and for each structure `NAME` declares:

```c
#define PREFIX_NAME_CONSOLE_SIZE SIZE /* PREFIX and NAME in uppercase */
void PREFIX_NAME_from_console(CTYPE* dst, const void* src);
int PREFIX_NAME_to_console(void* dst, const CTYPE* src);
int PREFIX_NAME_update_console(void* dst, const CTYPE* src);
```

`from_console` zeroes `dst`, then fills each named member. `update_console` writes only the bytes of named members,
and `to_console` zeroes `dst` and then updates it; both return 0 when a pointer's value does not fit in 32 bits, 1
otherwise. When a ptr names a target, the header also includes `sonar/import_walk.h` and declares a type description,
`PREFIX_NAME_type`, for each structure, and a visitor, `PREFIX_NAME_visit`, for each structure with a ptr field, which
`sl_schema_walk` uses to follow the pointers.
