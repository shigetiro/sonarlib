// SPDX-License-Identifier: GPL-3.0-or-later
// Helpers for the file system and save tests: a scratch directory per test case, under the build directory
// (SONAR_TEST_TMP_DIR, set by tests/CMakeLists.txt), and small host file operations.
#pragma once

#include "sl_test.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#ifndef SONAR_TEST_TMP_DIR
#error "SONAR_TEST_TMP_DIR must name a scratch directory under the build directory"
#endif

namespace sonar::test {

// An empty directory "<SONAR_TEST_TMP_DIR>/<name>", removed again when the case ends.
class TempDir {
  public:
    explicit TempDir(const char* name) : path_(std::filesystem::path(SONAR_TEST_TMP_DIR) / name) {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
        std::filesystem::create_directories(path_, ec);
        REQUIRE(!ec);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    const std::filesystem::path& path() const { return path_; }
    std::string str() const { return path_.string(); }
    std::string operator/(const char* rel) const { return (path_ / rel).string(); }

  private:
    std::filesystem::path path_;
};

inline void write_host_file(const std::string& path, const std::string& contents) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    REQUIRE(out.good());
}

inline std::string read_host_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline bool host_exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

// Runs a shell command via std::system. On Windows, cmd.exe /c strips the first and last quote when a command begins
// with '"' and has more than two quotes, so wrapping in an extra outer pair preserves inner quoting.
inline int run_shell_command(const std::string& command) {
#if defined(_WIN32)
    const std::string wrapped = "\"" + command + "\"";
    return std::system(wrapped.c_str());
#else
    return std::system(command.c_str());
#endif
}

inline std::string strip_cr(std::string text) {
#if defined(_WIN32)
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
#endif
    return text;
}

} // namespace sonar::test
