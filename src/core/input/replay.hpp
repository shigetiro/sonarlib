// SPDX-License-Identifier: GPL-3.0-or-later
// Input recordings: the partitioned profile event stream, written as the game side begins partitions and read
// back to reproduce the same snapshots.
//
// A recording holds what the game saw, not what devices did: profile events (after bindings, deadzones and
// quantization) and, for every tick and every retrace begun, how far into the event stream that partition
// reached. Replaying it publishes the same states and the same edges at the same partitions, whatever the
// deadlines and the devices then. Timestamps are not recorded: the partitions already say where each event
// went. Version 2 also holds how the run started and the settings that change the simulation (TICK settings,
// settings.h) with the tick boundary each change applied at.
//
// Format, version 2. Every multi-byte integer is little-endian. varint: unsigned LEB128, at most 10 bytes, no
// value above what its field holds. zigzag: a signed value as a varint, 0, -1, 1, -2... as 0, 1, 2, 3... string:
// a varint length, then that many bytes.
//
//   header
//     4 bytes   "SLIR"
//     u16       version, 1 or 2
//     u8        port count, 1 to 8: must equal the replaying module's
//     u8        reserved, 0
//     2 x port count port states, every port of the tick view, then every port of the retrace view:
//       u8      flags: bit 0 connected; the other bits 0
//       u8      profile (sl_input_profile)
//       u8      axis count, at most 16
//       varint  held buttons
//       zigzag  each axis value, axis count of them
//     port count x (varint pressed, varint released): retrace edges not yet published
//     varint    lead: events the retrace view had applied beyond the tick view. They are the first lead events
//               below, already part of the retrace states above.
//   start block, version 2 only
//     varint    chunk count, then each chunk:
//       4 bytes id, varint length, then length bytes. A reader skips a chunk it doesn't know; a known chunk
//       twice, or one whose bytes are not exactly its fields, is invalid.
//     PROG      varint library version (sl_get_version), string app name, string port version, string package
//               version (each below 64 bytes, sl_init_desc's), then the build id's bytes, at most 32
//     PKGS      varint count, then each mounted package: string mount name (below 32 bytes), string importer id
//               (below 32 bytes), varint importer version, u64 tables hash
//     CLOK      the calendar os started at: zigzag year, then varint month, day, hour, minute, second,
//               millisecond, microsecond, weekday and year day, as sl_os_calendar orders them
//     SETS      varint count, then each string key and string value, as sl_settings_set_text reads it: every
//               registered TICK setting's value in effect at the start
//     PORT      the port's own bytes (sl_input_record_desc.port_data)
//     SAVE      varint count, then each save of the store the recording started with (sl_input_record_desc.saves),
//               in sl_save_list's order: string name (1 to SL_SAVE_NAME_MAX_LEN bytes), then varint length and the
//               save's container bytes, as sl_save_export gives them. No SAVE chunk means no store.
//   records, until END or the bytes' end
//     0x00                       END: the last byte of a recording its run ended
//     0x01 varint delta          TICK: a tick was published once the tick view had applied (the previous TICK's
//                                count, 0 at first) + delta events. A tick's count is at least the previous one's.
//     0x02 varint delta          RETRACE: the same for a retrace and the retrace view.
//     0x03 varint count          SETTINGS, version 2 only: then count pairs of string key and string value. The
//                                TICK settings whose value in effect changed at a tick boundary, and those
//                                registered since the boundary before, with their values. Its tick is the last
//                                TICK's before it, or the tick the recording started in; at most one a tick.
//     0x40 | down << 3 | port    BUTTON: then u8 bit (below 64)
//       u8 bit
//     0x80 | port                AXIS: then u8 axis (below 16), zigzag value
//       u8 axis, zigzag value
//     0xC0 | connected << 3 | port   CONNECTION: then u8 profile. The port goes to rest in that profile.
//       u8 profile
//   Events are numbered from 0 in record order; port is below the port count; bits 4 and 5 of an event's first
//   byte are 0, and so is bit 3 of an AXIS. A marker's count never exceeds the events before it. Anything else
//   makes the recording invalid. Version 1 is version 2 without the start block and SETTINGS.
//
// Cut short. The writer hands its bytes over at the start, once the lead's events are in, and after each TICK,
// RETRACE and SETTINGS record, so what a program that stops without ending its recording has written (a crash, a
// kill, a hang) is the recording up to the partition the game was in. Such a recording has no END: its bytes run
// out after a whole record or, where a write was cut, within one. It is valid from its header to its last whole
// record when the lead's events are among them, and replays as one that ended there; bytes that are no record
// before the bytes' end make it invalid as in any recording.
//
// Replay. The tick view's cursor starts at event 0, the retrace view's at event lead, both views at the header's
// states. Each begin_tick reads the next TICK: the retrace view first catches up to its count if behind (as the
// live retrace view never falls behind the tick view), then the tick view applies events up to the count and
// publishes. Each begin_retrace reads the next RETRACE, the retrace view applies up to its count and publishes.
// A begin_tick with no TICK left ends the replay. At each tick boundary the player hands over that tick's
// SETTINGS (boundary_settings); the input module gives them, and SETS at the start, to the settings store's
// replay layer.
//
// Game side only. Never allocates after RecordWriter::init; reading never allocates.
#pragma once

#include "input/stream.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/input.h>
#include <sonar/os.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace sonar::input {

// The version the writer writes. The player reads every version from 1 to this one.
inline constexpr uint16_t record_version = 2;

enum RecordTag : uint8_t {
    tag_end = 0x00,
    tag_tick = 0x01,
    tag_retrace = 0x02,
    tag_settings = 0x03,
    tag_button = 0x40,
    tag_axis = 0x80,
    tag_connection = 0xC0,
};

// The start block's chunk ids, as their bytes.
inline constexpr char chunk_program[4] = {'P', 'R', 'O', 'G'};
inline constexpr char chunk_packages[4] = {'P', 'K', 'G', 'S'};
inline constexpr char chunk_calendar[4] = {'C', 'L', 'O', 'K'};
inline constexpr char chunk_settings[4] = {'S', 'E', 'T', 'S'};
inline constexpr char chunk_port[4] = {'P', 'O', 'R', 'T'};
inline constexpr char chunk_saves[4] = {'S', 'A', 'V', 'E'};

// The limits of PROG's and PKGS's strings, terminator included.
inline constexpr size_t record_name_size = 64;
inline constexpr size_t record_package_name_size = 32;
inline constexpr size_t record_max_build_id = 32;

// The format's encodings appended to a buffer, for a start block and a SETTINGS record's pairs. Allocates. A
// failed append sticks: ok() is false and nothing more is written.
class ByteWriter {
  public:
    explicit ByteWriter(ByteBuffer& out) : out_(&out) {}

    void u8(uint8_t v) { bytes({&v, 1}); }
    void u64(uint64_t v);
    void varint(uint64_t v);
    void zigzag(int64_t v);
    void string(std::string_view s);
    void bytes(std::span<const uint8_t> b);
    // A chunk: its id, its body's length and the body.
    void chunk(const char (&id)[4], const ByteBuffer& body);
    bool ok() const { return ok_; }

  private:
    ByteBuffer* out_;
    bool ok_ = true;
};

// A recording's start block, pointing into the recording's bytes. Version 1 has none: every has_ is false.
struct RecordStart {
    bool has_program = false;
    uint32_t library_version = 0;
    std::string_view app;
    std::string_view port_version;
    std::string_view package_version;
    std::span<const uint8_t> build_id;
    bool has_packages = false;
    uint64_t package_count = 0;
    std::span<const uint8_t> packages; // read_packages
    bool has_calendar = false;
    sl_os_calendar calendar = {};
    bool has_settings = false;
    uint64_t setting_count = 0;
    std::span<const uint8_t> settings; // read_pairs
    bool has_port = false;
    std::span<const uint8_t> port;
    bool has_saves = false;
    uint64_t save_count = 0;
    std::span<const uint8_t> saves; // read_saves
};

struct RecordedSave {
    std::string_view name;
    std::span<const uint8_t> container;
};

struct RecordedPackage {
    std::string_view name;
    std::string_view importer;
    uint32_t importer_version = 0;
    uint64_t tables_hash = 0;
};

// A recording's header and start block.
struct RecordHead {
    uint32_t version = 0;
    uint32_t port_count = 0;
    View tick;
    View retrace;
    uint64_t lead = 0;
    RecordStart start;
    size_t records = 0; // the offset of the first record
};

// Reads and checks a recording's header and start block, not its records. SL_ERROR_INVALID_ARGUMENT for bytes
// that are not a recording's, SL_ERROR_UNSUPPORTED for a version this reader doesn't know. Any thread.
sl_result read_head(const void* data, size_t size, RecordHead& out);

// Calls fn with each of the `count` pairs in `bytes`: a SETS chunk's or a SETTINGS record's, which read_head or
// the player checked.
using PairFn = void (*)(void* user, std::string_view key, std::string_view value);
void read_pairs(std::span<const uint8_t> bytes, uint64_t count, PairFn fn, void* user);
// Calls fn with each of a PKGS chunk's packages, which read_head checked, until it returns false. False when it
// did.
using PackageFn = bool (*)(void* user, const RecordedPackage& package);
bool read_packages(std::span<const uint8_t> bytes, uint64_t count, PackageFn fn, void* user);
// Calls fn with each of a SAVE chunk's saves, which read_head checked, until it returns false. False when it did.
using SaveFn = bool (*)(void* user, const RecordedSave& save);
bool read_saves(std::span<const uint8_t> bytes, uint64_t count, SaveFn fn, void* user);

// One record, as next_record reads it.
struct Record {
    enum Type : uint8_t { rec_end, rec_tick, rec_retrace, rec_settings, rec_event } type = rec_end;
    uint64_t delta = 0;             // a marker's delta, a SETTINGS record's count
    std::span<const uint8_t> pairs; // a SETTINGS record's, for read_pairs
    Event event;
};

// Reads the record at `pos` of a recording read_head read, moving pos past it. False for bytes that are no record
// of the head's version and port count, and at the end of a recording cut short. It checks each record alone, not
// what holds across them: check_records does both. Any thread.
bool next_record(std::span<const uint8_t> bytes, size_t& pos, const RecordHead& head, Record& out);

// A recording's records, as check_records counts them.
struct RecordCounts {
    uint64_t ticks = 0;
    uint64_t retraces = 0;
    uint64_t events = 0;
    size_t end = 0;        // the offset past the last whole record, END included
    bool complete = false; // it ends with END; false for one cut short
};

// Checks every record of a recording read_head read and what holds across them (the format, above), and counts
// them. SL_ERROR_INVALID_ARGUMENT for bytes that are no record, a marker past the events before it, two SETTINGS in
// one tick, bytes after END, or a lead past the events. A recording whose bytes run out before END is one cut
// short, and is checked to its last whole record. Any thread.
sl_result check_records(std::span<const uint8_t> bytes, const RecordHead& head, RecordCounts& out);

class RecordWriter {
  public:
    static constexpr size_t buffer_size = 4096;

    RecordWriter() = default;
    ~RecordWriter();
    RecordWriter(const RecordWriter&) = delete;
    RecordWriter& operator=(const RecordWriter&) = delete;

    // Allocates the buffer. False when out of memory.
    [[nodiscard]] bool init();

    // Starts a recording with its header and start block: `start_block` is the block's bytes from its chunk
    // count on (ByteWriter), and empty means no chunks. The lead events follow through event(), then flush().
    void start(const sl_input_record_desc& desc, uint32_t port_count, const View& tick, const View& retrace,
               uint64_t lead, std::span<const uint8_t> start_block = {});
    void event(const Event& e);
    // A partition's marker, with its view's event count since the start. Flushes.
    void marker(RecordTag tag, uint64_t count);
    // A SETTINGS record of `count` pairs, `pairs` holding their bytes (ByteWriter::string, key then value).
    // Flushes.
    void settings(uint64_t count, std::span<const uint8_t> pairs);
    // Hands the bytes not yet written to the desc's write: after the lead's events, a marker or a SETTINGS
    // record, what has been written is a recording cut short there (the format, above).
    void flush();
    // Writes END and flushes. False when any write failed.
    bool finish();
    // Fails the recording, as a failed write does, for bytes its caller could not make.
    void fail() { failed_ = true; }

    bool active() const { return active_; }

  private:
    void put(uint8_t byte);
    void put_bytes(std::span<const uint8_t> bytes);
    void put_varint(uint64_t v);
    void put_zigzag(int32_t v);
    void put_port(const PortState& s);

    uint8_t* buffer_ = nullptr;
    size_t used_ = 0;
    sl_input_record_desc desc_ = {};
    uint64_t tick_count_ = 0;
    uint64_t retrace_count_ = 0;
    bool active_ = false;
    bool failed_ = false;
};

class Player {
  public:
    // Checks the whole recording (check_records) and starts at its header. SL_ERROR_INVALID_ARGUMENT for data that
    // is not a valid recording, SL_ERROR_UNSUPPORTED for another version or port count. One cut short plays to its
    // last whole record.
    sl_result start(const void* data, size_t size, uint32_t port_count);
    void stop() { active_ = false; }
    bool active() const { return active_; }
    // The recording's start block, valid while its bytes are.
    const RecordStart& start_block() const { return start_; }
    // What the last started recording holds: its ticks, and whether it ends with END.
    const RecordCounts& counts() const { return counts_; }

    // Publishes the next recorded tick. False, ending the replay, when none is left.
    bool tick();
    // Publishes the next recorded retrace; without one left, publishes the retrace view unchanged.
    void retrace();
    // At a tick boundary: calls fn with each pair of the SETTINGS record of the tick last published, once. The
    // first call also hands over a record before the first TICK, which the recording's start tick wrote. False
    // when there was none.
    bool boundary_settings(PairFn fn, void* user);

    View tick_view;
    View retrace_view;

  private:
    struct EventCursor {
        size_t pos = 0;
        uint64_t events = 0;
    };
    struct MarkerCursor {
        size_t pos = 0;
        uint64_t count = 0;
    };

    void advance(EventCursor& cursor, uint64_t count, View& view);
    bool next_marker(MarkerCursor& cursor, RecordTag tag);
    // The SETTINGS record between `pos` and the next TICK, if any.
    bool settings_from(size_t pos, PairFn fn, void* user) const;

    const uint8_t* data_ = nullptr;
    size_t size_ = 0; // to the last whole record
    uint32_t port_count_ = 0;
    EventCursor tick_events_;
    EventCursor retrace_events_;
    MarkerCursor tick_markers_;
    MarkerCursor retrace_markers_;
    uint32_t version_ = 0;
    size_t records_ = 0;       // the offset of the first record
    size_t settings_seen_ = 0; // tick_markers_.pos when boundary_settings last handed over a tick's record
    bool lead_settings_done_ = false;
    RecordStart start_;
    RecordCounts counts_;
    bool active_ = false;
};

} // namespace sonar::input
