// SPDX-License-Identifier: GPL-3.0-or-later
#include "dump/symbols.hpp"

#include <sonar/base/endian.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sonar::dump {

void Error::set(const char* format, ...) {
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof text, format, args);
    va_end(args);
}

SymbolTable::SymbolTable() { (void)strings_.append("", 1); }

uint32_t SymbolTable::add_string(std::string_view text) {
    if (text.empty())
        return 0;
    if (strings_.empty() && !strings_.append("", 1))
        return UINT32_MAX;
    const size_t offset = strings_.size();
    if (offset + text.size() + 1 > UINT32_MAX || !strings_.append(text.data(), text.size()) || !strings_.append("", 1))
        return UINT32_MAX;
    return static_cast<uint32_t>(offset);
}

bool SymbolTable::add(std::string_view name, std::string_view file, uint64_t address, uint64_t size, SymbolKind kind,
                      uint8_t flags) {
    const uint32_t name_offset = add_string(name);
    const uint32_t file_offset = add_string(file);
    if (name_offset == UINT32_MAX || file_offset == UINT32_MAX)
        return false;
    return symbols.push_back(Symbol{address, size, name_offset, 0, file_offset, kind, flags});
}

void SymbolTable::finish() {
    std::sort(symbols.begin(), symbols.end(), [this](const Symbol& a, const Symbol& b) {
        if (a.address != b.address)
            return a.address < b.address;
        if (a.size != b.size)
            return a.size > b.size;
        return name(a) < name(b);
    });
}

const Symbol* SymbolTable::find(uint64_t address) const {
    const Symbol* end = symbols.end();
    const Symbol* it =
        std::upper_bound(symbols.begin(), end, address, [](uint64_t a, const Symbol& s) { return a < s.address; });
    // A symbol starting further back may still hold the address when a smaller one sits inside it.
    for (int back = 0; back < 16 && it != symbols.begin(); ++back) {
        --it;
        const uint64_t size = it->size ? it->size : 1;
        if (address - it->address < size)
            return it;
    }
    return nullptr;
}

std::string_view SymbolTable::string(uint32_t offset) const {
    if (offset == 0 || offset >= strings_.size())
        return {};
    return std::string_view(reinterpret_cast<const char*>(strings_.data()) + offset);
}

bool SymbolTable::writable(uint64_t address, uint64_t size) const {
    for (const AddressRange& range : writable_ranges)
        if (address >= range.address && address - range.address <= range.size &&
            size <= range.size - (address - range.address))
            return true;
    return false;
}

namespace {

// A text of `size` characters, `at` giving each, so FILE:NAME is matched without joining its parts.
template <class At>
bool glob(std::string_view pattern, size_t size, At at) {
    size_t p = 0, t = 0, star = std::string_view::npos, resume = 0;
    while (t < size) {
        if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == at(t))) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

bool glob_file(std::string_view pattern, std::string_view file, std::string_view name) {
    return glob(pattern, file.size() + 1 + name.size(), [&](size_t i) {
        return i < file.size() ? file[i] : i == file.size() ? ':' : name[i - file.size() - 1];
    });
}

} // namespace

bool glob_match(std::string_view pattern, std::string_view text) {
    return glob(pattern, text.size(), [&](size_t i) { return text[i]; });
}

namespace {

bool starts_with(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

// The first name a mangled C++ name is scoped in: "_ZN5sonar3fooE" gives "sonar", "_ZNSt..." gives "std".
std::string_view outer_scope(std::string_view name) {
    std::string_view n = name.substr(2);
    while (!n.empty() && (n[0] == 'Z' || n[0] == 'N' || n[0] == 'L' || n[0] == 'K' || n[0] == 'V'))
        n.remove_prefix(1);
    if (n.size() >= 2 && n[0] == 'S' && n[1] >= 'a' && n[1] <= 'z')
        return "std";
    size_t length = 0, digits = 0;
    while (digits < n.size() && n[digits] >= '0' && n[digits] <= '9' && length < 100000)
        length = length * 10 + static_cast<size_t>(n[digits++] - '0');
    if (digits == 0)
        return {};
    return n.substr(digits, length);
}

// GCC's local constants, such as the array behind an initializer_list: C.<n>.<m>.
bool compiler_constant(std::string_view name) {
    return name.size() > 2 && starts_with(name, "C.") && name[2] >= '0' && name[2] <= '9';
}

// Clang's counting runtime, which a profile-generating build links (cmake/SonarProfile.cmake), names its variables
// without the implementation's prefix. Its file-local ones carry their objects' names; its others are these. They are
// the runtime's in an image that links it alone, so in any other a game's variable of the same name is compared.
bool counting_runtime(std::string_view name, std::string_view file) {
    if (starts_with(file, "InstrProfiling") || starts_with(file, "GCDAProfiling") || starts_with(name, "lprof"))
        return true;
    static constexpr std::string_view globals[] = {"CurrentVNode", "DynamicBufferIOBuffer", "EndVNode",
                                                   "FreeHook",     "VPBufferSize",          "VPMaxNumValsPerSite",
                                                   "VPMergeHook",  "reset_fn_list",         "writeout_fn_list"};
    for (std::string_view global : globals)
        if (name == global)
            return true;
    return false;
}

} // namespace

bool runtime_symbol(std::string_view name) {
    // Versioned names are the C library's objects copied into the executable (stdout@GLIBC_2.2.5); names with two
    // leading underscores are reserved to the implementation, the sanitizers' runtimes among it.
    if (name.find('@') != std::string_view::npos || starts_with(name, "__") || starts_with(name, "_IO_") ||
        starts_with(name, "DW.ref.") || starts_with(name, "completed.") || name == "_DYNAMIC" ||
        name == "_GLOBAL_OFFSET_TABLE_" || compiler_constant(name))
        return true;
    if (starts_with(name, "sl_"))
        return true;
    if (!starts_with(name, "_Z"))
        return false;
    // Virtual tables, type information and guard variables are the compiler's.
    if (starts_with(name, "_ZT") || starts_with(name, "_ZGV") || starts_with(name, "_ZTh"))
        return true;
    const std::string_view scope = outer_scope(name);
    return scope == "std" || scope == "sonar" || starts_with(scope, "__");
}

void apply_filter(SymbolTable& table, const SymbolFilter& filter) {
    for (SharedFile& shared : table.shared_files)
        shared.matched = false;
    // An image that links Clang's counting runtime defines this.
    bool counting = false;
    for (const Symbol& s : table.symbols)
        counting = counting || table.name(s) == "__llvm_profile_runtime";
    for (Symbol& s : table.symbols) {
        s.flags = static_cast<uint8_t>(s.flags & ~symbol_compare);
        if (s.kind != SymbolKind::data || s.size == 0 || !table.writable(s.address, s.size))
            continue;
        const std::string_view name = table.name(s);
        const std::string_view display = table.display(s);
        const std::string_view file = table.file(s);
        // A file-local C++ variable is mangled (_ZL16sl_test_case_12), so its sl_ prefix shows only once demangled.
        if (!filter.runtime_symbols &&
            (runtime_symbol(name) || starts_with(display, "sl_") || (counting && counting_runtime(name, file))))
            continue;
        // A file-local variable also matches as FILE:NAME; a global has no file. Only a pattern with a ':' is
        // tried so, as a '*' would otherwise reach across the ':' and a name pattern match a file's name.
        auto note_shared = [&] {
            for (SharedFile& f : table.shared_files)
                if (table.string(f.name) == file)
                    f.matched = true;
        };
        // Every pattern is tried, so each one that matches by a shared file is noted.
        auto matches = [&](const char* const* patterns, uint32_t count) {
            bool matched = false;
            for (uint32_t i = 0; i < count; ++i) {
                const std::string_view pattern = patterns[i];
                if (glob_match(pattern, name) || glob_match(pattern, display)) {
                    matched = true;
                } else if (!file.empty() && pattern.find(':') != std::string_view::npos &&
                           (glob_file(pattern, file, name) || glob_file(pattern, file, display))) {
                    matched = true;
                    note_shared();
                }
            }
            return matched;
        };
        const bool included = !filter.include_count || matches(filter.include, filter.include_count);
        if (matches(filter.exclude, filter.exclude_count) || !included)
            continue;
        s.flags = static_cast<uint8_t>(s.flags | symbol_compare);
    }
}

bool write_manifest(const SymbolTable& table, ByteBuffer& out) {
    const std::string_view strings(reinterpret_cast<const char*>(table.string_data()), table.string_size());
    uint8_t header[manifest_header_size] = {};
    std::memcpy(header, manifest_magic, sizeof manifest_magic);
    sl_store_le32(header + manifest_off_version, manifest_version);
    sl_store_le32(header + manifest_off_header_size, static_cast<uint32_t>(manifest_header_size));
    sl_store_le32(header + manifest_off_symbol_count, static_cast<uint32_t>(table.symbols.size()));
    sl_store_le32(header + manifest_off_range_count, static_cast<uint32_t>(table.writable_ranges.size()));
    sl_store_le32(header + manifest_off_strings_size, static_cast<uint32_t>(strings.size()));
    header[manifest_off_pointer_size] = table.pointer_size;
    header[manifest_off_build_id_size] = static_cast<uint8_t>(table.build_id_size);
    header[manifest_off_format] = static_cast<uint8_t>(table.format);
    sl_store_le64(header + manifest_off_image_start, table.image_start);
    sl_store_le64(header + manifest_off_image_end, table.image_end);
    std::memcpy(header + manifest_off_build_id, table.build_id, table.build_id_size);
    out.clear();
    if (!out.append(header, sizeof header))
        return false;
    for (const AddressRange& range : table.writable_ranges) {
        uint8_t record[manifest_range_size];
        sl_store_le64(record, range.address);
        sl_store_le64(record + 8, range.size);
        if (!out.append(record, sizeof record))
            return false;
    }
    for (const Symbol& s : table.symbols) {
        uint8_t record[manifest_symbol_size] = {};
        sl_store_le64(record, s.address);
        sl_store_le64(record + 8, s.size);
        sl_store_le32(record + 16, s.name);
        sl_store_le32(record + 20, s.display);
        sl_store_le32(record + 24, s.file);
        record[28] = static_cast<uint8_t>(s.kind);
        record[29] = s.flags;
        if (!out.append(record, sizeof record))
            return false;
    }
    return out.append(strings.data(), strings.size());
}

bool read_manifest(const uint8_t* data, size_t size, SymbolTable& out, Error& error) {
    if (size < manifest_header_size || std::memcmp(data, manifest_magic, sizeof manifest_magic) != 0) {
        error.set("not a symbol manifest");
        return false;
    }
    const uint32_t version = sl_load_le32(data + manifest_off_version);
    if (version != manifest_version) {
        error.set("symbol manifest version %u; this tool reads version %u", version, manifest_version);
        return false;
    }
    const uint64_t header_size = sl_load_le32(data + manifest_off_header_size);
    const uint64_t symbol_count = sl_load_le32(data + manifest_off_symbol_count);
    const uint64_t range_count = sl_load_le32(data + manifest_off_range_count);
    const uint64_t strings_size = sl_load_le32(data + manifest_off_strings_size);
    const uint64_t needed =
        header_size + range_count * manifest_range_size + symbol_count * manifest_symbol_size + strings_size;
    const uint32_t build_id_size = data[manifest_off_build_id_size];
    if (header_size < manifest_header_size || needed > size || build_id_size > max_build_id || strings_size == 0) {
        error.set("symbol manifest is truncated or damaged");
        return false;
    }
    const uint8_t* ranges = data + header_size;
    const uint8_t* records = ranges + range_count * manifest_range_size;
    const uint8_t* strings = records + symbol_count * manifest_symbol_size;
    if (strings[0] != 0 || strings[strings_size - 1] != 0) {
        error.set("symbol manifest's strings are damaged");
        return false;
    }
    out = SymbolTable();
    out.pointer_size = data[manifest_off_pointer_size];
    out.format = static_cast<ImageFormat>(data[manifest_off_format]);
    out.image_start = sl_load_le64(data + manifest_off_image_start);
    out.image_end = sl_load_le64(data + manifest_off_image_end);
    out.build_id_size = build_id_size;
    std::memcpy(out.build_id, data + manifest_off_build_id, build_id_size);
    if (!out.set_strings(strings, static_cast<size_t>(strings_size)) ||
        !out.writable_ranges.reserve(static_cast<size_t>(range_count)) ||
        !out.symbols.reserve(static_cast<size_t>(symbol_count))) {
        error.set("out of memory");
        return false;
    }
    for (uint64_t i = 0; i < range_count; ++i) {
        const uint8_t* r = ranges + i * manifest_range_size;
        (void)out.writable_ranges.push_back({sl_load_le64(r), sl_load_le64(r + 8)});
    }
    for (uint64_t i = 0; i < symbol_count; ++i) {
        const uint8_t* r = records + i * manifest_symbol_size;
        Symbol s{sl_load_le64(r),
                 sl_load_le64(r + 8),
                 sl_load_le32(r + 16),
                 sl_load_le32(r + 20),
                 sl_load_le32(r + 24),
                 static_cast<SymbolKind>(r[28]),
                 r[29]};
        if (s.name >= strings_size || s.display >= strings_size || s.file >= strings_size) {
            error.set("symbol manifest's symbol %llu is damaged", static_cast<unsigned long long>(i));
            return false;
        }
        (void)out.symbols.push_back(s);
    }
    out.finish();
    return true;
}

bool read_symbols(const uint8_t* data, size_t size, SymbolTable& out, Error& error, Demangler demangle) {
    if (size >= sizeof manifest_magic && std::memcmp(data, manifest_magic, sizeof manifest_magic) == 0)
        return read_manifest(data, size, out, error);
    if (size >= 4 && std::memcmp(data,
                                 "\x7f"
                                 "ELF",
                                 4) == 0) {
        if (!read_elf_symbols(data, size, out, error, demangle))
            return false;
        apply_filter(out, SymbolFilter{});
        return true;
    }
    error.set("neither a symbol manifest nor an executable this tool reads (ELF)");
    return false;
}

} // namespace sonar::dump
