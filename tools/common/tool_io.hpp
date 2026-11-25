// SPDX-License-Identifier: GPL-3.0-or-later
// What sonarlib's command-line tools share: whole host files in and out, and the C++ runtime's demangler.
#pragma once

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/string.hpp>

#include <cstdio>
#include <cstdlib>

#if __has_include(<cxxabi.h>)
#include <cxxabi.h>
#endif

namespace sonar::tools {

inline bool read_file(const char* path, ByteBuffer& out) {
    std::FILE* file = std::fopen(path, "rb");
    if (!file)
        return false;
    bool ok = std::fseek(file, 0, SEEK_END) == 0;
    const long size = ok ? std::ftell(file) : -1;
    ok = size >= 0 && std::fseek(file, 0, SEEK_SET) == 0 && out.resize(static_cast<size_t>(size)) &&
         std::fread(out.data(), 1, out.size(), file) == out.size();
    std::fclose(file);
    return ok;
}

inline bool write_file(const char* path, const ByteBuffer& data) {
    std::FILE* file = std::fopen(path, "wb");
    if (!file)
        return false;
    bool ok = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    ok = std::fclose(file) == 0 && ok;
    return ok;
}

// A dump::Demangler.
inline bool demangle(const char* mangled, String& out) {
#if __has_include(<cxxabi.h>)
    int status = 0;
    char* text = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    const bool ok = status == 0 && text && out.assign(text);
    std::free(text);
    return ok;
#else
    (void)mangled;
    (void)out;
    return false;
#endif
}

} // namespace sonar::tools
