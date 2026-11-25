// SPDX-License-Identifier: GPL-3.0-or-later
// The symbol table of an ELF executable or shared library, 32- or 64-bit, little-endian. Read from the file's
// bytes, never from the host's own headers, so the reader works on any host.
#include "dump/symbols.hpp"

#include <sonar/base/endian.h>

#include <algorithm>
#include <cstring>

namespace sonar::dump {
namespace {

constexpr uint32_t pt_load = 1, pt_note = 4;
constexpr uint32_t pf_w = 2;
constexpr uint32_t sht_symtab = 2, sht_dynsym = 11;
constexpr uint64_t shf_write = 0x1, shf_alloc = 0x2, shf_execinstr = 0x4;
constexpr uint8_t stt_object = 1, stt_func = 2, stt_file = 4, stt_gnu_ifunc = 10;
constexpr uint32_t shn_undef = 0, shn_loreserve = 0xff00, shn_xindex = 0xffff;
constexpr uint32_t nt_gnu_build_id = 3;

// Bounds-checked fields of a file whose word size the header states.
class Reader {
  public:
    Reader(const uint8_t* data, size_t size, bool wide) : data_(data), size_(size), wide_(wide) {}

    bool has(uint64_t offset, uint64_t length) const { return offset <= size_ && length <= size_ - offset; }
    uint8_t u8(uint64_t at) const { return has(at, 1) ? data_[at] : 0; }
    uint16_t u16(uint64_t at) const { return has(at, 2) ? sl_load_le16(data_ + at) : 0; }
    uint32_t u32(uint64_t at) const { return has(at, 4) ? sl_load_le32(data_ + at) : 0; }
    uint64_t u64(uint64_t at) const { return has(at, 8) ? sl_load_le64(data_ + at) : 0; }
    // An address-sized field: 8 bytes in ELF64, 4 in ELF32.
    uint64_t word(uint64_t at) const { return wide_ ? u64(at) : u32(at); }
    const uint8_t* at(uint64_t offset) const { return data_ + offset; }
    bool wide() const { return wide_; }

  private:
    const uint8_t* data_;
    size_t size_;
    bool wide_;
};

struct Section {
    uint32_t type;
    uint64_t flags;
    uint64_t address;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint64_t entry_size;
};

Section section(const Reader& r, uint64_t at) {
    if (r.wide())
        return {r.u32(at + 4),  r.u64(at + 8),  r.u64(at + 16), r.u64(at + 24),
                r.u64(at + 32), r.u32(at + 40), r.u64(at + 56)};
    return {r.u32(at + 4),  r.u32(at + 8),  r.u32(at + 12), r.u32(at + 16),
            r.u32(at + 20), r.u32(at + 24), r.u32(at + 36)};
}

// A NUL-terminated name inside a string table section, or empty when it runs past the section.
std::string_view string_at(const Reader& r, const Section& strings, uint32_t offset) {
    if (offset >= strings.size || !r.has(strings.offset, strings.size))
        return {};
    const char* begin = reinterpret_cast<const char*>(r.at(strings.offset + offset));
    const void* end = std::memchr(begin, 0, static_cast<size_t>(strings.size - offset));
    return end ? std::string_view(begin, static_cast<size_t>(static_cast<const char*>(end) - begin))
               : std::string_view();
}

void read_build_id(const Reader& r, uint64_t offset, uint64_t size, SymbolTable& out) {
    if (!r.has(offset, size))
        return;
    while (size >= 12) {
        const uint32_t name_size = r.u32(offset), desc_size = r.u32(offset + 4), type = r.u32(offset + 8);
        const uint64_t name_padded = (uint64_t{name_size} + 3) & ~uint64_t{3};
        const uint64_t desc_padded = (uint64_t{desc_size} + 3) & ~uint64_t{3};
        if (name_padded > size - 12 || desc_padded > size - 12 - name_padded)
            return;
        if (type == nt_gnu_build_id && name_size == 4 && std::memcmp(r.at(offset + 12), "GNU", 4) == 0 &&
            desc_size <= max_build_id) {
            std::memcpy(out.build_id, r.at(offset + 12 + name_padded), desc_size);
            out.build_id_size = desc_size;
            return;
        }
        offset += 12 + name_padded + desc_padded;
        size -= 12 + name_padded + desc_padded;
    }
}

bool read_segments(const Reader& r, SymbolTable& out, Error& error) {
    const uint64_t phoff = r.word(r.wide() ? 32 : 28);
    const uint16_t phentsize = r.u16(r.wide() ? 54 : 42);
    const uint16_t phnum = r.u16(r.wide() ? 56 : 44);
    if (phnum == 0 || phentsize < (r.wide() ? 56 : 32) || !r.has(phoff, uint64_t{phnum} * phentsize)) {
        error.set("no program headers: not an executable or shared library");
        return false;
    }
    bool first = true;
    for (uint16_t i = 0; i < phnum; ++i) {
        const uint64_t at = phoff + uint64_t{i} * phentsize;
        const uint32_t type = r.u32(at);
        const uint32_t flags = r.wide() ? r.u32(at + 4) : r.u32(at + 24);
        const uint64_t offset = r.word(r.wide() ? at + 8 : at + 4);
        const uint64_t vaddr = r.word(r.wide() ? at + 16 : at + 8);
        const uint64_t filesz = r.word(r.wide() ? at + 32 : at + 16);
        const uint64_t memsz = r.word(r.wide() ? at + 40 : at + 20);
        if (type == pt_note && out.build_id_size == 0)
            read_build_id(r, offset, filesz, out);
        if (type != pt_load)
            continue;
        if (first || vaddr < out.image_start)
            out.image_start = vaddr;
        if (first || vaddr + memsz > out.image_end)
            out.image_end = vaddr + memsz;
        first = false;
        if ((flags & pf_w) && memsz && !out.writable_ranges.push_back({vaddr, memsz})) {
            error.set("out of memory");
            return false;
        }
    }
    return true;
}

} // namespace

bool read_elf_symbols(const uint8_t* data, size_t size, SymbolTable& out, Error& error, Demangler demangle) {
    if (size < 52 || std::memcmp(data,
                                 "\x7f"
                                 "ELF",
                                 4) != 0) {
        error.set("not an ELF file");
        return false;
    }
    if (data[4] != 1 && data[4] != 2) {
        error.set("ELF class %u is unknown", data[4]);
        return false;
    }
    if (data[5] != 1) {
        error.set("big-endian ELF files are not read");
        return false;
    }
    const Reader r(data, size, data[4] == 2);
    out = SymbolTable();
    out.format = ImageFormat::elf;
    out.pointer_size = r.wide() ? 8 : 4;
    if (!read_segments(r, out, error))
        return false;

    const uint64_t shoff = r.word(r.wide() ? 40 : 32);
    const uint16_t shentsize = r.u16(r.wide() ? 58 : 46);
    uint64_t shnum = r.u16(r.wide() ? 60 : 48);
    if (shoff == 0 || shentsize < (r.wide() ? 64 : 40)) {
        error.set("no section headers");
        return false;
    }
    if (shnum == 0) // more sections than the header's field holds: the first section header states the count
        shnum = section(r, shoff).size;
    if (!r.has(shoff, shnum * shentsize)) {
        error.set("section headers run past the end of the file");
        return false;
    }
    auto section_at = [&](uint64_t index) { return section(r, shoff + index * shentsize); };

    uint64_t symtab_index = 0;
    for (uint64_t i = 1; i < shnum && !symtab_index; ++i)
        if (section_at(i).type == sht_symtab)
            symtab_index = i;
    for (uint64_t i = 1; i < shnum && !symtab_index; ++i)
        if (section_at(i).type == sht_dynsym)
            symtab_index = i;
    if (!symtab_index) {
        error.set("no symbol table: the executable was stripped");
        return false;
    }
    const Section symtab = section_at(symtab_index);
    const uint64_t entry = r.wide() ? 24 : 16;
    if (symtab.link >= shnum || !r.has(symtab.offset, symtab.size) || symtab.entry_size < entry) {
        error.set("the symbol table is damaged");
        return false;
    }
    const Section strings = section_at(symtab.link);

    String demangled;
    std::string_view file;
    Vector<std::string_view> files; // each object's, to find the names two share
    const uint64_t count = symtab.size / symtab.entry_size;
    for (uint64_t i = 1; i < count; ++i) {
        const uint64_t at = symtab.offset + i * symtab.entry_size;
        const uint32_t name_offset = r.u32(at);
        const uint8_t info = r.u8(r.wide() ? at + 4 : at + 12);
        const uint32_t shndx = r.u16(r.wide() ? at + 6 : at + 14);
        const uint64_t value = r.word(r.wide() ? at + 8 : at + 4);
        const uint64_t sym_size = r.word(r.wide() ? at + 16 : at + 8);
        const uint8_t type = info & 0xf;
        const bool local = (info >> 4) == 0;
        const std::string_view name = string_at(r, strings, name_offset);
        if (type == stt_file) {
            file = name;
            if (!name.empty() && !files.push_back(name)) {
                error.set("out of memory");
                return false;
            }
            continue;
        }
        if ((type != stt_object && type != stt_func && type != stt_gnu_ifunc) || name.empty())
            continue;
        if (shndx == shn_undef || (shndx >= shn_loreserve && shndx != shn_xindex))
            continue;
        SymbolKind kind = SymbolKind::readonly;
        if (shndx == shn_xindex) {
            kind = type == stt_object ? SymbolKind::data : SymbolKind::function;
        } else {
            if (shndx >= shnum)
                continue;
            const Section holder = section_at(shndx);
            if (!(holder.flags & shf_alloc))
                continue;
            if (holder.flags & shf_execinstr)
                kind = SymbolKind::function;
            else if (holder.flags & shf_write)
                kind = SymbolKind::data;
        }
        if (type != stt_object && kind == SymbolKind::data)
            kind = SymbolKind::function;
        if (!out.add(name, local ? file : std::string_view(), value, sym_size, kind, local ? symbol_local : 0)) {
            error.set("out of memory");
            return false;
        }
        if (demangle && name.size() > 2 && name[0] == '_' && name[1] == 'Z' &&
            demangle(out.string(out.symbols.back().name).data(), demangled) && demangled.view() != name) {
            const uint32_t display = out.add_string(demangled.view());
            if (display == UINT32_MAX) {
                error.set("out of memory");
                return false;
            }
            out.symbols.back().display = display;
        }
    }
    std::sort(files.begin(), files.end());
    for (size_t i = 1; i < files.size(); ++i) {
        if (files[i] != files[i - 1] || (i >= 2 && files[i - 1] == files[i - 2]))
            continue;
        const uint32_t name = out.add_string(files[i]);
        if (name == UINT32_MAX || !out.shared_files.push_back(SharedFile{name, false})) {
            error.set("out of memory");
            return false;
        }
    }
    out.finish();
    return true;
}

} // namespace sonar::dump
