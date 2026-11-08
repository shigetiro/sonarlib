// sl-schema's parser and generator: a schema (the console layout of a game's structures) into C converters to and
// from the port's own structures (roadmap.md, M6 step 6b; porting-model.md, Data).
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

struct Bits {
    std::string member;
    uint32_t width;
    bool is_signed; // sign-extended from its top bit
};

struct Field;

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
};

struct Struct {
    int line;
    std::string name; // the console name
    uint64_t size;    // the console size in bytes
    std::string type; // the port's C type: a structure, or a union whose member is always the same
    std::vector<Field> fields;
    bool same; // the port's type has the console's layout, which the generated source asserts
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
// includes the header as `header_name`; the header includes each of `includes`, then sonar/base/endian.h. The prefix
// is a C identifier.
Output generate(const Schema& schema, const std::string& prefix, const std::string& header_name,
                const std::vector<std::string>& includes);

// The schema as the parser read it, for tools/schema/dwarf_check.py: the format is in sl-schema's usage text.
std::string describe(const Schema& schema);

bool valid_identifier(std::string_view text);

} // namespace sonar::schema
