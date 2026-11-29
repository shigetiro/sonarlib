// SPDX-License-Identifier: GPL-3.0-or-later
// sl-schema's parser and generator: a schema (the console layout of a game's structures) into C converters to and
// from the port's own structures.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sonar::schema {

enum class Type : uint8_t { u8, s8, u16, s16, u32, s32, u64, s64, f32, f64, ptr, structure };
enum class Policy : uint8_t { none, bytes, offset, null };
// What a line converts: a field, a bits field's members, or a union one of its members decides.
enum class Kind : uint8_t { field, bits, union_ };
// A structure's byte order on the console: big unless its line says `order le`.
enum class Order : uint8_t { big, little };
// What a ptr's target is, and how its elements are counted (sonar/import_walk.h's kinds).
enum class TargetKind : uint8_t { structure, scalar, string, ptr };
enum class CountKind : uint8_t { constant, by, until, extent, call };

struct Bits {
    std::string member;
    uint32_t width;
    bool is_signed; // sign-extended from its top bit
};

struct Field;

// An until count's member, as the parser resolves it: where it lies in the target's element and how it is read. A
// scalar or ptr target's `[until == VALUE]` names no path and reads the element itself.
struct Until {
    std::string path;         // from the target structure's start; empty for a scalar or ptr target
    std::string text;         // the value as written
    uint64_t value = 0;       // sign-extended when signed
    uint64_t offset = 0;      // the member's, or its bits container's, offset in the element
    uint64_t size = 0;        // 1, 2, 4 or 8
    Order order = Order::big; // the order of the structure that declares the member; the holder's for a scalar
    bool is_signed = false;
    bool is_pointer = false; // a ptr member or element, whose value is 0
    uint32_t shift = 0;      // a bits member's shift from the container's least significant bit
    uint32_t width = 0;      // a bits member's width; 0 for a whole member
};

// One level of a ptr's target: `-> NAME [COUNT]`. A ptr target's pointers point to the next level's.
struct Target {
    TargetKind kind = TargetKind::structure;
    std::string name;       // as written: a structure, a scalar type, string or ptr
    size_t structure = 0;   // with TargetKind::structure: the structure's index, resolved after the last line
    Type scalar = Type::u8; // with TargetKind::scalar
    CountKind count = CountKind::constant;
    uint64_t value = 1; // a constant count
    std::string by;     // a by count's member, from the holder structure's start
    bool by_signed = false;
    Until until;      // an until count
    std::string call; // a call count's name
};

// One case of a union: the values it is for, and its lines.
struct Case {
    int line = 0;
    std::vector<uint64_t> values; // as int64_t when the union's `by` is signed
    std::vector<Field> fields;
};

// Every member is a path, identifiers joined by '.'. A line in a union's case is kept with its offset from the
// structure's start and its member from the structure's type, as it is converted.
struct Field {
    int line = 0;
    Kind kind = Kind::field;
    Type type = Type::u8;         // a bits field's container; u8 for a union
    size_t structure = 0;         // with Type::structure: the index of a structure declared before
    std::string member;           // empty for a bits field
    std::vector<uint64_t> counts; // array counts, outermost first
    uint64_t offset = 0;
    Policy policy = Policy::none; // offset for ptr unless null; bytes or none otherwise
    std::vector<Bits> bits;       // a bits field's members, from the most significant bit
    uint64_t size = 0;            // a union's bytes
    std::string by;               // a union's member that picks its case, converted by a line above it
    bool by_signed = false;
    std::vector<Case> cases;      // a union's cases
    bool has_else = false;        // without one, a value no case names copies the union's bytes whole
    int else_line = 0;            // the else's line
    std::vector<Field> otherwise; // the else's lines
    std::vector<Target> targets;  // a ptr's target levels, outermost first; empty without one
};

struct Struct {
    int line;
    std::string name; // the console name
    uint64_t size;    // the console size in bytes
    std::string type; // the port's C type: a structure, or a union whose member is always the same
    std::vector<Field> fields;
    bool same; // the port's type has the console's layout, which the generated source asserts
    Order order = Order::big;
    uint32_t align = 0; // the console alignment the `align` word declares, or 0: its fields' alone
};

struct Schema {
    std::vector<Struct> structs;
};

struct Error {
    int line = 0;
    std::string message;
};

// Parses a schema's text. On an error, fills `error` with its line (from 1) and returns false.
bool parse(std::string_view text, Schema& out, Error& error);

struct Output {
    std::string source;
    std::string header;
};

// The converters' C source and header: from_console, to_console and update_console for each structure. The source
// includes the header as `header_name`; the header includes each of `includes`, then sonar/endian.h. The prefix
// is a C identifier. When a ptr of the schema names a target, the header also includes sonar/import_walk.h, and
// each structure gets its type description, `<prefix>_<Name>_type`, and each structure with a ptr its visitor,
// `<prefix>_<Name>_visit`; a schema without one gets the same output as before targets existed.
Output generate(const Schema& schema, const std::string& prefix, const std::string& header_name,
                const std::vector<std::string>& includes);

// The schema as the parser read it, for tools/schema/dwarf_check.py: the format is in sl-schema's usage text.
std::string describe(const Schema& schema);

bool valid_identifier(std::string_view text);

} // namespace sonar::schema
