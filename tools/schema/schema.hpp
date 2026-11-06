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

struct Bits {
    std::string member;
    uint32_t width;
};

struct Field {
    int line;
    Type type;
    size_t structure;             // with Type::structure: the index of a structure declared before
    std::string member;           // empty for a bits field
    std::vector<uint64_t> counts; // array counts, outermost first
    uint64_t offset;
    Policy policy;          // offset for ptr unless null; bytes or none otherwise
    std::vector<Bits> bits; // a bits field's members, from the most significant bit
};

struct Struct {
    int line;
    std::string name; // the console name
    uint64_t size;    // the console size in bytes
    std::string type; // the port's C type
    std::vector<Field> fields;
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

// The converters' C source and header. The source includes the header as `header_name`; the header includes each
// of `includes`, then sonar/base/endian.h. The prefix is a C identifier.
Output generate(const Schema& schema, const std::string& prefix, const std::string& header_name,
                const std::vector<std::string>& includes);

bool valid_identifier(std::string_view text);

} // namespace sonar::schema
