// SPDX-License-Identifier: GPL-3.0-or-later
#include "log/crash.hpp"

#include "runtime/settings.hpp"

#include <sonar/sonar.h>
#include <sonar/base/config.h>

#include <cstring>
#include <string_view>

#if defined(SL_PLATFORM_CONSOLE)

namespace sonar {

bool crash_install(const CrashInfo*) { return false; }
void crash_uninstall() {}
void crash_thread_begin() {}
void crash_thread_end() {}

} // namespace sonar

#else

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// dbghelp.h needs windows.h first.
#include <dbghelp.h>
#include <signal.h>
#ifdef exception_code
#undef exception_code
#endif
#else
#include <cerrno>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define SL_CRASH_HAS_BACKTRACE 1
#endif
// On Linux with glibc the stack names the executable's functions from its own symbol table and steps out of a pc
// without code: both lean on glibc's unwinder and on the line backtrace_symbols_fd writes.
#if defined(SL_PLATFORM_LINUX) && defined(__GLIBC__) && defined(SL_CRASH_HAS_BACKTRACE) && __has_include(<link.h>) &&  \
    __has_include(<sys/auxv.h>)
#include <elf.h>
#include <fcntl.h>
#include <limits>
#include <link.h>
#include <sys/auxv.h>
#include <sys/stat.h>
#include <ucontext.h>
#define SL_CRASH_LINUX_STACK 1
#endif
#endif
#ifndef SL_CRASH_LINUX_STACK
#define SL_CRASH_LINUX_STACK 0
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SL_CRASH_SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || __has_feature(memory_sanitizer)
#define SL_CRASH_SANITIZED 1
#endif
#endif
#ifndef SL_CRASH_SANITIZED
#define SL_CRASH_SANITIZED 0
#endif

namespace sonar {

namespace {

#if !defined(SL_PLATFORM_WINDOWS)
// Room for the handler, the report writer and backtrace_symbols_fd; sanitizer runtimes add their own frames.
constexpr size_t alt_stack_size = SL_CRASH_SANITIZED ? size_t{256} << 10 : size_t{64} << 10;
#endif
constexpr int max_frames = 64;

// Formats into a small buffer and writes it out when full, so a report needs no heap and few writes.
class ReportWriter {
  public:
    explicit ReportWriter(NativeFile out) : out_(out) {}
    ~ReportWriter() { flush(); }
    ReportWriter(const ReportWriter&) = delete;
    ReportWriter& operator=(const ReportWriter&) = delete;

    void put(std::string_view text) {
        if (!text.empty())
            last_ = text.back();
        while (!text.empty()) {
            if (used_ == sizeof buffer_)
                flush();
            const size_t n = text.size() < sizeof buffer_ - used_ ? text.size() : sizeof buffer_ - used_;
            std::memcpy(buffer_ + used_, text.data(), n);
            used_ += n;
            text.remove_prefix(n);
        }
    }
    void put_dec(uint64_t value) {
        char digits[20];
        size_t n = 0;
        do {
            digits[sizeof digits - ++n] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value);
        put({digits + sizeof digits - n, n});
    }
    void put_hex(uint64_t value) {
        char digits[18];
        size_t n = 0;
        do {
            digits[sizeof digits - ++n] = "0123456789abcdef"[value & 15];
            value >>= 4;
        } while (value);
        digits[sizeof digits - ++n] = 'x';
        digits[sizeof digits - ++n] = '0';
        put({digits + sizeof digits - n, n});
    }
    void put_or(const char* text, std::string_view fallback) {
        put(text && text[0] ? std::string_view(text) : fallback);
    }
    void flush() {
        if (used_)
            (void)native_write(out_, buffer_, used_);
        used_ = 0;
    }
    NativeFile out() const { return out_; }
    char last() const { return last_; }

  private:
    NativeFile out_;
    size_t used_ = 0;
    char last_ = '\n';
    char buffer_[512];
};

const char* signal_name(int signal) {
    switch (signal) {
    case SIGSEGV: return "SIGSEGV (invalid memory access)";
#ifdef SIGBUS
    case SIGBUS: return "SIGBUS (bus error)";
#endif
    case SIGILL: return "SIGILL (illegal instruction)";
    case SIGFPE: return "SIGFPE (arithmetic error)";
    case SIGABRT: return "SIGABRT (abort)";
    default: return "signal";
    }
}

#if defined(SL_PLATFORM_WINDOWS)

const char* exception_name(uint32_t code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_INT_OVERFLOW: return "integer overflow";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_IN_PAGE_ERROR: return "in-page error";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "misaligned access";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_BREAKPOINT: return "breakpoint";
    case 0xC0000374u: return "heap corruption";
    case 0xE06D7363u: return "unhandled C++ exception";
    default: return "exception";
    }
}

// Walks the faulting thread's stack from its saved context. dbghelp is single-threaded; only the report writer
// uses it.
void write_stack(ReportWriter& w, const CrashCause& cause) {
    const auto* pointers = static_cast<const EXCEPTION_POINTERS*>(cause.platform);
    if (!pointers || !pointers->ContextRecord) {
        w.put("  (no context)\n");
        return;
    }
    CONTEXT context = *pointers->ContextRecord;
    STACKFRAME64 frame{};
    DWORD machine = 0;
#if defined(_M_X64) || defined(__x86_64__)
    machine = IMAGE_FILE_MACHINE_AMD64;
    frame.AddrPC.Offset = context.Rip;
    frame.AddrFrame.Offset = context.Rbp;
    frame.AddrStack.Offset = context.Rsp;
#elif defined(_M_ARM64) || defined(__aarch64__)
    machine = IMAGE_FILE_MACHINE_ARM64;
    frame.AddrPC.Offset = context.Pc;
    frame.AddrFrame.Offset = context.Fp;
    frame.AddrStack.Offset = context.Sp;
#elif defined(_M_IX86) || defined(__i386__)
    machine = IMAGE_FILE_MACHINE_I386;
    frame.AddrPC.Offset = context.Eip;
    frame.AddrFrame.Offset = context.Ebp;
    frame.AddrStack.Offset = context.Esp;
#else
    w.put("  (unsupported architecture)\n");
    return;
#endif
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Mode = AddrModeFlat;

    HANDLE process = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    const bool symbols = SymInitialize(process, nullptr, TRUE) != FALSE;
    for (int i = 0; i < max_frames; ++i) {
        // The thread handle matters only for x86 frames; the context carries what the walk needs.
        if (!StackWalk64(machine, process, GetCurrentThread(), &frame, &context, nullptr, SymFunctionTableAccess64,
                         SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0)
            break;
        w.put("  #");
        w.put_dec(static_cast<uint64_t>(i));
        w.put(" ");
        w.put_hex(frame.AddrPC.Offset);
        if (symbols) {
            IMAGEHLP_MODULE64 module{};
            module.SizeOfStruct = sizeof module;
            if (SymGetModuleInfo64(process, frame.AddrPC.Offset, &module)) {
                w.put(" ");
                w.put(module.ModuleName);
            }
            alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 256];
            auto* symbol = reinterpret_cast<SYMBOL_INFO*>(storage);
            std::memset(storage, 0, sizeof storage);
            symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
            symbol->MaxNameLen = 256;
            DWORD64 displacement = 0;
            if (SymFromAddr(process, frame.AddrPC.Offset, &displacement, symbol)) {
                w.put("!");
                w.put(symbol->Name);
                w.put("+");
                w.put_hex(displacement);
            }
            IMAGEHLP_LINE64 line{};
            line.SizeOfStruct = sizeof line;
            DWORD line_displacement = 0;
            if (SymGetLineFromAddr64(process, frame.AddrPC.Offset, &line_displacement, &line) && line.FileName) {
                w.put(" (");
                w.put(line.FileName);
                w.put(":");
                w.put_dec(line.LineNumber);
                w.put(")");
            }
        }
        w.put("\n");
    }
    if (symbols)
        SymCleanup(process);
}

#elif SL_CRASH_LINUX_STACK

// The ELF structures of the process's own class, 32 or 64 bits.
using ElfHeader = ElfW(Ehdr);
using ProgramHeader = ElfW(Phdr);
using SectionHeader = ElfW(Shdr);
using ElfSymbol = ElfW(Sym);

// A part of a file, mapped to read.
class FileView {
  public:
    FileView() = default;
    ~FileView() { reset(); }
    FileView(const FileView&) = delete;
    FileView& operator=(const FileView&) = delete;

    // Maps `size` bytes at `offset` of a file of `file_size` bytes. False when the file does not hold them all or
    // the host refuses.
    bool map(int fd, uint64_t file_size, uint64_t offset, uint64_t size) {
        reset();
        const uint64_t page = getauxval(AT_PAGESZ);
        if (!page || !size || offset > file_size || size > file_size - offset)
            return false;
        const uint64_t lead = offset % page;
        if (size > SIZE_MAX - lead || offset - lead > static_cast<uint64_t>(std::numeric_limits<off_t>::max()))
            return false;
        void* base = mmap(nullptr, static_cast<size_t>(size + lead), PROT_READ, MAP_PRIVATE, fd,
                          static_cast<off_t>(offset - lead));
        if (base == MAP_FAILED)
            return false;
        base_ = base;
        mapped_ = static_cast<size_t>(size + lead);
        data_ = static_cast<const unsigned char*>(base) + lead;
        size_ = static_cast<size_t>(size);
        return true;
    }
    void reset() {
        if (base_)
            munmap(base_, mapped_);
        base_ = nullptr;
        data_ = nullptr;
        size_ = 0;
    }
    const unsigned char* data() const { return data_; }
    size_t size() const { return size_; }
    // The part as an array of T; null when nothing is mapped or the part is not aligned for T.
    template <class T>
    const T* as() const {
        return reinterpret_cast<uintptr_t>(data_) % alignof(T) == 0 ? reinterpret_cast<const T*>(data_) : nullptr;
    }

  private:
    void* base_ = nullptr;
    size_t mapped_ = 0;
    const unsigned char* data_ = nullptr;
    size_t size_ = 0;
};

// The main executable's functions by address, from the symbol table (.symtab) of /proc/self/exe. It holds static
// functions too; the dynamic symbols backtrace_symbols_fd reads hold only what the executable exports. The table
// and its strings stay mapped while this lives. Async-signal-safe: open, fstat, mmap and getauxval, nothing kept
// between reports.
class ExeSymbols {
  public:
    ExeSymbols() {
        const auto* headers = reinterpret_cast<const ProgramHeader*>(getauxval(AT_PHDR));
        const size_t count = getauxval(AT_PHNUM);
        if (!headers || !count || getauxval(AT_PHENT) != sizeof(ProgramHeader))
            return;
        const int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            return;
        if (load(fd, headers, count)) {
            headers_ = headers;
            header_count_ = count;
        }
        close(fd);
    }

    // The function that holds `address`: its name as the table has it, and where it starts. False for an address
    // outside the executable or in none of the table's functions, and always for an executable without the table.
    bool find(uintptr_t address, std::string_view& name, uintptr_t& start) const {
        const uintptr_t value = address - bias_;
        bool loaded = false;
        for (size_t i = 0; i < header_count_ && !loaded; ++i) {
            const ProgramHeader& header = headers_[i];
            loaded = header.p_type == PT_LOAD && value >= header.p_vaddr && value - header.p_vaddr < header.p_memsz;
        }
        if (!loaded)
            return false;
        // The function whose size holds the address, the one that starts last where several do; without one, the
        // function that starts nearest below the address where it has no size, as hand-written assembly may leave
        // it: it reaches to the next. One pass for each frame: a report has few frames.
        const auto* symbols = symbols_.as<ElfSymbol>();
        const ElfSymbol* holder = nullptr;
        const ElfSymbol* nearest = nullptr;
        for (size_t i = 0; i < symbol_count_; ++i) {
            const ElfSymbol& symbol = symbols[i];
            // The low four bits of st_info are the type in both ELF classes.
            if ((symbol.st_info & 15) != STT_FUNC || symbol.st_shndx == SHN_UNDEF || symbol.st_value > value)
                continue;
            if (!nearest || symbol.st_value > nearest->st_value)
                nearest = &symbol;
            if (value - symbol.st_value < symbol.st_size && (!holder || symbol.st_value > holder->st_value))
                holder = &symbol;
        }
        const ElfSymbol* best = holder ? holder : nearest && !nearest->st_size ? nearest : nullptr;
        if (!best || best->st_name >= strings_.size())
            return false;
        const char* text = reinterpret_cast<const char*>(strings_.data()) + best->st_name;
        const auto* end = static_cast<const char*>(std::memchr(text, 0, strings_.size() - best->st_name));
        if (!end || end == text)
            return false;
        name = {text, static_cast<size_t>(end - text)};
        start = bias_ + best->st_value;
        return true;
    }

  private:
    // The class those structures are of.
    static constexpr unsigned char native_class = sizeof(ElfW(Addr)) == 8 ? ELFCLASS64 : ELFCLASS32;

    bool load(int fd, const ProgramHeader* headers, size_t count) {
        struct stat status{};
        if (fstat(fd, &status) != 0 || status.st_size <= 0)
            return false;
        const auto file_size = static_cast<uint64_t>(status.st_size);
        FileView view;
        if (!view.map(fd, file_size, 0, sizeof(ElfHeader)))
            return false;
        const ElfHeader elf = *view.as<ElfHeader>();
        if (std::memcmp(elf.e_ident, ELFMAG, SELFMAG) != 0 || elf.e_ident[EI_CLASS] != native_class ||
            elf.e_phentsize != sizeof(ProgramHeader) || elf.e_phnum != count ||
            elf.e_shentsize != sizeof(SectionHeader) || !elf.e_shnum)
            return false;
        // The file is the program in memory only when its program headers are the loaded ones. They are not when
        // the dynamic loader was run on the executable by hand: /proc/self/exe is then the loader.
        const size_t headers_size = count * sizeof(ProgramHeader);
        if (!view.map(fd, file_size, elf.e_phoff, headers_size) || std::memcmp(view.data(), headers, headers_size) != 0)
            return false;

        // The load bias, what the file's addresses are moved by in memory: where the program headers are against
        // where the file says they go, by PT_PHDR or, in an executable without one, by the segment that holds them.
        const auto at = reinterpret_cast<uintptr_t>(headers);
        bool biased = false;
        for (size_t i = 0; i < count && !biased; ++i) {
            if (headers[i].p_type == PT_PHDR) {
                bias_ = at - headers[i].p_vaddr;
                biased = true;
            }
        }
        for (size_t i = 0; i < count && !biased; ++i) {
            const ProgramHeader& header = headers[i];
            if (header.p_type == PT_LOAD && elf.e_phoff >= header.p_offset &&
                elf.e_phoff - header.p_offset < header.p_filesz) {
                bias_ = at - (header.p_vaddr + (elf.e_phoff - header.p_offset));
                biased = true;
            }
        }
        if (!biased)
            return false;

        if (!view.map(fd, file_size, elf.e_shoff, uint64_t{elf.e_shnum} * sizeof(SectionHeader)))
            return false;
        const auto* sections = view.as<SectionHeader>();
        for (size_t i = 0; sections && i < elf.e_shnum; ++i) {
            const SectionHeader& table = sections[i];
            if (table.sh_type != SHT_SYMTAB)
                continue;
            if (table.sh_entsize != sizeof(ElfSymbol) || table.sh_link >= elf.e_shnum)
                return false;
            const SectionHeader& text = sections[table.sh_link];
            if (!symbols_.map(fd, file_size, table.sh_offset, table.sh_size) || !symbols_.as<ElfSymbol>() ||
                !strings_.map(fd, file_size, text.sh_offset, text.sh_size))
                return false;
            symbol_count_ = symbols_.size() / sizeof(ElfSymbol);
            return true;
        }
        return false;
    }

    // The loaded executable's program headers; none without a symbol table to look in.
    const ProgramHeader* headers_ = nullptr;
    size_t header_count_ = 0;
    uintptr_t bias_ = 0;
    FileView symbols_;
    FileView strings_;
    size_t symbol_count_ = 0;
};

enum class Mapped { no, yes, unknown };

// Whether the `size` bytes at `address` lie in one mapping of the process that has `permission` ('r', 'w' or 'x'),
// from /proc/self/maps as it is now, so a library loaded after start-up counts. Unknown when the file cannot be read.
Mapped mapped(uintptr_t address, size_t size, char permission) {
    const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return Mapped::unknown;
    // A line is "start-end rwxp ...", the addresses in hex. It may be longer than the buffer: only its start counts.
    Mapped result = Mapped::unknown;
    char buffer[512];
    uintptr_t range[2] = {0, 0};
    int field = 0; // 0 and 1 the addresses, 2 the permissions, 3 the rest of the line
    bool permitted = false;
    bool any = false;
    for (;;) {
        const ssize_t got = read(fd, buffer, sizeof buffer);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0) {
            // "No" takes every line: the read ended at the end of the file, after whole lines.
            if (got == 0 && any && field == 0)
                result = Mapped::no;
            break;
        }
        for (ssize_t i = 0; i < got && result != Mapped::yes; ++i) {
            const char c = buffer[i];
            if (c == '\n') {
                range[0] = range[1] = 0;
                field = 0;
                permitted = false;
            } else if (field < 2) {
                const bool digit = c >= '0' && c <= '9';
                if (digit || (c >= 'a' && c <= 'f'))
                    range[field] = range[field] << 4 | static_cast<uintptr_t>(digit ? c - '0' : c - 'a' + 10);
                else
                    ++field;
            } else if (field == 2) {
                if (c == permission)
                    permitted = true;
                if (c != ' ')
                    continue;
                field = 3;
                any = true;
                if (permitted && address >= range[0] && address < range[1] && range[1] - address >= size)
                    result = Mapped::yes;
            }
        }
        if (result == Mapped::yes)
            break;
    }
    close(fd);
    return result;
}

// The crashed thread's pc and sp in the handler's context, and the caller's after a call to an address without code:
// on x86 the call pushed its return address, on AArch64 it left it in x30 and the stack as it was.
struct Registers {
    uintptr_t pc;
    uintptr_t sp;
};
#if (defined(__x86_64__) && defined(__LP64__)) || defined(__i386__)
#define SL_CRASH_HAS_REGISTERS 1
#if defined(__x86_64__)
constexpr int pc_register = REG_RIP;
constexpr int sp_register = REG_RSP;
#else
constexpr int pc_register = REG_EIP;
constexpr int sp_register = REG_ESP;
#endif

Registers registers(const ucontext_t& context) {
    return {static_cast<uintptr_t>(context.uc_mcontext.gregs[pc_register]),
            static_cast<uintptr_t>(context.uc_mcontext.gregs[sp_register])};
}

void set_registers(ucontext_t& context, Registers to) {
    context.uc_mcontext.gregs[pc_register] = static_cast<greg_t>(to.pc);
    context.uc_mcontext.gregs[sp_register] = static_cast<greg_t>(to.sp);
}

// The word is another frame's, which a sanitizer may hold poisoned; the maps said it can be read.
#if defined(SL_COMPILER_GCC) || defined(SL_COMPILER_CLANG)
__attribute__((no_sanitize("address", "thread")))
#endif
uintptr_t stack_word(uintptr_t at) {
    return *reinterpret_cast<const volatile uintptr_t*>(at);
}

bool caller_registers(const ucontext_t& context, Registers& caller) {
    const uintptr_t sp = registers(context).sp;
    if (sp % sizeof(uintptr_t) != 0 || mapped(sp, sizeof(uintptr_t), 'r') != Mapped::yes)
        return false;
    caller = {stack_word(sp), sp + sizeof(uintptr_t)};
    return true;
}
#elif defined(__aarch64__)
#define SL_CRASH_HAS_REGISTERS 1
Registers registers(const ucontext_t& context) {
    return {static_cast<uintptr_t>(context.uc_mcontext.pc), static_cast<uintptr_t>(context.uc_mcontext.sp)};
}

void set_registers(ucontext_t& context, Registers to) {
    context.uc_mcontext.pc = to.pc;
    context.uc_mcontext.sp = to.sp;
}

bool caller_registers(const ucontext_t& context, Registers& caller) {
    caller = {static_cast<uintptr_t>(context.uc_mcontext.regs[30]), static_cast<uintptr_t>(context.uc_mcontext.sp)};
    return true;
}
#else
#define SL_CRASH_HAS_REGISTERS 0
#endif

// One frame's line as backtrace_symbols_fd writes it for a function it knows, "path(name+0xoffset) [0xaddress]",
// when the executable's symbol table names the frame, and backtrace_symbols_fd's own line otherwise: a frame in
// another module, or an executable without the table. The name is as the table has it, so C++ names are mangled.
// A frame returned to is looked up one byte earlier, since a call that never returns can end its function; the
// address and the offset written are the frame's own.
void put_frame(ReportWriter& w, const ExeSymbols& exe, void* frame, bool returned_to) {
    const auto address = reinterpret_cast<uintptr_t>(frame);
    std::string_view name;
    uintptr_t start = 0;
    if (!exe.find(returned_to && address ? address - 1 : address, name, start)) {
        w.flush();
        backtrace_symbols_fd(&frame, 1, static_cast<int>(w.out()));
        return;
    }
    // What backtrace_symbols_fd calls the executable: the name the program was run by.
    w.put_or(program_invocation_name, "");
    w.put("(");
    w.put(name);
    w.put("+");
    w.put_hex(address - start);
    w.put(") [");
    w.put_hex(address);
    w.put("]\n");
}

// The line for a pc that lies in no executable mapping, in a frame's shape so that a reader of frames reads on.
void put_no_code(ReportWriter& w, uintptr_t pc, bool stepped) {
    w.put("(no code at this address: it was called or jumped to through a bad pointer; ");
    w.put(stepped ? "the frames from its return address follow" : "no return address was found");
    w.put(") [");
    w.put_hex(pc);
    w.put("]\n");
}

void write_stack(ReportWriter& w, const CrashCause& cause) {
    void* frames[max_frames];
    bool has_pc = false;
    bool no_code = false;
    bool stepped = false;
    Registers fault{};
    Registers caller{};
    auto* context = static_cast<ucontext_t*>(cause.platform);
#if SL_CRASH_HAS_REGISTERS
    // After a call or a jump through a null or wild pointer the pc has no code, so no unwind information, and the
    // unwinder would end at the signal frame. It starts from the caller instead: the context it reads is the one the
    // handler got, moved to the caller for the walk only, since the handler returns into the fault with it.
    if (context) {
        has_pc = true;
        fault = registers(*context);
        no_code = mapped(fault.pc, 1, 'x') == Mapped::no;
        stepped = no_code && caller_registers(*context, caller) && mapped(caller.pc, 1, 'x') == Mapped::yes;
        if (stepped)
            set_registers(*context, caller);
    }
#endif
    // glibc's unwinder steps through the signal frame, so the crashed thread's frames follow the handler's own.
    const int count = backtrace(frames, max_frames);
#if SL_CRASH_HAS_REGISTERS
    if (stepped)
        set_registers(*context, fault);
#else
    (void)context;
#endif

    // The frame the signal came in: the faulting pc, looked up as it is, or the caller stepped out to. Every other
    // frame is an address returned to.
    const uintptr_t first = stepped ? caller.pc : fault.pc;
    int at = count > 0 ? count : 0;
    for (int i = 0; has_pc && i < count; ++i) {
        if (reinterpret_cast<uintptr_t>(frames[i]) == first) {
            at = i;
            break;
        }
    }
    const ExeSymbols exe;
    for (int i = 0; i < count; ++i) {
        if (i == at && no_code) {
            put_no_code(w, fault.pc, stepped);
            // The unwinder's own frame for the pc would say it again.
            if (!stepped)
                continue;
        }
        put_frame(w, exe, frames[i], i != at || stepped);
    }
    if (no_code && at >= count) {
        // The unwinder did not reach the crashed thread's frames.
        put_no_code(w, fault.pc, stepped);
        if (stepped)
            put_frame(w, exe, reinterpret_cast<void*>(caller.pc), true);
    } else if (count <= 0) {
        w.put("  (empty)\n");
    }
}

#else

void write_stack(ReportWriter& w, const CrashCause&) {
#if SL_CRASH_HAS_BACKTRACE
    // glibc's unwinder steps through the signal frame, so the faulting code follows the handler's own frames.
    void* frames[max_frames];
    const int count = backtrace(frames, max_frames);
    w.flush();
    if (count > 0)
        backtrace_symbols_fd(frames, count, static_cast<int>(w.out()));
    else
        w.put("  (empty)\n");
#else
    w.put("  (no backtrace on this host)\n");
#endif
}

#endif

} // namespace

// sl_crash_info.write.
void hook_write(void* writer, const char* text) {
    if (writer && text)
        static_cast<ReportWriter*>(writer)->put(text);
}

void write_crash_report(NativeFile out, const CrashCause& cause, const CrashInfo& info) {
    ReportWriter w(out);
    w.put("sonarlib crash report\n\ncause: ");
    if (cause.signal) {
        w.put(signal_name(cause.signal));
        w.put(", signal ");
        w.put_dec(static_cast<uint64_t>(cause.signal));
    }
#if defined(SL_PLATFORM_WINDOWS)
    if (cause.exception_code) {
        if (cause.signal)
            w.put(", ");
        w.put(exception_name(cause.exception_code));
        w.put(" ");
        w.put_hex(cause.exception_code);
    }
#endif
    if (cause.address) {
        w.put(", address ");
        w.put_hex(reinterpret_cast<uintptr_t>(cause.address));
    }
    w.put("\napp: ");
    w.put_or(info.app, "unknown");
    w.put("\nport version: ");
    w.put_or(info.port_version, "unknown");
    w.put("\npackage version: ");
    w.put_or(info.package_version, "unknown");
    w.put("\nsonarlib version: ");
    w.put(SL_VERSION_STRING);
    w.put("\nprocess: ");
    w.put_dec(current_process_id());
    char time[24];
    const size_t time_size = format_utc(utc_now(), false, time);
    w.put("\ntime: ");
    w.put({time, time_size});
    w.put(" UTC\nlog file: ");
    const bool paths = info.has_paths.load(std::memory_order_acquire);
    w.put_or(paths ? info.log_path : nullptr, "none");
#if defined(SL_PLATFORM_WINDOWS)
    w.put("\nminidump: ");
    w.put_or(paths ? info.dump_path : nullptr, "none");
#endif

    w.put("\n\nstack:\n");
    write_stack(w, cause);

    w.put("\nlog tail:\n");
    bool any = false;
    if (info.tail)
        info.tail->for_each(0, [&](const char* line, size_t size) {
            w.put({line, size});
            any = true;
        });
    if (!any)
        w.put("(empty)\n");

    w.put("\nsettings in effect:\n");
    const std::string_view settings = settings_snapshot();
    w.put(settings.empty() ? std::string_view("(none registered)\n") : settings);

    if (info.hook) {
        w.put("\nport:\n");
        // Written out first: a crash in the hook keeps the report so far.
        w.flush();
        sl_crash_info view{};
        view.cause = "unknown";
        if (cause.signal)
            view.cause = signal_name(cause.signal);
#if defined(SL_PLATFORM_WINDOWS)
        if (cause.exception_code)
            view.cause = exception_name(cause.exception_code);
#endif
        view.address = cause.address;
        view.log_path = paths && info.log_path[0] ? info.log_path : nullptr;
        view.write = hook_write;
        view.writer = &w;
        info.hook(info.hook_user, &view);
        if (w.last() != '\n')
            w.put("\n");
    }
}

#if defined(SL_PLATFORM_WINDOWS)

namespace {

// Stack the filter keeps in reserve on each thread, so a stack overflow still has room to start the writer.
constexpr ULONG stack_guarantee = 64 << 10;

using SignalHandler = void(__cdecl*)(int);

struct WindowsState {
    std::atomic<const CrashInfo*> info{nullptr};
    std::atomic<bool> reporting{false};
    bool installed = false;
    LPTOP_LEVEL_EXCEPTION_FILTER previous_filter = nullptr;
    SignalHandler previous_abort = SIG_DFL;
};
WindowsState windows;

struct Job {
    const CrashInfo* info;
    CrashCause cause;
    EXCEPTION_POINTERS* pointers;
    DWORD thread_id;
};

void write_minidump(const Job& job, const char* path) {
    const NativeFile file = native_open(path, false);
    if (file == no_file)
        return;
    MINIDUMP_EXCEPTION_INFORMATION exception{};
    exception.ThreadId = job.thread_id;
    exception.ExceptionPointers = job.pointers;
    exception.ClientPointers = FALSE;
    const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                                 MiniDumpWithUnloadedModules);
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), reinterpret_cast<HANDLE>(file), type, &exception,
                      nullptr, nullptr);
    native_close(file);
}

DWORD WINAPI writer_main(LPVOID param) {
    const Job& job = *static_cast<const Job*>(param);
    const CrashInfo& info = *job.info;
    if (info.file)
        info.file->crash_flush();
    const bool paths = info.has_paths.load(std::memory_order_acquire) && info.report_path[0];
    NativeFile out = paths ? native_open(info.report_path, false) : no_file;
    const bool to_file = out != no_file;
    if (!to_file)
        out = native_stderr();
    write_crash_report(out, job.cause, info);
    if (to_file)
        native_close(out);
    if (paths && info.dump_path[0])
        write_minidump(job, info.dump_path);
    if (to_file) {
        ReportWriter w(native_stderr());
        w.put("sonarlib: crashed; report written to ");
        w.put(info.report_path);
        w.put("\n");
    }
    return 0;
}

// Writes the report from a new thread: the crashed one may have no stack left, and dbghelp walks a thread best
// from outside it.
void report(EXCEPTION_POINTERS* pointers, int signal) {
    const CrashInfo* info = windows.info.load(std::memory_order_acquire);
    if (!info || windows.reporting.exchange(true))
        return;
    Job job{info, {}, pointers, GetCurrentThreadId()};
    job.cause.signal = signal;
    job.cause.platform = pointers;
    if (const EXCEPTION_RECORD* record = pointers ? pointers->ExceptionRecord : nullptr) {
        if (!signal)
            job.cause.exception_code = static_cast<uint32_t>(record->ExceptionCode);
        job.cause.address = record->ExceptionAddress;
        if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
            record->NumberParameters >= 2)
            job.cause.address = reinterpret_cast<const void*>(record->ExceptionInformation[1]);
    }
    HANDLE writer = CreateThread(nullptr, 256 << 10, writer_main, &job, 0, nullptr);
    if (writer) {
        WaitForSingleObject(writer, INFINITE);
        CloseHandle(writer);
    } else {
        writer_main(&job);
    }
}

LONG WINAPI exception_filter(EXCEPTION_POINTERS* pointers) {
    report(pointers, 0);
    if (windows.previous_filter)
        return windows.previous_filter(pointers);
    return EXCEPTION_CONTINUE_SEARCH;
}

// abort() raises SIGABRT without an exception, so the context is the handler's own.
void __cdecl abort_handler(int signal) {
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD record{};
    record.ExceptionCode = 0x40000015u; // STATUS_FATAL_APP_EXIT, what abort() reports
#if defined(_M_X64) || defined(__x86_64__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Rip);
#elif defined(_M_ARM64) || defined(__aarch64__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Pc);
#elif defined(_M_IX86) || defined(__i386__)
    record.ExceptionAddress = reinterpret_cast<PVOID>(context.Eip);
#endif
    EXCEPTION_POINTERS pointers{&record, &context};
    report(&pointers, signal);
    // The CRT resets SIGABRT to SIG_DFL before calling a handler; abort() ends the process when this returns.
    const SignalHandler previous = windows.previous_abort;
    if (previous != SIG_DFL && previous != SIG_IGN && previous != SIG_ERR)
        previous(signal);
}

} // namespace

bool crash_install(const CrashInfo* info) {
    if (windows.installed)
        return true;
    windows.reporting.store(false);
    windows.info.store(info, std::memory_order_release);
    ULONG guarantee = stack_guarantee;
    SetThreadStackGuarantee(&guarantee);
    windows.previous_filter = SetUnhandledExceptionFilter(exception_filter);
    windows.previous_abort = signal(SIGABRT, abort_handler);
    windows.installed = true;
    return true;
}

void crash_uninstall() {
    if (!windows.installed)
        return;
    // Put back only what is still ours.
    const LPTOP_LEVEL_EXCEPTION_FILTER current = SetUnhandledExceptionFilter(windows.previous_filter);
    if (current != exception_filter)
        SetUnhandledExceptionFilter(current);
    const SignalHandler abort_current =
        signal(SIGABRT, windows.previous_abort == SIG_ERR ? SIG_DFL : windows.previous_abort);
    if (abort_current != abort_handler && abort_current != SIG_ERR)
        signal(SIGABRT, abort_current);
    windows.info.store(nullptr, std::memory_order_release);
    windows.installed = false;
}

void crash_thread_begin() {
    if (!windows.info.load(std::memory_order_acquire))
        return;
    ULONG guarantee = stack_guarantee;
    SetThreadStackGuarantee(&guarantee);
}

void crash_thread_end() {}

#else

namespace {

constexpr int crash_signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
constexpr size_t signal_count = sizeof crash_signals / sizeof crash_signals[0];

struct PosixState {
    std::atomic<const CrashInfo*> info{nullptr};
    std::atomic<bool> reporting{false};
    std::atomic<bool> installed{false};
    struct sigaction previous[signal_count];
    stack_t previous_stack;
    bool own_stack = false;
};
PosixState posix;
alignas(16) char main_stack[alt_stack_size];
thread_local void* thread_stack = nullptr;

void report(int signal, const siginfo_t* si, void* context, const CrashInfo& info) {
    if (info.file)
        info.file->crash_flush();
    const bool paths = info.has_paths.load(std::memory_order_acquire) && info.report_path[0];
    NativeFile out = paths ? native_open(info.report_path, false) : no_file;
    const bool to_file = out != no_file;
    if (!to_file)
        out = native_stderr();
    CrashCause cause;
    cause.signal = signal;
    // si_addr is the faulting address for these signals, and meaningless for one sent with kill().
    cause.address = si && si->si_code > 0 ? si->si_addr : nullptr;
    cause.platform = context;
    write_crash_report(out, cause, info);
    if (to_file) {
        native_close(out);
        ReportWriter w(native_stderr());
        w.put("sonarlib: crashed with ");
        w.put(signal_name(signal));
        w.put("; report written to ");
        w.put(info.report_path);
        w.put("\n");
    }
}

void handler(int signal, siginfo_t* si, void* context) {
    const int saved_errno = errno;
    // A second crash, on this thread or another, goes straight on to the previous action.
    if (!posix.reporting.exchange(true))
        if (const CrashInfo* info = posix.info.load(std::memory_order_acquire))
            report(signal, si, context, *info);

    size_t which = 0;
    while (which < signal_count && crash_signals[which] != signal)
        ++which;
    struct sigaction previous{};
    if (which < signal_count)
        previous = posix.previous[which];
    if (!(previous.sa_flags & SA_SIGINFO) && previous.sa_handler == SIG_IGN)
        previous.sa_handler = SIG_DFL;
    sigaction(signal, &previous, nullptr);
    // A fault happens again when the handler returns, now with the previous action and its real siginfo; that
    // keeps a sanitizer's or a debugger's report intact. A sent signal does not, so it is sent again.
    if (!si || si->si_code <= 0)
        raise(signal);
    errno = saved_errno;
}

bool set_alt_stack(void* memory, stack_t* previous) {
    stack_t current{};
    // A thread that has one already, from a sanitizer runtime or the port, keeps it.
    if (sigaltstack(nullptr, &current) != 0 || !(current.ss_flags & SS_DISABLE))
        return false;
    stack_t stack{};
    stack.ss_sp = memory;
    stack.ss_size = alt_stack_size;
    if (sigaltstack(&stack, previous) != 0)
        return false;
    return true;
}

} // namespace

bool crash_install(const CrashInfo* info) {
    if (posix.installed.load(std::memory_order_acquire))
        return true;
#if SL_CRASH_HAS_BACKTRACE
    // The first backtrace() loads the unwinder, which allocates; the handler must not be the first.
    void* frame[1];
    (void)backtrace(frame, 1);
#endif
    posix.own_stack = set_alt_stack(main_stack, &posix.previous_stack);
    posix.reporting.store(false);
    posix.info.store(info, std::memory_order_release);

    struct sigaction action{};
    action.sa_sigaction = handler;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (int signal : crash_signals)
        sigaddset(&action.sa_mask, signal);
    for (size_t i = 0; i < signal_count; ++i) {
        if (sigaction(crash_signals[i], &action, &posix.previous[i]) != 0) {
            while (i--)
                sigaction(crash_signals[i], &posix.previous[i], nullptr);
            posix.info.store(nullptr, std::memory_order_release);
            return false;
        }
    }
    posix.installed.store(true, std::memory_order_release);
    return true;
}

void crash_uninstall() {
    if (!posix.installed.load(std::memory_order_acquire))
        return;
    posix.installed.store(false, std::memory_order_release);
    for (size_t i = 0; i < signal_count; ++i) {
        struct sigaction current{};
        // Put back only what is still ours.
        if (sigaction(crash_signals[i], nullptr, &current) == 0 && (current.sa_flags & SA_SIGINFO) &&
            current.sa_sigaction == handler)
            sigaction(crash_signals[i], &posix.previous[i], nullptr);
    }
    if (posix.own_stack) {
        stack_t current{};
        if (sigaltstack(nullptr, &current) == 0 && current.ss_sp == main_stack && !(current.ss_flags & SS_ONSTACK))
            sigaltstack(&posix.previous_stack, nullptr);
        posix.own_stack = false;
    }
    posix.info.store(nullptr, std::memory_order_release);
}

void crash_thread_begin() {
    if (!posix.installed.load(std::memory_order_acquire) || thread_stack)
        return;
    void* memory = mmap(nullptr, alt_stack_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
        return;
    if (!set_alt_stack(memory, nullptr)) {
        munmap(memory, alt_stack_size);
        return;
    }
    thread_stack = memory;
}

void crash_thread_end() {
    if (!thread_stack)
        return;
    stack_t off{};
    off.ss_flags = SS_DISABLE;
    sigaltstack(&off, nullptr);
    munmap(thread_stack, alt_stack_size);
    thread_stack = nullptr;
}

#endif

} // namespace sonar

#endif // SL_PLATFORM_CONSOLE
