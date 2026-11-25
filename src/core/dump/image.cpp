// SPDX-License-Identifier: GPL-3.0-or-later
#include "dump/image.hpp"

#include <sonar/base/config.h>

#include <cstring>

#if defined(__ELF__) && __has_include(<link.h>)
#define SL_DUMP_ELF 1
#include <link.h>
#endif

namespace sonar::dump {
namespace {

#if defined(SL_DUMP_ELF)

// Any object of this image: the image whose loaded segments hold it is sonarlib's.
const int anchor = 0;

struct Search {
    uintptr_t anchor;
    ImageLayout* out;
    bool found;
};

void read_build_id(const dl_phdr_info& info, const ElfW(Phdr) & note, ImageLayout& out) {
    const auto* p = reinterpret_cast<const unsigned char*>(info.dlpi_addr + note.p_vaddr);
    size_t left = note.p_memsz;
    while (left >= 12) {
        uint32_t name_size, desc_size, type;
        std::memcpy(&name_size, p, 4);
        std::memcpy(&desc_size, p + 4, 4);
        std::memcpy(&type, p + 8, 4);
        const size_t name_padded = (size_t{name_size} + 3) & ~size_t{3};
        const size_t desc_padded = (size_t{desc_size} + 3) & ~size_t{3};
        if (name_padded > left - 12 || desc_padded > left - 12 - name_padded)
            return;
        if (type == NT_GNU_BUILD_ID && name_size == 4 && std::memcmp(p + 12, "GNU", 4) == 0 &&
            desc_size <= max_build_id) {
            std::memcpy(out.build_id, p + 12 + name_padded, desc_size);
            out.build_id_size = desc_size;
            return;
        }
        p += 12 + name_padded + desc_padded;
        left -= 12 + name_padded + desc_padded;
    }
}

int visit_object(dl_phdr_info* info, size_t, void* user) {
    Search& search = *static_cast<Search*>(user);
    bool holds_anchor = false;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
        const uintptr_t begin = info->dlpi_addr + ph.p_vaddr;
        if (ph.p_type == PT_LOAD && search.anchor >= begin && search.anchor - begin < ph.p_memsz)
            holds_anchor = true;
    }
    if (!holds_anchor)
        return 0;
    ImageLayout& out = *search.out;
    out = ImageLayout{};
    out.load_bias = info->dlpi_addr;
    bool first = true;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) & ph = info->dlpi_phdr[i];
        if (ph.p_type == PT_NOTE && out.build_id_size == 0)
            read_build_id(*info, ph, out);
        if (ph.p_type != PT_LOAD)
            continue;
        if (first || ph.p_vaddr < out.start)
            out.start = ph.p_vaddr;
        if (first || ph.p_vaddr + ph.p_memsz > out.end)
            out.end = ph.p_vaddr + ph.p_memsz;
        first = false;
        if ((ph.p_flags & PF_W) && ph.p_memsz && out.writable_count < max_writable_ranges)
            out.writable[out.writable_count++] = {ph.p_vaddr, ph.p_memsz};
        if (!(ph.p_flags & PF_X) && ph.p_filesz && out.data_count < max_writable_ranges)
            out.data[out.data_count++] = {ph.p_vaddr, ph.p_filesz};
        if (!(ph.p_flags & PF_X) && ph.p_memsz > ph.p_filesz && out.zero_data_count < max_writable_ranges)
            out.zero_data[out.zero_data_count++] = {ph.p_vaddr + ph.p_filesz, ph.p_memsz - ph.p_filesz};
    }
    search.found = true;
    return 1;
}

#endif

} // namespace

bool image_layout(ImageLayout& out) {
#if defined(SL_DUMP_ELF)
    Search search{reinterpret_cast<uintptr_t>(&anchor), &out, false};
    dl_iterate_phdr(visit_object, &search);
    return search.found;
#else
    (void)out;
    return false;
#endif
}

#if defined(SL_COMPILER_GCC) || defined(SL_COMPILER_CLANG)
__attribute__((no_sanitize("address", "thread")))
#endif
void raw_copy(void* dst, const void* src, size_t size) {
    // Byte by byte through volatile, so the compiler cannot turn the loop into a checked memcpy call.
    auto* d = static_cast<unsigned char*>(dst);
    const volatile unsigned char* s = static_cast<const unsigned char*>(src);
    for (size_t i = 0; i < size; ++i)
        d[i] = s[i];
}

} // namespace sonar::dump
