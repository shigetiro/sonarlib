// Input recordings: the partitioned profile event stream, written as the game side begins partitions and read
// back to reproduce the same snapshots (platform.md, Input; validation.md, replays).
//
// A recording holds what the game saw, not what devices did: profile events (after bindings, deadzones and
// quantization) and, for every tick and every retrace begun, how far into the event stream that partition
// reached. Replaying it publishes the same states and the same edges at the same partitions, whatever the
// deadlines and the devices then. Timestamps are not recorded: the partitions already say where each event
// went. Settings are not recorded either; they act through the events.
//
// Format, version 1. Every multi-byte integer is little-endian. varint: unsigned LEB128, at most 10 bytes, no
// value above what its field holds. zigzag: a signed value as a varint, 0, -1, 1, -2... as 0, 1, 2, 3...
//
//   header
//     4 bytes   "SLIR"
//     u16       version, 1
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
//   records, until END
//     0x00                       END: the last byte of the recording
//     0x01 varint delta          TICK: a tick was published once the tick view had applied (the previous TICK's
//                                count, 0 at first) + delta events. A tick's count is at least the previous one's.
//     0x02 varint delta          RETRACE: the same for a retrace and the retrace view.
//     0x40 | down << 3 | port    BUTTON: then u8 bit (below 64)
//       u8 bit
//     0x80 | port                AXIS: then u8 axis (below 16), zigzag value
//       u8 axis, zigzag value
//     0xC0 | connected << 3 | port   CONNECTION: then u8 profile. The port goes to rest in that profile.
//       u8 profile
//   Events are numbered from 0 in record order; port is below the port count; bits 4 and 5 of an event's first
//   byte are 0, and so is bit 3 of an AXIS. A marker's count never exceeds the events before it. Anything else
//   makes the recording invalid.
//
// Replay. The tick view's cursor starts at event 0, the retrace view's at event lead, both views at the header's
// states. Each begin_tick reads the next TICK: the retrace view first catches up to its count if behind (as the
// live retrace view never falls behind the tick view), then the tick view applies events up to the count and
// publishes. Each begin_retrace reads the next RETRACE, the retrace view applies up to its count and publishes.
// A begin_tick with no TICK left ends the replay.
//
// Game side only. Never allocates after Writer::init; reading never allocates.
#pragma once

#include "input/stream.hpp"

#include <sonar/input.h>

#include <cstddef>
#include <cstdint>

namespace sonar::input {

inline constexpr uint16_t record_version = 1;

enum RecordTag : uint8_t {
    tag_end = 0x00,
    tag_tick = 0x01,
    tag_retrace = 0x02,
    tag_button = 0x40,
    tag_axis = 0x80,
    tag_connection = 0xC0,
};

class RecordWriter {
  public:
    static constexpr size_t buffer_size = 4096;

    RecordWriter() = default;
    ~RecordWriter();
    RecordWriter(const RecordWriter&) = delete;
    RecordWriter& operator=(const RecordWriter&) = delete;

    // Allocates the buffer. False when out of memory.
    [[nodiscard]] bool init();

    // Starts a recording with its header. The lead events follow through event().
    void start(const sl_input_record_desc& desc, uint32_t port_count, const View& tick, const View& retrace,
               uint64_t lead);
    void event(const Event& e);
    // A partition's marker, with its view's event count since the start.
    void marker(RecordTag tag, uint64_t count);
    // Writes END and flushes. False when any write failed.
    bool finish();

    bool active() const { return active_; }

  private:
    void put(uint8_t byte);
    void put_varint(uint64_t v);
    void put_zigzag(int32_t v);
    void put_port(const PortState& s);
    void flush();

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
    // Checks the whole recording and starts at its header. SL_ERROR_INVALID_ARGUMENT for data that is not a valid
    // recording, SL_ERROR_UNSUPPORTED for another version or port count.
    sl_result start(const void* data, size_t size, uint32_t port_count);
    void stop() { active_ = false; }
    bool active() const { return active_; }

    // Publishes the next recorded tick. False, ending the replay, when none is left.
    bool tick();
    // Publishes the next recorded retrace; without one left, publishes the retrace view unchanged.
    void retrace();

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

    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    uint32_t port_count_ = 0;
    EventCursor tick_events_;
    EventCursor retrace_events_;
    MarkerCursor tick_markers_;
    MarkerCursor retrace_markers_;
    bool active_ = false;
};

} // namespace sonar::input
