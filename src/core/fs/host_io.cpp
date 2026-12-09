// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/host_io.hpp"

#include <sonar/base/config.h>

#include <atomic>
#include <climits>
#include <cstdio>
#include <cstdlib>
#if defined(SL_PLATFORM_CONSOLE)
#include <mutex>
#endif

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sonar::fs {
namespace {

// Largest single read or write handed to the host; bigger requests loop.
constexpr size_t max_chunk = size_t{1} << 30;

#if defined(SL_PLATFORM_WINDOWS)

sl_result from_win32(DWORD error) {
    switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE: return SL_ERROR_NOT_FOUND;
    case ERROR_NOT_ENOUGH_MEMORY:
    case ERROR_OUTOFMEMORY: return SL_ERROR_OUT_OF_MEMORY;
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION: return SL_ERROR_BUSY;
    case ERROR_INVALID_NAME:
    case ERROR_FILENAME_EXCED_RANGE: return SL_ERROR_INVALID_ARGUMENT;
    default: return SL_ERROR_IO;
    }
}

// UTF-8 to UTF-16 in a fixed buffer.
class WidePath {
  public:
    explicit WidePath(const char* utf8) {
        ok_ = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, data_, static_cast<int>(max_host_path)) > 0;
    }
    bool ok() const { return ok_; }
    const wchar_t* c_str() const { return data_; }

  private:
    wchar_t data_[max_host_path];
    bool ok_;
};

HANDLE as_handle(intptr_t h) { return reinterpret_cast<HANDLE>(h); }

#else

sl_result from_errno(int error) {
    switch (error) {
    case ENOENT:
    case ENOTDIR: return SL_ERROR_NOT_FOUND;
    case ENOMEM: return SL_ERROR_OUT_OF_MEMORY;
    case ENAMETOOLONG:
    case EINVAL: return SL_ERROR_INVALID_ARGUMENT;
    case EBUSY:
    case ETXTBSY: return SL_ERROR_BUSY;
    default: return SL_ERROR_IO;
    }
}

int as_fd(intptr_t h) { return static_cast<int>(h); }

#if defined(SL_PLATFORM_CONSOLE)
std::mutex& console_io_mutex() {
    static std::mutex mutex;
    return mutex;
}
#endif

#endif

} // namespace

#if defined(SL_PLATFORM_WINDOWS)

sl_result HostFile::open_read(const char* path) {
    close();
    const WidePath wide(path);
    if (!wide.ok())
        return SL_ERROR_INVALID_ARGUMENT;
    HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        // A directory is not a file, as on POSIX.
        const DWORD attributes = GetFileAttributesW(wide.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return SL_ERROR_INVALID_ARGUMENT;
        return from_win32(error);
    }
    handle_ = reinterpret_cast<intptr_t>(h);
    return SL_OK;
}

sl_result HostFile::open_write(const char* path) {
    close();
    const WidePath wide(path);
    if (!wide.ok())
        return SL_ERROR_INVALID_ARGUMENT;
    HANDLE h = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return from_win32(GetLastError());
    handle_ = reinterpret_cast<intptr_t>(h);
    return SL_OK;
}

sl_result HostFile::read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) const {
    size_t done = 0;
    while (done < size) {
        const size_t chunk = size - done < max_chunk ? size - done : max_chunk;
        OVERLAPPED overlapped{};
        const uint64_t at = offset + done;
        overlapped.Offset = static_cast<DWORD>(at & 0xffffffffu);
        overlapped.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD got = 0;
        if (!ReadFile(as_handle(handle_), static_cast<char*>(buffer) + done, static_cast<DWORD>(chunk), &got,
                      &overlapped)) {
            const DWORD error = GetLastError();
            if (error == ERROR_HANDLE_EOF)
                break;
            if (bytes_read)
                *bytes_read = done;
            return from_win32(error);
        }
        if (got == 0)
            break;
        done += got;
    }
    if (bytes_read)
        *bytes_read = done;
    return SL_OK;
}

sl_result HostFile::write_at(uint64_t offset, const void* data, size_t size) const {
    size_t done = 0;
    while (done < size) {
        const size_t chunk = size - done < max_chunk ? size - done : max_chunk;
        OVERLAPPED overlapped{};
        const uint64_t at = offset + done;
        overlapped.Offset = static_cast<DWORD>(at & 0xffffffffu);
        overlapped.OffsetHigh = static_cast<DWORD>(at >> 32);
        DWORD wrote = 0;
        if (!WriteFile(as_handle(handle_), static_cast<const char*>(data) + done, static_cast<DWORD>(chunk), &wrote,
                       &overlapped))
            return from_win32(GetLastError());
        if (wrote == 0)
            return SL_ERROR_IO;
        done += wrote;
    }
    return SL_OK;
}

sl_result HostFile::size(uint64_t* size) const {
    LARGE_INTEGER value;
    if (!GetFileSizeEx(as_handle(handle_), &value))
        return from_win32(GetLastError());
    *size = static_cast<uint64_t>(value.QuadPart);
    return SL_OK;
}

sl_result HostFile::sync() const { return FlushFileBuffers(as_handle(handle_)) ? SL_OK : from_win32(GetLastError()); }

void HostFile::close() {
    if (handle_ != closed) {
        CloseHandle(as_handle(handle_));
        handle_ = closed;
    }
}

HostEntry host_stat(const char* path) {
    const WidePath wide(path);
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!wide.ok() || !GetFileAttributesExW(wide.c_str(), GetFileExInfoStandard, &data))
        return {HostKind::missing, 0};
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        return {HostKind::directory, 0};
    return {HostKind::file, (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow};
}

sl_result host_rename(const char* from, const char* to) {
    const WidePath wide_from(from);
    const WidePath wide_to(to);
    if (!wide_from.ok() || !wide_to.ok())
        return SL_ERROR_INVALID_ARGUMENT;
    if (!MoveFileExW(wide_from.c_str(), wide_to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return from_win32(GetLastError());
    return SL_OK;
}

sl_result host_remove(const char* path) {
    const WidePath wide(path);
    if (!wide.ok())
        return SL_ERROR_INVALID_ARGUMENT;
    return DeleteFileW(wide.c_str()) ? SL_OK : from_win32(GetLastError());
}

static sl_result create_one_directory(const char* path) {
    const WidePath wide(path);
    if (!wide.ok())
        return SL_ERROR_INVALID_ARGUMENT;
    if (CreateDirectoryW(wide.c_str(), nullptr))
        return SL_OK;
    const DWORD error = GetLastError();
    if (error == ERROR_ALREADY_EXISTS)
        return host_stat(path).kind == HostKind::directory ? SL_OK : SL_ERROR_IO;
    return from_win32(error);
}

sl_result host_sync_directory(const char*) { return SL_OK; }

sl_result host_list(const char* path, HostListFn fn, void* user) {
    PathBuf pattern;
    if (!pattern.assign(path) || !pattern.join("*"))
        return SL_ERROR_INVALID_ARGUMENT;
    const WidePath wide(pattern.c_str());
    if (!wide.ok())
        return SL_ERROR_INVALID_ARGUMENT;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(wide.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE)
        return from_win32(GetLastError());
    do {
        const wchar_t* name = data.cFileName;
        if ((name[0] == L'.' && name[1] == L'\0') || (name[0] == L'.' && name[1] == L'.' && name[2] == L'\0'))
            continue;
        char utf8[MAX_PATH * 4];
        if (WideCharToMultiByte(CP_UTF8, 0, name, -1, utf8, static_cast<int>(sizeof utf8), nullptr, nullptr) <= 0)
            continue;
        if (!fn(user, utf8, (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0))
            break;
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return SL_OK;
}

const char* host_getenv(const char* name) { return std::getenv(name); }

#else // POSIX

#if defined(SL_PLATFORM_CONSOLE)
// Embedded console filesystems (such as KallistiOS fs_ramdisk) have no exec() and may reject O_CLOEXEC with EINVAL.
#undef O_CLOEXEC
#define O_CLOEXEC 0
#elif !defined(O_CLOEXEC)
#define O_CLOEXEC 0
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif

sl_result HostFile::open_read(const char* path) {
    close();
    int fd;
    do {
        errno = 0;
        fd = ::open(path, O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
#if defined(SL_PLATFORM_DREAMCAST)
        // KallistiOS fs_ramdisk returns -1 without updating errno when a file does not exist.
        if (errno == 0)
            return SL_ERROR_NOT_FOUND;
#endif
        return from_errno(errno);
    }
    struct stat st;
    if (::fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        ::close(fd);
        return SL_ERROR_INVALID_ARGUMENT;
    }
    handle_ = fd;
    return SL_OK;
}

sl_result HostFile::open_write(const char* path) {
    close();
    int fd;
    do {
        fd = ::open(path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0)
        return from_errno(errno);
    handle_ = fd;
    return SL_OK;
}

sl_result HostFile::read_at(uint64_t offset, void* buffer, size_t size, size_t* bytes_read) const {
    size_t done = 0;
    sl_result result = SL_OK;
    while (done < size) {
        const uint64_t at = offset + done;
        if (at > static_cast<uint64_t>(INT64_MAX)) {
            result = SL_ERROR_INVALID_ARGUMENT;
            break;
        }
        const size_t chunk = size - done < max_chunk ? size - done : max_chunk;
#if defined(SL_PLATFORM_CONSOLE)
        ssize_t got = -1;
        {
            std::lock_guard lock(console_io_mutex());
            got = ::lseek(as_fd(handle_), static_cast<off_t>(at), SEEK_SET) == static_cast<off_t>(-1)
                      ? -1
                      : ::read(as_fd(handle_), static_cast<char*>(buffer) + done, chunk);
        }
#else
        const ssize_t got = ::pread(as_fd(handle_), static_cast<char*>(buffer) + done, chunk, static_cast<off_t>(at));
#endif
        if (got < 0) {
            if (errno == EINTR)
                continue;
            result = from_errno(errno);
            break;
        }
        if (got == 0)
            break;
        done += static_cast<size_t>(got);
    }
    if (bytes_read)
        *bytes_read = done;
    return result;
}

sl_result HostFile::write_at(uint64_t offset, const void* data, size_t size) const {
    size_t done = 0;
    while (done < size) {
        const uint64_t at = offset + done;
        if (at > static_cast<uint64_t>(INT64_MAX))
            return SL_ERROR_INVALID_ARGUMENT;
        const size_t chunk = size - done < max_chunk ? size - done : max_chunk;
#if defined(SL_PLATFORM_CONSOLE)
        ssize_t wrote = -1;
        {
            std::lock_guard lock(console_io_mutex());
            wrote = ::lseek(as_fd(handle_), static_cast<off_t>(at), SEEK_SET) == static_cast<off_t>(-1)
                        ? -1
                        : ::write(as_fd(handle_), static_cast<const char*>(data) + done, chunk);
        }
#else
        const ssize_t wrote =
            ::pwrite(as_fd(handle_), static_cast<const char*>(data) + done, chunk, static_cast<off_t>(at));
#endif
        if (wrote < 0) {
            if (errno == EINTR)
                continue;
            return from_errno(errno);
        }
        if (wrote == 0)
            return SL_ERROR_IO;
        done += static_cast<size_t>(wrote);
    }
    return SL_OK;
}

sl_result HostFile::size(uint64_t* size) const {
    struct stat st;
    if (::fstat(as_fd(handle_), &st) != 0)
        return from_errno(errno);
    *size = static_cast<uint64_t>(st.st_size);
    return SL_OK;
}

sl_result HostFile::sync() const {
#if defined(SL_PLATFORM_CONSOLE)
    return SL_OK;
#else
#if defined(SL_PLATFORM_MACOS)
    // fsync on macOS leaves data in the drive's cache; F_FULLFSYNC reaches the medium.
    if (::fcntl(as_fd(handle_), F_FULLFSYNC) == 0)
        return SL_OK;
#endif
    int result;
    do {
        result = ::fsync(as_fd(handle_));
    } while (result != 0 && errno == EINTR);
    return result == 0 ? SL_OK : from_errno(errno);
#endif
}

void HostFile::close() {
    if (handle_ != closed) {
        ::close(as_fd(handle_));
        handle_ = closed;
    }
}

HostEntry host_stat(const char* path) {
#if defined(SL_PLATFORM_DREAMCAST)
    // KallistiOS /ram (fs_ramdisk) is a mounted writable flat root directory whose stat()/mkdir() may return EINVAL.
    if (path && (std::strcmp(path, "/ram") == 0 || std::strcmp(path, "/ram/") == 0))
        return {HostKind::directory, 0};
#endif
    struct stat st;
    if (::stat(path, &st) == 0) {
        if (S_ISDIR(st.st_mode))
            return {HostKind::directory, 0};
        return {HostKind::file, static_cast<uint64_t>(st.st_size)};
    }
#if defined(SL_PLATFORM_CONSOLE)
    // KallistiOS fs_iso9660 may fail stat() on /cd/ paths before directory traversal while open()+fstat() succeeds.
    int fd;
    do {
        fd = ::open(path, O_RDONLY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd >= 0) {
        const bool ok = ::fstat(fd, &st) == 0;
        ::close(fd);
        if (ok) {
            if (S_ISDIR(st.st_mode))
                return {HostKind::directory, 0};
            return {HostKind::file, static_cast<uint64_t>(st.st_size)};
        }
    }
    if (DIR* dir = ::opendir(path)) {
        ::closedir(dir);
        return {HostKind::directory, 0};
    }
#endif
    return {HostKind::missing, 0};
}

sl_result host_rename(const char* from, const char* to) { return ::rename(from, to) == 0 ? SL_OK : from_errno(errno); }

sl_result host_remove(const char* path) { return ::unlink(path) == 0 ? SL_OK : from_errno(errno); }

static sl_result create_one_directory(const char* path) {
    if (::mkdir(path, 0777) == 0)
        return SL_OK;
    if (errno == EEXIST)
        return host_stat(path).kind == HostKind::directory ? SL_OK : SL_ERROR_IO;
    return from_errno(errno);
}

sl_result host_sync_directory(const char* path) {
#if defined(SL_PLATFORM_CONSOLE)
    (void)path;
    return SL_OK;
#else
    const int fd = ::open(path, O_RDONLY | O_CLOEXEC | O_DIRECTORY);
    if (fd < 0)
        return from_errno(errno);
    int result;
    do {
        result = ::fsync(fd);
    } while (result != 0 && errno == EINTR);
    // Some file systems cannot sync a directory (EINVAL); the rename is as durable as they make it.
    const bool ok = result == 0 || errno == EINVAL;
    ::close(fd);
    return ok ? SL_OK : SL_ERROR_IO;
#endif
}

sl_result host_list(const char* path, HostListFn fn, void* user) {
    DIR* dir = ::opendir(path);
    if (!dir)
        return from_errno(errno);
    PathBuf full;
    while (const dirent* entry = ::readdir(dir)) {
        const char* name = entry->d_name;
        if ((name[0] == '.' && name[1] == '\0') || (name[0] == '.' && name[1] == '.' && name[2] == '\0'))
            continue;
        bool is_directory = false;
#if defined(DT_DIR) && defined(DT_UNKNOWN)
        if (entry->d_type == DT_DIR)
            is_directory = true;
        else if (entry->d_type == DT_UNKNOWN || entry->d_type == DT_LNK)
#endif
        {
            if (full.assign(path) && full.join(name))
                is_directory = host_stat(full.c_str()).kind == HostKind::directory;
        }
        if (!fn(user, name, is_directory))
            break;
    }
    ::closedir(dir);
    return SL_OK;
}

const char* host_getenv(const char* name) { return std::getenv(name); }

#endif

sl_result host_create_directories(const char* path) {
    if (host_stat(path).kind == HostKind::directory)
        return SL_OK;
    PathBuf partial;
    if (!partial.assign(path))
        return SL_ERROR_INVALID_ARGUMENT;
    // Create each prefix that ends before a separator, then the whole path. The first character is skipped so
    // a leading '/' (a POSIX root) is never created; "C:" prefixes fail harmlessly as existing.
    const size_t size = partial.size();
    for (size_t i = 1; i <= size; ++i) {
        if (i < size && partial.c_str()[i] != '/' && partial.c_str()[i] != '\\')
            continue;
        const char saved = partial.data()[i];
        partial.data()[i] = '\0';
        const HostKind kind = host_stat(partial.c_str()).kind;
        sl_result result = SL_OK;
        if (kind == HostKind::missing)
            result = create_one_directory(partial.c_str());
        else if (kind == HostKind::file)
            result = SL_ERROR_IO;
        partial.data()[i] = saved;
        if (result != SL_OK)
            return result;
    }
    return SL_OK;
}

sl_result host_read_file(const char* path, ByteBuffer& out) {
    HostFile file;
    sl_result result = file.open_read(path);
    if (result != SL_OK)
        return result;
    uint64_t size = 0;
    if ((result = file.size(&size)) != SL_OK)
        return result;
    if (size > SIZE_MAX)
        return SL_ERROR_OUT_OF_MEMORY;
    if (!out.resize(static_cast<size_t>(size)))
        return SL_ERROR_OUT_OF_MEMORY;
    size_t got = 0;
    if ((result = file.read_at(0, out.data(), out.size(), &got)) != SL_OK)
        return result;
    // A file that shrank while being read keeps what was there.
    return out.resize(got) ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

sl_result host_write_file_synced(const char* path, const void* data, size_t size) {
    HostFile file;
    sl_result result = file.open_write(path);
    if (result == SL_OK)
        result = file.write_at(0, data, size);
    if (result == SL_OK)
        result = file.sync();
    return result;
}

sl_result host_write_atomic(const char* path, const void* data, size_t size) {
#if defined(SL_PLATFORM_DREAMCAST)
    // KallistiOS /ram and /vmu filesystems do not implement POSIX rename() over existing paths (EINVAL).
    return host_write_file_synced(path, data, size);
#else
    static std::atomic<uint64_t> temp_seq{0};
    char suffix[32];
    std::snprintf(suffix, sizeof suffix, ".%llu.tmp",
                  static_cast<unsigned long long>(temp_seq.fetch_add(1, std::memory_order_relaxed)));
    PathBuf temp;
    if (!temp.assign(path) || !temp.append_raw(suffix))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_result result = host_write_file_synced(temp.c_str(), data, size);
    if (result == SL_OK)
        result = host_rename(temp.c_str(), path);
    if (result != SL_OK) {
        (void)host_remove(temp.c_str());
        return result;
    }
    // The directory that holds the file: everything before the last separator.
    PathBuf dir;
    if (!dir.assign(path))
        return SL_OK;
    size_t cut = dir.size();
    while (cut > 0 && dir.c_str()[cut - 1] != '/' && dir.c_str()[cut - 1] != '\\')
        --cut;
    if (cut > 1)
        dir.truncate(cut - 1);
    else if (!dir.assign(cut == 1 ? "/" : "."))
        return SL_OK;
    return host_sync_directory(dir.c_str());
#endif
}

} // namespace sonar::fs
