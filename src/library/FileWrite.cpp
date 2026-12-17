#include "FileWrite.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <fstream>
#include <string>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace k5000::library::detail {

namespace fs = std::filesystem;

/// Create `path` for binary writing, failing if anything already has that name.
std::FILE* createExclusive(const fs::path& path) {
#if defined(_WIN32)
    std::FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"wbx") != 0) {
        return nullptr;
    }
    return file;
#else
    return std::fopen(path.c_str(), "wbx");
#endif
}

// The check and the rename are one operation in the file system, so no other
// process can slip a file in between.
RenameStatus renameNoReplace(const fs::path& from, const fs::path& to) {
#if defined(_WIN32)
    // Without MOVEFILE_REPLACE_EXISTING, MoveFileEx fails if the target exists.
    if (MoveFileExW(from.c_str(), to.c_str(), 0) != 0) {
        return RenameStatus::Ok;
    }
    const DWORD error = GetLastError();
    return (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) ? RenameStatus::TargetExists
                                                                         : RenameStatus::Failed;
#else
#if defined(__linux__) && defined(RENAME_NOREPLACE)
    if (::renameat2(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) {
        return RenameStatus::Ok;
    }
    if (errno == EEXIST) {
        return RenameStatus::TargetExists;
    }
    // Not every file system implements renameat2; fall through to link().
#endif
    // link() refuses an existing target atomically. The temporary name is
    // removed afterwards; if that fails the export still succeeded.
    if (::link(from.c_str(), to.c_str()) == 0) {
        ::unlink(from.c_str());
        return RenameStatus::Ok;
    }
    return errno == EEXIST ? RenameStatus::TargetExists : RenameStatus::Failed;
#endif
}

fs::path temporaryName(const fs::path& target) {
    static std::atomic<unsigned> counter{0};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path name = target;
    name += ".partial-" + std::to_string(static_cast<unsigned long long>(ticks) % 1000000007ULL) + "-" +
            std::to_string(counter.fetch_add(1));
    return name;
}

bool readBack(const fs::path& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    return !stream.bad();
}

void removeQuietly(const fs::path& path) {
    std::error_code ec;
    fs::remove(path, ec);
}

bool renameReplace(const fs::path& from, const fs::path& to) {
#if defined(_WIN32)
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    // rename(2) replaces the target atomically.
    return ::rename(from.c_str(), to.c_str()) == 0;
#endif
}

bool writeNewFile(const fs::path& temporary, const std::vector<std::uint8_t>& bytes) {
    std::FILE* file = createExclusive(temporary);
    if (file == nullptr) {
        return false;
    }
    const std::size_t written = bytes.empty() ? 0 : std::fwrite(bytes.data(), 1, bytes.size(), file);
    const bool flushed = std::fflush(file) == 0;
    // fclose is checked too: buffered data can still fail on close.
    const bool closed = std::fclose(file) == 0;
    if (written != bytes.size() || !flushed || !closed) {
        removeQuietly(temporary);
        return false;
    }
    return true;
}

} // namespace k5000::library::detail
