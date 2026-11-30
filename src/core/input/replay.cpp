// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/replay.hpp"

#include <sonar/alloc.h>

#include <cstring>

namespace sonar::input {
namespace {

uint32_t zigzag(int32_t v) {
    const uint32_t u = static_cast<uint32_t>(v);
    return v < 0 ? ~(u << 1) : u << 1;
}

uint64_t zigzag64(int64_t v) {
    const uint64_t u = static_cast<uint64_t>(v);
    return v < 0 ? ~(u << 1) : u << 1;
}

int32_t unzigzag(uint32_t u) {
    const uint32_t magnitude = u >> 1;
    return (u & 1u) ? static_cast<int32_t>(~magnitude) : static_cast<int32_t>(magnitude);
}

// Bounds-checked reading. Every read fails, changing nothing the caller keeps, past the end or on a malformed
// varint. ran_out says a read failed for bytes the data does not have, as at the end of a recording cut short.
struct Reader {
    const uint8_t* data;
    size_t size;
    size_t pos;
    bool ran_out = false;

    bool u8(uint8_t& out) {
        if (pos >= size) {
            ran_out = true;
            return false;
        }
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
    bool varint32(uint32_t& out) {
        uint64_t v;
        if (!varint(v) || v > UINT32_MAX)
            return false;
        out = static_cast<uint32_t>(v);
        return true;
    }
    bool int32(int32_t& out) {
        uint64_t v;
        if (!varint(v) || v > INT32_MAX)
            return false;
        out = static_cast<int32_t>(v);
        return true;
    }
    bool u64(uint64_t& out) {
        if (size - pos < 8) {
            ran_out = true;
            return false;
        }
        uint64_t v = 0;
        for (uint32_t i = 0; i < 8; ++i)
            v |= static_cast<uint64_t>(data[pos + i]) << (8 * i);
        pos += 8;
        out = v;
        return true;
    }
    bool bytes(uint64_t count, std::span<const uint8_t>& out) {
        if (count > size - pos) {
            ran_out = true;
            return false;
        }
        out = {data + pos, static_cast<size_t>(count)};
        pos += static_cast<size_t>(count);
        return true;
    }
    // A string below `limit` bytes; any length with limit 0.
    bool string(std::string_view& out, size_t limit = 0) {
        uint64_t length;
        std::span<const uint8_t> b;
        if (!varint(length) || (limit && length >= limit) || !bytes(length, b))
            return false;
        out = {reinterpret_cast<const char*>(b.data()), b.size()};
        return true;
    }
    // `count` key and value pairs.
    bool pairs(uint64_t count, std::span<const uint8_t>& out) {
        const size_t from = pos;
        for (uint64_t i = 0; i < count; ++i) {
            std::string_view key, value;
            if (!string(key) || !string(value))
                return false;
        }
        out = {data + from, pos - from};
        return true;
    }
    bool at_end() const { return pos == size; }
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

bool read_record(Reader& r, uint32_t port_count, uint32_t version, Record& out) {
    uint8_t tag;
    if (!r.u8(tag))
        return false;
    out = Record{};
    switch (tag) {
    case tag_end: out.type = Record::rec_end; return true;
    case tag_tick: out.type = Record::rec_tick; return r.varint(out.delta);
    case tag_retrace: out.type = Record::rec_retrace; return r.varint(out.delta);
    case tag_settings:
        out.type = Record::rec_settings;
        return version >= 2 && r.varint(out.delta) && r.pairs(out.delta, out.pairs);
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

bool read_program(Reader& r, RecordStart& out) {
    std::span<const uint8_t> rest;
    if (!r.varint32(out.library_version) || !r.string(out.app, record_name_size) ||
        !r.string(out.port_version, record_name_size) || !r.string(out.package_version, record_name_size) ||
        !r.bytes(r.size - r.pos, rest) || rest.size() > record_max_build_id)
        return false;
    out.build_id = rest;
    return true;
}

bool read_package(Reader& r, RecordedPackage& out) {
    return r.string(out.name, record_package_name_size) && r.string(out.importer, record_package_name_size) &&
           r.varint32(out.importer_version) && r.u64(out.tables_hash);
}

bool read_save(Reader& r, RecordedSave& out) {
    uint64_t length;
    return r.string(out.name, SL_SAVE_NAME_MAX_LEN + 1) && !out.name.empty() && r.varint(length) &&
           r.bytes(length, out.container);
}

bool read_calendar(Reader& r, sl_os_calendar& out) {
    int32_t year;
    if (!r.zigzag32(year))
        return false;
    out.year = year;
    for (int32_t* field : {&out.month, &out.day, &out.hour, &out.minute, &out.second, &out.millisecond,
                           &out.microsecond, &out.weekday, &out.year_day})
        if (!r.int32(*field))
            return false;
    return true;
}

// Version 2's start block. Each known chunk once, holding exactly its fields.
bool read_start(Reader& r, RecordStart& out) {
    uint64_t chunks;
    if (!r.varint(chunks))
        return false;
    for (uint64_t i = 0; i < chunks; ++i) {
        std::span<const uint8_t> id;
        uint64_t length;
        std::span<const uint8_t> body;
        if (!r.bytes(4, id) || !r.varint(length) || !r.bytes(length, body))
            return false;
        Reader c{body.data(), body.size(), 0};
        const auto is = [&](const char (&name)[4]) { return std::memcmp(id.data(), name, 4) == 0; };
        bool ok = true;
        if (is(chunk_program)) {
            ok = !out.has_program && read_program(c, out);
            out.has_program = true;
        } else if (is(chunk_packages)) {
            ok = !out.has_packages && c.varint(out.package_count);
            const size_t from = c.pos;
            for (uint64_t p = 0; ok && p < out.package_count; ++p) {
                RecordedPackage package;
                ok = read_package(c, package);
            }
            out.packages = body.subspan(from);
            out.has_packages = true;
        } else if (is(chunk_calendar)) {
            ok = !out.has_calendar && read_calendar(c, out.calendar);
            out.has_calendar = true;
        } else if (is(chunk_settings)) {
            ok = !out.has_settings && c.varint(out.setting_count) && c.pairs(out.setting_count, out.settings);
            out.has_settings = true;
        } else if (is(chunk_port)) {
            ok = !out.has_port && c.bytes(body.size(), out.port);
            out.has_port = true;
        } else if (is(chunk_saves)) {
            ok = !out.has_saves && c.varint(out.save_count);
            const size_t from = c.pos;
            for (uint64_t s = 0; ok && s < out.save_count; ++s) {
                RecordedSave save;
                ok = read_save(c, save);
            }
            out.saves = body.subspan(from);
            out.has_saves = true;
        } else {
            continue; // another version's chunk
        }
        if (!ok || !c.at_end())
            return false;
    }
    return true;
}

} // namespace

// ---- Reading ----------------------------------------------------------------------------------------------------

sl_result read_head(const void* data, size_t size, RecordHead& out) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    if (!bytes || size < 8 || std::memcmp(bytes, "SLIR", 4) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t version = static_cast<uint32_t>(bytes[4]) | static_cast<uint32_t>(bytes[5]) << 8;
    if (version < 1 || version > record_version)
        return SL_ERROR_UNSUPPORTED;
    const uint32_t port_count = bytes[6];
    if (port_count == 0 || port_count > SL_INPUT_MAX_PORTS || bytes[7] != 0)
        return SL_ERROR_INVALID_ARGUMENT;

    out.version = version;
    out.port_count = port_count;
    out.tick = View{};
    out.retrace = View{};
    out.start = RecordStart{};
    Reader r{bytes, size, 8};
    for (uint32_t p = 0; p < port_count; ++p)
        if (!r.port_state(out.tick.ports[p]))
            return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t p = 0; p < port_count; ++p)
        if (!r.port_state(out.retrace.ports[p]))
            return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t p = 0; p < port_count; ++p)
        if (!r.varint(out.retrace.pressed[p]) || !r.varint(out.retrace.released[p]))
            return SL_ERROR_INVALID_ARGUMENT;
    if (!r.varint(out.lead) || (version >= 2 && !read_start(r, out.start)))
        return SL_ERROR_INVALID_ARGUMENT;
    out.records = r.pos;
    return SL_OK;
}

void read_pairs(std::span<const uint8_t> bytes, uint64_t count, PairFn fn, void* user) {
    Reader r{bytes.data(), bytes.size(), 0};
    for (uint64_t i = 0; i < count; ++i) {
        std::string_view key, value;
        if (!r.string(key) || !r.string(value))
            return; // checked already, so this does not happen
        fn(user, key, value);
    }
}

bool read_packages(std::span<const uint8_t> bytes, uint64_t count, PackageFn fn, void* user) {
    Reader r{bytes.data(), bytes.size(), 0};
    for (uint64_t i = 0; i < count; ++i) {
        RecordedPackage package;
        if (!read_package(r, package))
            return true; // checked already, so this does not happen
        if (!fn(user, package))
            return false;
    }
    return true;
}

bool read_saves(std::span<const uint8_t> bytes, uint64_t count, SaveFn fn, void* user) {
    Reader r{bytes.data(), bytes.size(), 0};
    for (uint64_t i = 0; i < count; ++i) {
        RecordedSave save;
        if (!read_save(r, save))
            return true; // checked already, so this does not happen
        if (!fn(user, save))
            return false;
    }
    return true;
}

bool next_record(std::span<const uint8_t> bytes, size_t& pos, const RecordHead& head, Record& out) {
    Reader r{bytes.data(), bytes.size(), pos};
    if (!read_record(r, head.port_count, head.version, out))
        return false;
    pos = r.pos;
    return true;
}

sl_result check_records(std::span<const uint8_t> bytes, const RecordHead& head, RecordCounts& out) {
    out = RecordCounts{};
    Reader r{bytes.data(), bytes.size(), head.records};
    uint64_t tick_count = 0; // the events the tick view had applied at the last TICK
    uint64_t retrace_count = 0;
    bool tick_settings = false; // a SETTINGS record since the last TICK
    for (;;) {
        Record rec;
        out.end = r.pos;
        if (!read_record(r, head.port_count, head.version, rec)) {
            if (!r.ran_out)
                return SL_ERROR_INVALID_ARGUMENT;
            break; // cut short, after the record before or within this one
        }
        if (rec.type == Record::rec_end) {
            if (r.pos != bytes.size())
                return SL_ERROR_INVALID_ARGUMENT;
            out.end = r.pos;
            out.complete = true;
            break;
        }
        if (rec.type == Record::rec_event) {
            ++out.events;
            continue;
        }
        if (rec.type == Record::rec_settings) {
            if (tick_settings)
                return SL_ERROR_INVALID_ARGUMENT;
            tick_settings = true;
            continue;
        }
        const bool tick = rec.type == Record::rec_tick;
        if (tick)
            tick_settings = false;
        uint64_t& count = tick ? tick_count : retrace_count;
        if (rec.delta > out.events - count)
            return SL_ERROR_INVALID_ARGUMENT;
        count += rec.delta;
        ++(tick ? out.ticks : out.retraces);
    }
    return head.lead > out.events ? SL_ERROR_INVALID_ARGUMENT : SL_OK;
}

// ---- ByteWriter -------------------------------------------------------------------------------------------------

void ByteWriter::u64(uint64_t v) {
    uint8_t b[8];
    for (uint32_t i = 0; i < 8; ++i)
        b[i] = static_cast<uint8_t>(v >> (8 * i));
    bytes(b);
}

void ByteWriter::varint(uint64_t v) {
    uint8_t b[10];
    size_t n = 0;
    while (v >= 0x80u) {
        b[n++] = static_cast<uint8_t>((v & 0x7fu) | 0x80u);
        v >>= 7;
    }
    b[n++] = static_cast<uint8_t>(v);
    bytes({b, n});
}

void ByteWriter::zigzag(int64_t v) { varint(zigzag64(v)); }

void ByteWriter::string(std::string_view s) {
    varint(s.size());
    bytes({reinterpret_cast<const uint8_t*>(s.data()), s.size()});
}

void ByteWriter::bytes(std::span<const uint8_t> b) {
    if (ok_ && !b.empty() && !out_->append(b.data(), b.size()))
        ok_ = false;
}

void ByteWriter::chunk(const char (&id)[4], const ByteBuffer& body) {
    bytes({reinterpret_cast<const uint8_t*>(id), 4});
    varint(body.size());
    bytes({body.data(), body.size()});
}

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
                         uint64_t lead, std::span<const uint8_t> start_block) {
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
    if (start_block.empty())
        put_varint(0);
    else
        put_bytes(start_block);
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
    flush();
}

void RecordWriter::settings(uint64_t count, std::span<const uint8_t> pairs) {
    put(tag_settings);
    put_varint(count);
    put_bytes(pairs);
    flush();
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

void RecordWriter::put_bytes(std::span<const uint8_t> bytes) {
    for (const uint8_t byte : bytes)
        put(byte);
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
    if (!bytes || size < 8 || std::memcmp(bytes, "SLIR", 4) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t version = static_cast<uint32_t>(bytes[4]) | static_cast<uint32_t>(bytes[5]) << 8;
    if (version < 1 || version > record_version || bytes[6] != port_count)
        return SL_ERROR_UNSUPPORTED;
    RecordHead head;
    if (const sl_result result = read_head(data, size, head); result != SL_OK)
        return result;
    // Every record, before anything is published: replay never meets bad data halfway.
    RecordCounts counts;
    if (const sl_result result = check_records({bytes, size}, head, counts); result != SL_OK)
        return result;

    // The published snapshots start as the header's states, without edges.
    tick_view = head.tick;
    tick_view.publish(port_count);
    retrace_view = head.retrace;
    retrace_view.publish(port_count);
    for (uint32_t p = 0; p < port_count; ++p) {
        retrace_view.pressed[p] = head.retrace.pressed[p];
        retrace_view.released[p] = head.retrace.released[p];
        retrace_view.published[p].pressed = retrace_view.published[p].released = 0;
    }

    data_ = bytes;
    size_ = counts.end;
    counts_ = counts;
    port_count_ = port_count;
    version_ = version;
    records_ = head.records;
    tick_events_ = {records_, 0};
    retrace_events_ = {records_, 0};
    View skipped; // the lead: the retrace states already hold it
    advance(retrace_events_, head.lead, skipped);
    tick_markers_ = {records_, 0};
    retrace_markers_ = {records_, 0};
    settings_seen_ = records_;
    lead_settings_done_ = false;
    start_ = head.start;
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
        if (!read_record(r, port_count_, version_, rec) || rec.type == Record::rec_end)
            break; // start() checked the count against every record, so this does not happen
        if (rec.type != Record::rec_event)
            continue;
        view.apply(rec.event);
        ++cursor.events;
    }
    cursor.pos = r.pos;
}

bool Player::boundary_settings(PairFn fn, void* user) {
    if (!active_)
        return false;
    bool any = false;
    if (!lead_settings_done_) {
        lead_settings_done_ = true;
        any = settings_from(records_, fn, user);
    }
    if (tick_markers_.pos != settings_seen_) {
        settings_seen_ = tick_markers_.pos;
        any = settings_from(tick_markers_.pos, fn, user) || any;
    }
    return any;
}

bool Player::settings_from(size_t pos, PairFn fn, void* user) const {
    Reader r{data_, size_, pos};
    for (;;) {
        Record rec;
        if (!read_record(r, port_count_, version_, rec) || rec.type == Record::rec_end || rec.type == Record::rec_tick)
            return false;
        if (rec.type == Record::rec_settings) {
            read_pairs(rec.pairs, rec.delta, fn, user);
            return true;
        }
    }
}

bool Player::next_marker(MarkerCursor& cursor, RecordTag tag) {
    Reader r{data_, size_, cursor.pos};
    for (;;) {
        Record rec;
        const size_t at = r.pos;
        if (!read_record(r, port_count_, version_, rec) || rec.type == Record::rec_end) {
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
