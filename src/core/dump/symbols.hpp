// SPDX-License-Identifier: GPL-3.0-or-later
// A build's symbols, as state dumps are read with: every named object and function of the image at its link address,
// and which of them a comparison checks. Read from the executable's symbol table (ELF only; readers for PE with PDB and
// Mach-O would fill the same table) or from a manifest sl-symbols wrote.
#pragma once

#include "dump/image.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>

#include <cstdint>
#include <string_view>

namespace sonar::dump {

// Why a call failed, for a tool to print.
struct Error {
    char text[256] = {};
    void set(const char* format, ...)
#if defined(__GNUC__)
        __attribute__((format(printf, 2, 3)))
#endif
        ;
};

enum class SymbolKind : uint8_t { data = 1, readonly = 2, function = 3 };

inline constexpr uint8_t symbol_compare = 0x1; // a variable a comparison checks
inline constexpr uint8_t symbol_local = 0x2;   // file-local: named with its file

struct Symbol {
    uint64_t address; // link address
    uint64_t size;
    uint32_t name;    // offsets into the table's strings; 0 is ""
    uint32_t display; // demangled name, 0 when the same as the name
    uint32_t file;    // a local symbol's source file, as the symbol table names it
    SymbolKind kind;
    uint8_t flags;
};

enum class ImageFormat : uint8_t { unknown = 0, elf = 1 };

// A file name that more than one object in the executable gives its source, so a pattern that names the file
// matches the variables of each.
struct SharedFile {
    uint32_t name;        // offset into the table's strings
    bool matched = false; // apply_filter matched a variable of it by the file
};

class SymbolTable {
  public:
    SymbolTable();

    [[nodiscard]] bool add(std::string_view name, std::string_view file, uint64_t address, uint64_t size,
                           SymbolKind kind, uint8_t flags);
    [[nodiscard]] uint32_t add_string(std::string_view text);
    // Sorts by address; call once every symbol is added.
    void finish();

    const Symbol* find(uint64_t address) const; // the symbol holding a link address, or null
    std::string_view string(uint32_t offset) const;
    std::string_view name(const Symbol& s) const { return string(s.name); }
    std::string_view display(const Symbol& s) const { return string(s.display ? s.display : s.name); }
    std::string_view file(const Symbol& s) const { return string(s.file); }
    bool writable(uint64_t address, uint64_t size) const;

    const uint8_t* string_data() const { return strings_.data(); }
    size_t string_size() const { return strings_.size(); }
    [[nodiscard]] bool set_strings(const uint8_t* data, size_t size) { return strings_.assign(data, size); }

    Vector<Symbol> symbols;
    Vector<AddressRange> writable_ranges;
    Vector<SharedFile> shared_files; // read from an executable; a manifest does not keep them
    uint64_t image_start = 0;
    uint64_t image_end = 0;
    uint8_t build_id[max_build_id] = {};
    uint32_t build_id_size = 0;
    uint8_t pointer_size = 8;
    ImageFormat format = ImageFormat::unknown;

  private:
    ByteBuffer strings_;
};

// Shell-style patterns, '*' and '?', matched against a symbol's name and its demangled name, and a pattern with a
// ':' also against a file-local symbol's FILE:NAME and FILE:DISPLAY, FILE as the symbol table names it.
bool glob_match(std::string_view pattern, std::string_view text);

// Which data symbols a comparison checks: by default every object in the image's writable data except the C and
// C++ runtimes', the sanitizers', Clang's counting runtime's and sonarlib's own; with includes, only those matching
// one; never those matching an exclude. A pattern that matches a variable of a shared file by the file marks that file
// matched.
struct SymbolFilter {
    const char* const* include = nullptr;
    uint32_t include_count = 0;
    const char* const* exclude = nullptr;
    uint32_t exclude_count = 0;
    bool runtime_symbols = false; // keep the runtimes' and sonarlib's own
};
bool runtime_symbol(std::string_view name);
void apply_filter(SymbolTable& table, const SymbolFilter& filter);

// Writes a mangled name's demangled form to `out`; false when it is not a mangled name. The tools pass the C++
// runtime's demangler, which the library itself does not call, since it allocates with malloc.
using Demangler = bool (*)(const char* mangled, String& out);

// Reads an ELF executable or shared library's symbol table (.symtab). Every symbol starts without the compare
// flag. Any thread.
bool read_elf_symbols(const uint8_t* data, size_t size, SymbolTable& out, Error& error, Demangler demangle);
// A manifest (format.hpp) to and from bytes. Any thread.
bool write_manifest(const SymbolTable& table, ByteBuffer& out);
bool read_manifest(const uint8_t* data, size_t size, SymbolTable& out, Error& error);
// Either of the above, told apart by the first bytes; an executable's symbols get the default filter. Any thread.
bool read_symbols(const uint8_t* data, size_t size, SymbolTable& out, Error& error, Demangler demangle);

} // namespace sonar::dump
