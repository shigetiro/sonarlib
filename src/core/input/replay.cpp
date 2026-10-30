#include "input/replay.hpp"

#include <sonar/base/alloc.h>

namespace sonar::input {
namespace {

uint32_t zigzag(int32_t v) {
    const uint32_t u = static_cast<uint32_t>(v);
    return v < 0 ? ~(u << 1) : u << 1;
}

int32_t unzigzag(uint32_t u) {
    const uint32_t magnitude = u >> 1;
    return (u & 1u) ? static_cast<int32_t>(~magnitude) : static_cast<int32_t>(magnitude);
}

// Bounds-checked reading. Every read fails, changing nothing the caller keeps, past the end or on a malformed
// varint.
struct Reader {
    const uint8_t* data;
    size_t size;
    size_t pos;

    bool u8(uint8_t& out) {
        if (pos >= size)
            return false;
        out = data[pos++];
        return true;
    }
    bool varint(uint64_t& out) {
        uint64_t v = 0;
        for (uint32_t shift = 0; shift < 64; shift += 7) {
            uint8_t byte;
            if (!u8(byte))
                return false;
            const uint64_t bits = byte & 0x7fu;
            // The tenth byte holds bit 63 only.
            if (shift == 63 && bits > 1)
                return false;
            v |= bits << shift;
            if (!(byte & 0x80u)) {
                out = v;
                return true;
            }
        }
        return false;
    }
    bool zigzag32(int32_t& out) {
        uint64_t v;
        if (!varint(v) || v > UINT32_MAX)
            return false;
        out = unzigzag(static_cast<uint32_t>(v));
        return true;
    }
    bool port_state(PortState& s) {
        uint8_t flags, profile, axis_count;
        uint64_t buttons;
        if (!u8(flags) || !u8(profile) || !u8(axis_count) || (flags & ~1u) || axis_count > SL_INPUT_MAX_AXES ||
            !varint(buttons))
            return false;
        s = PortState{};
        s.connected = flags & 1u;
        s.profile = profile;
        s.axis_count = axis_count;
        s.buttons = buttons;
        for (uint32_t a = 0; a < axis_count; ++a)
            if (!zigzag32(s.axes[a]))
                return false;
        return true;
    }
};

struct Record {
    enum Type { rec_end, rec_tick, rec_retrace, rec_event } type = rec_end;
    uint64_t delta = 0;
    Event event;
};

bool read_record(Reader& r, uint32_t port_count, Record& out) {
    uint8_t tag;
    if (!r.u8(tag))
        return false;
    out = Record{};
    switch (tag) {
    case tag_end: out.type = Record::rec_end; return true;
    case tag_tick: out.type = Record::rec_tick; return r.varint(out.delta);
    case tag_retrace: out.type = Record::rec_retrace; return r.varint(out.delta);
    default: break;
    }
    const uint8_t kind = tag & 0xC0u;
    const uint8_t port = tag & 0x07u;
    const bool flag = (tag & 0x08u) != 0;
    if (kind == 0 || (tag & 0x30u) || port >= port_count)
        return false;
    out.type = Record::rec_event;
    Event& e = out.event;
    e.port = port;
    uint8_t index;
    if (!r.u8(index))
        return false;
    switch (kind) {
    case tag_button:
        if (index >= 64)
            return false;
        e.kind = event_button;
        e.index = index;
        e.value = flag ? 1 : 0;
        return true;
    case tag_axis:
        if (flag || index >= SL_INPUT_MAX_AXES)
            return false;
        e.kind = event_axis;
        e.index = index;
        return r.zigzag32(e.value);
    default:
        e.kind = event_connection;
        e.index = flag ? 1 : 0;
        e.value = index;
        return true;
    }
}

} // namespace

// ---- RecordWriter -------------------------------------------------------------------------------------------

RecordWriter::~RecordWriter() {
    if (buffer_)
        sl_mem_free(buffer_, buffer_size, 1);
}

bool RecordWriter::init() {
    if (!buffer_)
        buffer_ = static_cast<uint8_t*>(sl_mem_alloc(buffer_size, 1));
    return buffer_ != nullptr;
}

void RecordWriter::start(const sl_input_record_desc& desc, uint32_t port_count, const View& tick, const View& retrace,
                         uint64_t lead) {
    desc_ = desc;
    used_ = 0;
    tick_count_ = retrace_count_ = 0;
    active_ = true;
    failed_ = false;
    put('S');
    put('L');
    put('I');
    put('R');
    put(static_cast<uint8_t>(record_version & 0xffu));
    put(static_cast<uint8_t>(record_version >> 8));
    put(static_cast<uint8_t>(port_count));
    put(0);
    for (uint32_t p = 0; p < port_count; ++p)
        put_port(tick.ports[p]);
    for (uint32_t p = 0; p < port_count; ++p)
        put_port(retrace.ports[p]);
    for (uint32_t p = 0; p < port_count; ++p) {
        put_varint(retrace.pressed[p]);
        put_varint(retrace.released[p]);
    }
    put_varint(lead);
}

void RecordWriter::event(const Event& e) {
    const uint8_t port = e.port & 0x07u;
    switch (e.kind) {
    case event_button:
        put(static_cast<uint8_t>(tag_button | (e.value != 0 ? 0x08u : 0u) | port));
        put(e.index);
        break;
    case event_axis:
        put(static_cast<uint8_t>(tag_axis | port));
        put(e.index);
        put_zigzag(e.value);
        break;
    default:
        put(static_cast<uint8_t>(tag_connection | (e.index != 0 ? 0x08u : 0u) | port));
        put(static_cast<uint8_t>(e.value));
        break;
    }
}

void RecordWriter::marker(RecordTag tag, uint64_t count) {
    uint64_t& last = tag == tag_tick ? tick_count_ : retrace_count_;
    put(tag);
    put_varint(count - last);
    last = count;
}

bool RecordWriter::finish() {
    put(tag_end);
    flush();
    active_ = false;
    return !failed_;
}

void RecordWriter::put(uint8_t byte) {
    if (used_ == buffer_size)
        flush();
    buffer_[used_++] = byte;
}

void RecordWriter::put_varint(uint64_t v) {
    while (v >= 0x80u) {
        put(static_cast<uint8_t>((v & 0x7fu) | 0x80u));
        v >>= 7;
    }
    put(static_cast<uint8_t>(v));
}

void RecordWriter::put_zigzag(int32_t v) { put_varint(zigzag(v)); }

void RecordWriter::put_port(const PortState& s) {
    put(s.connected ? 1 : 0);
    put(s.profile);
    put(s.axis_count);
    put_varint(s.buttons);
    for (uint32_t a = 0; a < s.axis_count; ++a)
        put_zigzag(s.axes[a]);
}

void RecordWriter::flush() {
    // After a failed write the rest is dropped: a recording with a hole is no recording.
    if (used_ > 0 && !failed_ && !desc_.write(desc_.user, buffer_, used_))
        failed_ = true;
    used_ = 0;
}

// ---- Player -------------------------------------------------------------------------------------------------

sl_result Player::start(const void* data, size_t size, uint32_t port_count) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    if (!bytes || size < 8 || bytes[0] != 'S' || bytes[1] != 'L' || bytes[2] != 'I' || bytes[3] != 'R')
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t version = static_cast<uint32_t>(bytes[4]) | static_cast<uint32_t>(bytes[5]) << 8;
    if (version != record_version)
        return SL_ERROR_UNSUPPORTED;
    if (bytes[6] != port_count)
        return SL_ERROR_UNSUPPORTED;
    if (bytes[7] != 0)
        return SL_ERROR_INVALID_ARGUMENT;

    Reader r{bytes, size, 8};
    View tick, retrace;
    for (uint32_t p = 0; p < port_count; ++p)
        if (!r.port_state(tick.ports[p]))
            return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t p = 0; p < port_count; ++p)
        if (!r.port_state(retrace.ports[p]))
            return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t p = 0; p < port_count; ++p)
        if (!r.varint(retrace.pressed[p]) || !r.varint(retrace.released[p]))
            return SL_ERROR_INVALID_ARGUMENT;
    uint64_t lead;
    if (!r.varint(lead))
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t records = r.pos;

    // Every record, before anything is published: replay never meets bad data halfway.
    uint64_t events = 0;
    uint64_t tick_count = 0;
    uint64_t retrace_count = 0;
    for (;;) {
        Record rec;
        if (!read_record(r, port_count, rec))
            return SL_ERROR_INVALID_ARGUMENT;
        if (rec.type == Record::rec_end)
            break;
        if (rec.type == Record::rec_event) {
            ++events;
            continue;
        }
        uint64_t& count = rec.type == Record::rec_tick ? tick_count : retrace_count;
        if (rec.delta > events - count)
            return SL_ERROR_INVALID_ARGUMENT;
        count += rec.delta;
    }
    if (r.pos != size || lead > events)
        return SL_ERROR_INVALID_ARGUMENT;

    // The published snapshots start as the header's states, without edges.
    tick_view = tick;
    tick_view.publish(port_count);
    retrace_view = retrace;
    retrace_view.publish(port_count);
    for (uint32_t p = 0; p < port_count; ++p) {
        retrace_view.pressed[p] = retrace.pressed[p];
        retrace_view.released[p] = retrace.released[p];
        retrace_view.published[p].pressed = retrace_view.published[p].released = 0;
    }

    data_ = bytes;
    size_ = size;
    port_count_ = port_count;
    tick_events_ = {records, 0};
    retrace_events_ = {records, 0};
    View skipped; // the lead: the retrace states already hold it
    advance(retrace_events_, lead, skipped);
    tick_markers_ = {records, 0};
    retrace_markers_ = {records, 0};
    active_ = true;
    return SL_OK;
}

bool Player::tick() {
    if (!active_)
        return false;
    if (!next_marker(tick_markers_, tag_tick)) {
        active_ = false;
        return false;
    }
    const uint64_t count = tick_markers_.count;
    if (retrace_events_.events < count)
        advance(retrace_events_, count, retrace_view);
    advance(tick_events_, count, tick_view);
    tick_view.publish(port_count_);
    return true;
}

void Player::retrace() {
    if (!active_)
        return;
    if (next_marker(retrace_markers_, tag_retrace))
        advance(retrace_events_, retrace_markers_.count, retrace_view);
    retrace_view.publish(port_count_);
}

void Player::advance(EventCursor& cursor, uint64_t count, View& view) {
    Reader r{data_, size_, cursor.pos};
    while (cursor.events < count) {
        Record rec;
        if (!read_record(r, port_count_, rec) || rec.type == Record::rec_end)
            break; // start() checked every record, so this does not happen
        if (rec.type != Record::rec_event)
            continue;
        view.apply(rec.event);
        ++cursor.events;
    }
    cursor.pos = r.pos;
}

bool Player::next_marker(MarkerCursor& cursor, RecordTag tag) {
    Reader r{data_, size_, cursor.pos};
    for (;;) {
        Record rec;
        const size_t at = r.pos;
        if (!read_record(r, port_count_, rec) || rec.type == Record::rec_end) {
            cursor.pos = at;
            return false;
        }
        if ((tag == tag_tick && rec.type == Record::rec_tick) ||
            (tag == tag_retrace && rec.type == Record::rec_retrace)) {
            cursor.pos = r.pos;
            cursor.count += rec.delta;
            return true;
        }
    }
}

} // namespace sonar::input
